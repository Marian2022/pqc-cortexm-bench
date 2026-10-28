/*******************************************************************************
 * File name:   net_diag.c
 *
 * Description: NetDiag - implementation of the NET and PING console commands.
 *
 *              The decisive evidence is the Ethernet MAC's own MMC frame
 *              counters: if TX "good" frames rise while the peer receives
 *              nothing, the frames are lost AFTER the MAC (RMII pins, PHY,
 *              magnetics, cable); if they do not rise, the problem is in the
 *              stack or driver. A PC-side ping cannot make that distinction.
 *
 *              Board-originated ping uses Zephyr's net_icmp API directly - no
 *              shell, no extra Kconfig: ICMPv4 is part of the IPv4 stack that
 *              the `net` feature already enables.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "net_diag.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/icmp.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/sys/printk.h>

#if defined(CONFIG_SOC_SERIES_STM32H7X)
#include <soc.h> /* ETH_TypeDef / ETH from the STM32H7 CMSIS device header */
#endif

#include "net_bench.h"

/************************ Defines *********************************************/

/* Per-request wait. Generous for a direct link (the bench round trip is
 * ~120 us) but long enough to cover the ARP resolution the first request
 * triggers. */
#define NET_DIAG_PING_TIMEOUT_MS 1000

/* Pause between requests, so a burst cannot be mistaken for a flood. */
#define NET_DIAG_PING_INTERVAL_MS 200

/* Echo payload: small, but non-empty so a reply carries real data. */
#define NET_DIAG_PING_PAYLOAD_BYTES 32U

/* Ethernet MAC address bit 0 of the first octet: set = multicast/group
 * address, which is never valid as a source and makes peers drop every frame. */
#define NET_DIAG_MAC_MULTICAST_BIT 0x01U

/* MACCR fields (RM0433 sec. 58.11.4): transmitter/receiver enable, speed,
 * duplex. */
#define NET_DIAG_MACCR_RE_BIT  0U
#define NET_DIAG_MACCR_TE_BIT  1U
#define NET_DIAG_MACCR_DM_BIT  13U
#define NET_DIAG_MACCR_FES_BIT 14U

/* DMACSR fields (RM0433 sec. 58.11.3): transmit buffer unavailable, fatal bus
 * error. */
#define NET_DIAG_DMACSR_TBU_BIT 2U
#define NET_DIAG_DMACSR_FBE_BIT 12U

/* MMC_CONTROL (MMCCR) bit 2, RSTONRD: when set, counters clear on every read. */
#define NET_DIAG_MMCCR_RSTONRD_BIT 2U

/************************ Types ***********************************************/

/* The MAC's own hardware view: what it actually put on / took off RMII. */
typedef struct {
   bool is_available; /* false on SoCs without the STM32H7 ETH block */
   uint32_t maccr;
   uint32_t dmacsr;
   uint32_t mmccr;
   uint32_t tx_good_packets;
   uint32_t tx_single_collision_packets;
   uint32_t tx_multiple_collision_packets;
   uint32_t rx_unicast_good_packets;
   uint32_t rx_crc_error_packets;
   uint32_t rx_alignment_error_packets;
} NetDiag_MacCounters_t;

/* The first four bytes of an ICMPv4 echo body. Declared here rather than
 * taken from Zephyr's private subsys/net/ip/icmpv4.h. */
typedef struct {
   uint16_t identifier;
   uint16_t sequence;
} NetDiag_EchoHeader_t;

/* One PING command in flight. Module-static because the ICMP handler runs on
 * the network RX thread and only receives this context through the module. */
typedef struct {
   struct k_sem reply_semaphore;
   uint16_t identifier;
   uint16_t expected_sequence;
   uint8_t reply_ttl;
   uint8_t reply_source[NET_IPV4_ADDR_SIZE];
} NetDiag_PingState_t;

/************************ Private Variables ***********************************/

static NetDiag_PingState_t net_diag_ping_state;

/************************ Private Function Declarations ***********************/

static void NetDiag_ReadMacCounters(NetDiag_MacCounters_t *const counters);
static void NetDiag_PrintMacCounters(const char *const label, const NetDiag_MacCounters_t *const counters);
static uint32_t NetDiag_CounterDelta(const NetDiag_MacCounters_t *const before, uint32_t before_value,
                                     uint32_t after_value);
static void NetDiag_PrintLinkAddress(struct net_if *const iface);
static enum net_verdict NetDiag_EchoReplyHandler(struct net_icmp_ctx *ctx, struct net_pkt *pkt,
                                                 struct net_icmp_ip_hdr *ip_hdr, struct net_icmp_hdr *icmp_hdr,
                                                 void *user_data);

/************************ Public Functions ************************************/

int NetDiag_ShowStatus(void)
{
   struct net_if *const iface = net_if_get_default();
   NetDiag_MacCounters_t counters;
   int rc;

   /* Prints "# net: link up, ip=... mask=... gw=... peer=..." on success and a
	 * NET FAIL diagnosis otherwise. The interface is left up on purpose: the
	 * point of this command is that the PC can ping the board afterwards. */
   rc = NetBench_BringUpLink();

   if (iface != NULL) {
      printk("# net: admin=%s carrier=%s\n", net_if_is_up(iface) ? "up" : "DOWN",
             net_if_is_carrier_ok(iface) ? "ok" : "NONE");
      NetDiag_PrintLinkAddress(iface);
   }

   NetDiag_ReadMacCounters(&counters);
   NetDiag_PrintMacCounters("now", &counters);

   if (rc == 0) {
      printk("# net: interface left UP - the board answers ARP and ping until the next reset\n");
   }
   return rc;
}

int NetDiag_Ping(const char *const address, uint32_t count)
{
   NetDiag_PingState_t *const state = &net_diag_ping_state;
   struct net_sockaddr_in destination = {0};
   struct net_icmp_ctx icmp_context;
   NetDiag_MacCounters_t before;
   NetDiag_MacCounters_t after;
   uint32_t replies = 0U;
   uint32_t sequence;
   int rc;

   if ((address == NULL) || (count == 0U) || (count > NET_DIAG_PING_MAXIMUM_COUNT)) {
      return -EINVAL;
   }
   destination.sin_family = NET_AF_INET;
   if (net_addr_pton(NET_AF_INET, address, &destination.sin_addr) != 0) {
      printk("PING FAIL: '%s' is not a dotted-quad IPv4 address\n", address);
      return -EINVAL;
   }
   if (NetBench_BringUpLink() != 0) {
      return -ENETDOWN; /* NetBench already printed why */
   }

   k_sem_init(&state->reply_semaphore, 0, 1);
   /* Any value works; varying it keeps a late reply from a previous PING
	 * command from being counted against this one. */
   state->identifier = (uint16_t)(k_cycle_get_32() & 0xFFFFU);

   rc = net_icmp_init_ctx(&icmp_context, NET_AF_INET, NET_ICMPV4_ECHO_REPLY, 0, NetDiag_EchoReplyHandler);
   if (rc != 0) {
      printk("PING FAIL: net_icmp_init_ctx rc=%d\n", rc);
      return rc;
   }

   NetDiag_ReadMacCounters(&before);
   printk("# ping: %u request(s) to %s, %u B payload, %d ms timeout each\n", (unsigned int)count, address,
          (unsigned int)NET_DIAG_PING_PAYLOAD_BYTES, NET_DIAG_PING_TIMEOUT_MS);

   for (sequence = 1U; sequence <= count; sequence++) {
      struct net_icmp_ping_params params = {
            .identifier = state->identifier,
            .sequence = (uint16_t)sequence,
            .data = NULL, /* the stack generates the payload */
            .data_size = NET_DIAG_PING_PAYLOAD_BYTES,
      };
      uint32_t start_cycles;
      uint32_t elapsed_us;

      k_sem_reset(&state->reply_semaphore);
      state->expected_sequence = (uint16_t)sequence;

      start_cycles = k_cycle_get_32();
      rc = net_icmp_send_echo_request(&icmp_context, net_if_get_default(), (struct net_sockaddr *)&destination,
                                      &params, NULL);
      if (rc < 0) {
         printk("PING seq=%u send failed rc=%d\n", (unsigned int)sequence, rc);
      } else if (k_sem_take(&state->reply_semaphore, K_MSEC(NET_DIAG_PING_TIMEOUT_MS)) == 0) {
         elapsed_us = k_cyc_to_us_floor32(k_cycle_get_32() - start_cycles);
         replies++;
         printk("PING reply from %u.%u.%u.%u seq=%u ttl=%u time=%u us\n", state->reply_source[0],
                state->reply_source[1], state->reply_source[2], state->reply_source[3], (unsigned int)sequence,
                state->reply_ttl, (unsigned int)elapsed_us);
      } else {
         printk("PING seq=%u timeout (%d ms)\n", (unsigned int)sequence, NET_DIAG_PING_TIMEOUT_MS);
      }
      if (sequence < count) {
         k_msleep(NET_DIAG_PING_INTERVAL_MS);
      }
   }

   NetDiag_ReadMacCounters(&after);
   (void)net_icmp_cleanup_ctx(&icmp_context);

   printk("PING done: sent=%u received=%u lost=%u\n", (unsigned int)count, (unsigned int)replies,
          (unsigned int)(count - replies));
   if (after.is_available) {
      const uint32_t tx_delta = NetDiag_CounterDelta(&before, before.tx_good_packets, after.tx_good_packets);
      const uint32_t rx_delta =
            NetDiag_CounterDelta(&before, before.rx_unicast_good_packets, after.rx_unicast_good_packets);
      const uint32_t crc_delta =
            NetDiag_CounterDelta(&before, before.rx_crc_error_packets, after.rx_crc_error_packets);

      printk("# ping: MAC counters moved by tx_good=+%u rx_unicast=+%u rx_crc_err=+%u during the ping\n",
             (unsigned int)tx_delta, (unsigned int)rx_delta, (unsigned int)crc_delta);
      /* Interpretation for the one case this command exists to diagnose. */
      if ((replies == 0U) && (tx_delta > 0U) && (rx_delta == 0U)) {
         printk("# ping: the MAC transmitted %u frame(s) and nothing came back - frames leave the MCU, "
                "so check what is after it: PHY, RMII solder bridges, RJ45, cable, peer\n",
                (unsigned int)tx_delta);
      } else if ((replies == 0U) && (tx_delta == 0U)) {
         printk("# ping: the MAC transmitted NOTHING - the frames never reached the hardware "
                "(stack/driver side)\n");
      }
   }
   return (int)replies;
}

/************************ Private Functions ***********************************/

/* Deviation (MISRA 11.4, docs/coding-style.md): the Ethernet peripheral is
 * reached through the CMSIS device header's ETH pointer - an integer-to-
 * pointer conversion confined to this function. Read-only: nothing here
 * writes the peripheral. */
static void NetDiag_ReadMacCounters(NetDiag_MacCounters_t *const counters)
{
   (void)memset(counters, 0, sizeof(*counters));
#if defined(CONFIG_SOC_SERIES_STM32H7X)
   /* Pin the CMSIS field names to the RM0433 offsets this file documents, so
	 * a HAL that renamed or moved a field fails the build instead of reading
	 * the wrong register. */
   BUILD_ASSERT(offsetof(ETH_TypeDef, MACCR) == 0x000U, "MACCR offset");
   BUILD_ASSERT(offsetof(ETH_TypeDef, MMCCR) == 0x700U, "MMC_CONTROL offset");
   BUILD_ASSERT(offsetof(ETH_TypeDef, MMCTSCGPR) == 0x74CU, "TX_SINGLE_COLLISION_GOOD offset");
   BUILD_ASSERT(offsetof(ETH_TypeDef, MMCTMCGPR) == 0x750U, "TX_MULTIPLE_COLLISION_GOOD offset");
   BUILD_ASSERT(offsetof(ETH_TypeDef, MMCTPCGR) == 0x768U, "TX_PACKET_COUNT_GOOD offset");
   BUILD_ASSERT(offsetof(ETH_TypeDef, MMCRCRCEPR) == 0x794U, "RX_CRC_ERROR offset");
   BUILD_ASSERT(offsetof(ETH_TypeDef, MMCRAEPR) == 0x798U, "RX_ALIGNMENT_ERROR offset");
   BUILD_ASSERT(offsetof(ETH_TypeDef, MMCRUPGR) == 0x7C4U, "RX_UNICAST_GOOD offset");
   BUILD_ASSERT(offsetof(ETH_TypeDef, DMACSR) == 0x1160U, "DMACSR offset");

   counters->is_available = true;
   counters->maccr = ETH->MACCR;
   counters->dmacsr = ETH->DMACSR;
   counters->mmccr = ETH->MMCCR;
   counters->tx_good_packets = ETH->MMCTPCGR;
   counters->tx_single_collision_packets = ETH->MMCTSCGPR;
   counters->tx_multiple_collision_packets = ETH->MMCTMCGPR;
   counters->rx_unicast_good_packets = ETH->MMCRUPGR;
   counters->rx_crc_error_packets = ETH->MMCRCRCEPR;
   counters->rx_alignment_error_packets = ETH->MMCRAEPR;
#endif
}

static void NetDiag_PrintMacCounters(const char *const label, const NetDiag_MacCounters_t *const counters)
{
   if (!counters->is_available) {
      printk("# eth: MAC hardware counters not available on this SoC\n");
      return;
   }
   printk("# eth (%s): MACCR=0x%08x TE=%u RE=%u %s %s-duplex  DMACSR=0x%08x TBU=%u FBE=%u%s\n", label,
          (unsigned int)counters->maccr, (unsigned int)((counters->maccr >> NET_DIAG_MACCR_TE_BIT) & 1U),
          (unsigned int)((counters->maccr >> NET_DIAG_MACCR_RE_BIT) & 1U),
          (((counters->maccr >> NET_DIAG_MACCR_FES_BIT) & 1U) != 0U) ? "100M" : "10M",
          (((counters->maccr >> NET_DIAG_MACCR_DM_BIT) & 1U) != 0U) ? "full" : "half",
          (unsigned int)counters->dmacsr, (unsigned int)((counters->dmacsr >> NET_DIAG_DMACSR_TBU_BIT) & 1U),
          (unsigned int)((counters->dmacsr >> NET_DIAG_DMACSR_FBE_BIT) & 1U),
          (((counters->dmacsr >> NET_DIAG_DMACSR_FBE_BIT) & 1U) != 0U) ? "  <-- DMA FATAL BUS ERROR" : "");
   printk("# eth (%s): mmc tx_good=%u tx_single_coll=%u tx_multi_coll=%u rx_unicast_good=%u rx_crc_err=%u "
          "rx_align_err=%u%s\n",
          label, (unsigned int)counters->tx_good_packets, (unsigned int)counters->tx_single_collision_packets,
          (unsigned int)counters->tx_multiple_collision_packets, (unsigned int)counters->rx_unicast_good_packets,
          (unsigned int)counters->rx_crc_error_packets, (unsigned int)counters->rx_alignment_error_packets,
          (((counters->mmccr >> NET_DIAG_MMCCR_RSTONRD_BIT) & 1U) != 0U) ? " (counters clear on read)" : "");
}

/* MMC counters either accumulate or, with MMCCR.RSTONRD, clear on every read -
 * in which case the "after" read already IS the delta. */
static uint32_t NetDiag_CounterDelta(const NetDiag_MacCounters_t *const before, uint32_t before_value,
                                     uint32_t after_value)
{
   if (((before->mmccr >> NET_DIAG_MMCCR_RSTONRD_BIT) & 1U) != 0U) {
      return after_value;
   }
   return after_value - before_value; /* unsigned: correct across a wrap */
}

static void NetDiag_PrintLinkAddress(struct net_if *const iface)
{
   const struct net_linkaddr *const link_address = net_if_get_link_addr(iface);
   bool is_all_zero = true;
   size_t index;

   if ((link_address == NULL) || (link_address->len == 0U)) {
      printk("# net: MAC address: NONE  <-- the interface has no link-layer address\n");
      return;
   }
   printk("# net: MAC address: ");
   for (index = 0U; index < link_address->len; index++) {
      printk("%s%02x", (index == 0U) ? "" : ":", link_address->addr[index]);
      if (link_address->addr[index] != 0U) {
         is_all_zero = false;
      }
   }
   if (is_all_zero) {
      printk("  <-- ALL ZERO: every frame from this board will be dropped\n");
   } else if ((link_address->addr[0] & NET_DIAG_MAC_MULTICAST_BIT) != 0U) {
      printk("  <-- MULTICAST BIT SET: invalid as a source, peers drop every frame\n");
   } else {
      printk("\n");
   }
}

/* Runs on the network RX thread for every ICMPv4 echo reply. Claims only the
 * reply this PING command is waiting for; anything else is passed on. */
static enum net_verdict NetDiag_EchoReplyHandler(struct net_icmp_ctx *ctx, struct net_pkt *pkt,
                                                 struct net_icmp_ip_hdr *ip_hdr, struct net_icmp_hdr *icmp_hdr,
                                                 void *user_data)
{
   NET_PKT_DATA_ACCESS_CONTIGUOUS_DEFINE(echo_access, NetDiag_EchoHeader_t);
   NetDiag_PingState_t *const state = &net_diag_ping_state;
   const NetDiag_EchoHeader_t *echo;

   ARG_UNUSED(ctx);
   ARG_UNUSED(icmp_hdr);
   ARG_UNUSED(user_data);

   echo = (const NetDiag_EchoHeader_t *)net_pkt_get_data(pkt, &echo_access);
   if ((echo == NULL) || (ip_hdr == NULL) || (ip_hdr->family != NET_AF_INET) || (ip_hdr->ipv4 == NULL)) {
      return NET_CONTINUE;
   }
   if ((net_ntohs(echo->identifier) != state->identifier) ||
       (net_ntohs(echo->sequence) != state->expected_sequence)) {
      return NET_CONTINUE; /* a late reply, or somebody else's ping */
   }

   (void)memcpy(state->reply_source, ip_hdr->ipv4->src, sizeof(state->reply_source));
   state->reply_ttl = ip_hdr->ipv4->ttl;
   k_sem_give(&state->reply_semaphore);
   return NET_OK;
}
