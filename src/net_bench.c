/*******************************************************************************
 * File name:   net_bench.c
 *
 * Description: NetBench - Ethernet transport bring-up and bare TCP round-trip
 *              cost (images with the `net` feature: net-test, unified).
 *
 *              Crypto-free: transport cost has to be known before PQ handshake
 *              latency means anything (WBS T5.1.4). Payload sizes bracket real
 *              PQ flights, the largest past the Ethernet MTU, so those rows
 *              show segmentation cost on its own.
 *
 *              The interface is held administratively DOWN from boot until the
 *              transport rows run (NetBench_Prepare), so ARP, TCP timers and
 *              the stack's threads are idle while crypto is measured in the
 *              same image. Frames still arriving from the LAN can raise MAC
 *              interrupts; unplug the cable for a fully quiet crypto run.
 *
 *              Device is the client, PC runs host/echo_server.py - the roles
 *              TLS will use. zsock_* is used directly to avoid another
 *              feature-test-macro dependency.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "net_bench.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/printk.h>

#include "bench.h"

/************************ Defines *********************************************/

/* Peer address, fixed at build time by the top-level CMakeLists from
 * -DPEER_IP / -DPEER_PORT (which also validates the dotted quad). The defaults
 * exist only so the file compiles outside that build. */
#ifndef PQC_PEER_IP
#define PQC_PEER_IP "192.168.1.100"
#endif
#ifndef PQC_PEER_PORT
#define PQC_PEER_PORT 5001
#endif

#define NET_BENCH_PROVIDER_NAME "transport"
#define NET_BENCH_OP_ROUNDTRIP  "roundtrip"

/* Fewer iterations than the crypto benches: each one is a full network round
 * trip, so the wall-clock cost per sample is orders of magnitude higher. Used
 * when a request gives no count. */
#define NET_BENCH_DEFAULT_ITERATION_COUNT 50U

/* Largest payload and the size of both transfer buffers: an ML-DSA-87 signature
 * (4627 B) rounded up to a 128-byte boundary, so the largest rows fully cover a
 * worst-case PQ signature flight. */
#define NET_BENCH_MAX_PAYLOAD_BYTES 4736U

/* The PHY needs time to auto-negotiate, so link state is polled. Product of the
 * two is the 10 s the failure message quotes. */
#define NET_BENCH_LINK_POLL_INTERVAL_MS 100U
#define NET_BENCH_LINK_POLL_ATTEMPTS    100U

/* Per-size CSV label, e.g. "tcp-echo-4627". */
#define NET_BENCH_LABEL_LENGTH_BYTES 32U
#define NET_BENCH_LABEL_FORMAT       "tcp-echo-%u"

/* Reported verbatim in the CSV rc column; distinct so a failing row says which
 * half of the exchange broke. */
#define NET_BENCH_ECHO_OK            0
#define NET_BENCH_ECHO_SEND_FAILED   (-1)
#define NET_BENCH_ECHO_RECV_FAILED   (-2)
#define NET_BENCH_ECHO_DATA_MISMATCH (-3)

/************************ Types ***********************************************/

/* In a context rather than module statics so the socket and payload size are
 * visible at the call site and cannot go stale between runs. */
typedef struct {
   int socket_fd;               /* connected TCP socket, >= 0        */
   size_t payload_length_bytes; /* <= NET_BENCH_MAX_PAYLOAD_BYTES    */
} NetBench_EchoContext_t;

/************************ Private Variables ***********************************/

static uint8_t net_bench_tx_buffer[NET_BENCH_MAX_PAYLOAD_BYTES];
static uint8_t net_bench_rx_buffer[NET_BENCH_MAX_PAYLOAD_BYTES];

/* Payload sizes bracketing real PQ flights: one small control message, two just
 * under the Ethernet MTU, then segmented ones - roughly an ML-KEM public key,
 * exactly one ML-DSA-87 signature, and the buffer maximum. */
static const size_t net_bench_payload_sizes[] = {64U, 1024U, 1440U, 2048U, 4627U, 4736U};

/************************ Private Function Declarations ***********************/

static int NetBench_Run(const BenchProvider_Request_t *const request);
static void NetBench_ListCells(BenchProvider_CellVisitor_t visitor, void *user_context);
static int NetBench_EchoOperation(void *context);
static int NetBench_WaitForLink(void);
static int NetBench_ConnectToPeer(int *const socket_fd);
static void NetBench_PrintConnectDiagnostics(int rc, int error_number, int64_t elapsed_ms);
static bool NetBench_FormatLabel(char *const label, size_t label_bytes, size_t payload_length_bytes);

/************************ Public Variables ************************************/

const BenchProvider_t NetBench_Provider = {
      .name = NET_BENCH_PROVIDER_NAME,
      .run = NetBench_Run,
      .list_cells = NetBench_ListCells,
};

/************************ Public Functions ************************************/

void NetBench_Prepare(void)
{
   struct net_if *const iface = net_if_get_default();
   int rc;

   if (iface == NULL) {
      return;
   }
   if (!IS_ENABLED(CONFIG_PQC_NET_HOLD_DOWN)) {
      /* Diagnostic configuration only: crypto rows measured with this are
		 * not comparable with the published ones, so the banner says it. */
      printk("# net: interface LEFT UP at boot (CONFIG_PQC_NET_HOLD_DOWN=n) - board answers ping, "
             "but crypto rows run with the network stack active\n");
      return;
   }
   rc = net_if_down(iface);
   if ((rc != 0) && (rc != -EALREADY)) {
      printk("# WARNING: net_if_down rc=%d - network stack stays active "
             "during the crypto rows\n",
             rc);
      return;
   }
   printk("# net: interface held down until the transport rows run\n");
}

int NetBench_BringUpLink(void)
{
   return NetBench_WaitForLink();
}

/************************ Private Functions ***********************************/

static int NetBench_Run(const BenchProvider_Request_t *const request)
{
   const uint32_t iterations = BenchProvider_ResolveIterations(request, NET_BENCH_DEFAULT_ITERATION_COUNT);
   Bench_Stats_t stats;
   NetBench_EchoContext_t echo_context = {.socket_fd = -1, .payload_length_bytes = 0U};
   char label[NET_BENCH_LABEL_LENGTH_BYTES];
   bool is_any_selected = false;
   int rows = 0;
   size_t fill_index;
   size_t size_index;

   if (!Bench_MatchesFilter(request->operation_filter, NET_BENCH_OP_ROUNDTRIP)) {
      return 0;
   }
   for (size_index = 0U; size_index < ARRAY_SIZE(net_bench_payload_sizes); size_index++) {
      if (NetBench_FormatLabel(label, sizeof(label), net_bench_payload_sizes[size_index]) &&
          Bench_MatchesFilter(request->scheme_filter, label)) {
         is_any_selected = true;
      }
   }
   if (!is_any_selected) {
      return 0;
   }

   Bench_SetProvider(NET_BENCH_PROVIDER_NAME);

   if (NetBench_WaitForLink() != 0) {
      return -1;
   }
   if (NetBench_ConnectToPeer(&echo_context.socket_fd) != 0) {
      return -2;
   }

   /* Non-constant, position-dependent pattern: a truncated or misaligned
	 * echo shows up as a mismatch, which a buffer of zeroes would hide. */
   for (fill_index = 0U; fill_index < sizeof(net_bench_tx_buffer); fill_index++) {
      net_bench_tx_buffer[fill_index] = (uint8_t)fill_index;
   }

   for (size_index = 0U; size_index < ARRAY_SIZE(net_bench_payload_sizes); size_index++) {
      size_t payload_length_bytes = net_bench_payload_sizes[size_index];

      /* Truncation would merge two rows under one label. */
      if (!NetBench_FormatLabel(label, sizeof(label), payload_length_bytes)) {
         printk("# WARNING: label truncated for %u B - skipped\n", (unsigned int)payload_length_bytes);
         continue;
      }
      if (!Bench_MatchesFilter(request->scheme_filter, label)) {
         continue;
      }
      /* Table and buffers are edited independently. */
      if (payload_length_bytes > sizeof(net_bench_tx_buffer)) {
         printk("# WARNING: payload size %u B exceeds the %u B "
                "buffer - skipped\n",
                (unsigned int)payload_length_bytes, (unsigned int)sizeof(net_bench_tx_buffer));
         continue;
      }

      echo_context.payload_length_bytes = payload_length_bytes;

      /* Prove the exchange works before measuring it. */
      if (NetBench_EchoOperation(&echo_context) != NET_BENCH_ECHO_OK) {
         printk("SELFTEST FAIL (%s)\n", label);
         continue;
      }
      printk("SELFTEST PASS (%s)\n", label);

      /* The row copies the label, so reusing the buffer is safe. */
      (void)Bench_RunOperation(label, NET_BENCH_OP_ROUNDTRIP, NetBench_EchoOperation, &echo_context, iterations,
                               &stats);
      rows++;
   }

   (void)zsock_close(echo_context.socket_fd);
   echo_context.socket_fd = -1;

   printk("# net: done. These are BARE transport costs - subtract them "
          "when reporting handshake latency.\n");
   return rows;
}

static void NetBench_ListCells(BenchProvider_CellVisitor_t visitor, void *user_context)
{
   char label[NET_BENCH_LABEL_LENGTH_BYTES];
   size_t size_index;

   for (size_index = 0U; size_index < ARRAY_SIZE(net_bench_payload_sizes); size_index++) {
      if (NetBench_FormatLabel(label, sizeof(label), net_bench_payload_sizes[size_index])) {
         visitor(NET_BENCH_PROVIDER_NAME, label, NET_BENCH_OP_ROUNDTRIP, user_context);
      }
   }
}

static bool NetBench_FormatLabel(char *const label, size_t label_bytes, size_t payload_length_bytes)
{
   int written = snprintk(label, label_bytes, NET_BENCH_LABEL_FORMAT, (unsigned int)payload_length_bytes);

   return (written > 0) && ((size_t)written < label_bytes);
}

/**
 * @brief Send one payload and read exactly the same number of bytes back.
 *
 * Short reads and short writes are normal on TCP - a payload larger than the
 * MTU arrives in several segments - so both directions loop until the full
 * exchange has completed.
 *
 * @return NET_BENCH_ECHO_OK when the echo matched byte for byte.
 * @return NET_BENCH_ECHO_SEND_FAILED / NET_BENCH_ECHO_RECV_FAILED on a closed
 *         or failing socket.
 * @return NET_BENCH_ECHO_DATA_MISMATCH if the echoed bytes differ.
 *
 * @pre payload_length_bytes <= sizeof the buffers; guaranteed by NetBench_Run().
 */
static int NetBench_EchoOperation(void *context)
{
   const NetBench_EchoContext_t *const echo_context = (const NetBench_EchoContext_t *)context;
   size_t sent_bytes = 0U;
   size_t received_bytes = 0U;

   while (sent_bytes < echo_context->payload_length_bytes) {
      ssize_t chunk_bytes = zsock_send(echo_context->socket_fd, &net_bench_tx_buffer[sent_bytes],
                                       echo_context->payload_length_bytes - sent_bytes, 0);

      if (chunk_bytes <= 0) {
         return NET_BENCH_ECHO_SEND_FAILED;
      }
      sent_bytes += (size_t)chunk_bytes;
   }

   while (received_bytes < echo_context->payload_length_bytes) {
      ssize_t chunk_bytes = zsock_recv(echo_context->socket_fd, &net_bench_rx_buffer[received_bytes],
                                       echo_context->payload_length_bytes - received_bytes, 0);

      if (chunk_bytes <= 0) {
         return NET_BENCH_ECHO_RECV_FAILED;
      }
      received_bytes += (size_t)chunk_bytes;
   }

   /* Correctness matters even here: a silently truncated or corrupted echo
	 * would otherwise be reported as a fast round trip. */
   if (memcmp(net_bench_tx_buffer, net_bench_rx_buffer, echo_context->payload_length_bytes) != 0) {
      return NET_BENCH_ECHO_DATA_MISMATCH;
   }

   return NET_BENCH_ECHO_OK;
}

/**
 * @brief Bring the default interface up, wait for the link and report its
 *        addressing.
 *
 * @return 0 when the link is up with an IPv4 address, negative otherwise.
 */
static int NetBench_WaitForLink(void)
{
   struct net_if *iface = net_if_get_default();
   struct net_if_ipv4 *ipv4_config;
   struct net_in_addr gateway_address;
   char address_text[NET_IPV4_ADDR_LEN];
   char netmask_text[NET_IPV4_ADDR_LEN];
   char gateway_text[NET_IPV4_ADDR_LEN];
   uint32_t poll_index;
   int rc;

   if (iface == NULL) {
      printk("NET FAIL: no default interface (is the MAC enabled?)\n");
      return -1;
   }

   /* Undo NetBench_Prepare(). -EALREADY just means it was never taken
	 * down. */
   rc = net_if_up(iface);
   if ((rc != 0) && (rc != -EALREADY)) {
      printk("NET FAIL: net_if_up rc=%d\n", rc);
      return -1;
   }

   for (poll_index = 0U; poll_index < NET_BENCH_LINK_POLL_ATTEMPTS; poll_index++) {
      if (net_if_is_up(iface)) {
         break;
      }
      k_msleep(NET_BENCH_LINK_POLL_INTERVAL_MS);
   }
   if (!net_if_is_up(iface)) {
      printk("NET FAIL: interface never came up after 10 s "
             "(cable? link LED?)\n");
      return -2;
   }

   ipv4_config = iface->config.ip.ipv4;
   if ((ipv4_config == NULL) || (ipv4_config->unicast[0].ipv4.address.family != AF_INET)) {
      printk("NET FAIL: no IPv4 address configured\n");
      return -3;
   }

   /* Print the netmask and gateway the stack ACTUALLY applied, not what the
	 * .conf asked for. If the mask is wrong the peer looks off-subnet, the
	 * board ARPs for a gateway that does not exist, and connect() fails
	 * locally - which looks identical to a peer-side firewall drop unless
	 * these values are visible. */
   gateway_address = net_if_ipv4_get_gw(iface);
   (void)net_addr_ntop(AF_INET, &ipv4_config->unicast[0].ipv4.address.in_addr, address_text, sizeof(address_text));
   (void)net_addr_ntop(AF_INET, &ipv4_config->unicast[0].netmask, netmask_text, sizeof(netmask_text));
   (void)net_addr_ntop(AF_INET, &gateway_address, gateway_text, sizeof(gateway_text));

   printk("# net: link up, ip=%s mask=%s gw=%s peer=%s:%d\n", address_text, netmask_text, gateway_text, PQC_PEER_IP,
          PQC_PEER_PORT);
   return 0;
}

/**
 * @brief Open a TCP connection to the build-time peer.
 *
 * @param[out] socket_fd Receives the connected socket on success, and is left
 *                       untouched on failure.
 *
 * @return 0 on success, negative on failure (diagnosed on the console).
 */
static int NetBench_ConnectToPeer(int *const socket_fd)
{
   struct sockaddr_in peer_address = {0};
   int64_t connect_start_ms;
   int local_socket_fd;
   int no_delay_option;
   int rc;

   if (socket_fd == NULL) {
      return -1;
   }

   peer_address.sin_family = AF_INET;
   peer_address.sin_port = htons(PQC_PEER_PORT);
   if (zsock_inet_pton(AF_INET, PQC_PEER_IP, &peer_address.sin_addr) != 1) {
      printk("NET FAIL: bad peer address %s\n", PQC_PEER_IP);
      return -1;
   }

   local_socket_fd = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
   if (local_socket_fd < 0) {
      printk("NET FAIL: socket() rc=%d\n", local_socket_fd);
      return -2;
   }

   connect_start_ms = k_uptime_get();
   rc = zsock_connect(local_socket_fd, (struct sockaddr *)&peer_address, sizeof(peer_address));
   if (rc < 0) {
      /* Capture errno immediately: any intervening call may clobber it. */
      int error_number = errno;

      NetBench_PrintConnectDiagnostics(rc, error_number, k_uptime_get() - connect_start_ms);
      (void)zsock_close(local_socket_fd);
      return -3;
   }

   /* Disable Nagle's algorithm. Zephyr's TCP implements it, so a segmented
	 * payload can hold its last partial segment until the previous one is
	 * ACKed - and a Windows peer delays ACKs by up to 200 ms. That stall
	 * would land inside the measured round trip and show up as a bimodal
	 * tail on the large-payload rows. host/pqbench/server.py sets the same
	 * option on its side. */
   no_delay_option = 1;
   rc = zsock_setsockopt(local_socket_fd, NET_IPPROTO_TCP, ZSOCK_TCP_NODELAY, &no_delay_option,
                         sizeof(no_delay_option));
   if (rc < 0) {
      printk("NET FAIL: setsockopt(TCP_NODELAY) rc=%d errno=%d\n", rc, errno);
      (void)zsock_close(local_socket_fd);
      return -4;
   }

   *socket_fd = local_socket_fd;
   printk("# net: connected (TCP_NODELAY)\n");
   return 0;
}

/* errno is the whole diagnosis for a failed connect, and how long it took
 * separates "dropped on the wire" from "failed locally":
 *   ETIMEDOUT    - the SYN went out and nothing came back. Peer firewall, or
 *                  nothing listening on that port. Takes seconds.
 *   EHOSTUNREACH - ARP for the peer never resolved. The peer is not actually on
 *   ENETUNREACH    our subnet, or the netmask is wrong. Usually fast.
 *   ECONNREFUSED - reached the host, port closed. Fast.
 * The numeric values are printed because they are toolchain-dependent and the
 * reader has only the serial log to work from. */
static void NetBench_PrintConnectDiagnostics(int rc, int error_number, int64_t elapsed_ms)
{
   printk("NET FAIL: connect() to %s:%d rc=%d errno=%d after %lld ms\n", PQC_PEER_IP, PQC_PEER_PORT, rc, error_number,
          elapsed_ms);
   printk("#   ETIMEDOUT(%d)=SYN dropped (peer firewall?)  "
          "EHOSTUNREACH(%d)/ENETUNREACH(%d)=ARP or netmask  "
          "ECONNREFUSED(%d)=port closed\n",
          ETIMEDOUT, EHOSTUNREACH, ENETUNREACH, ECONNREFUSED);
}
