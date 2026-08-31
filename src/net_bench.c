/* SPDX-License-Identifier: Apache-2.0
 *
 * Ethernet transport bring-up and bare TCP round-trip cost (SCHEME=net-test).
 *
 * Stage 3 of the TLS work, and deliberately crypto-free. It answers two
 * questions before TLS is allowed to add its own variables:
 *
 *   1. Does the link come up on this board, and with what address?
 *   2. What does a bare TCP round trip cost, at payload sizes that matter?
 *
 * The second is not a throwaway: PQ handshake latency is only interpretable
 * once transport cost is known and can be subtracted (WBS T5.1.4). The sizes
 * measured here bracket real PQ flights - an ML-DSA-87 signature alone is 4627
 * bytes, well past the 1500-byte Ethernet MTU, so those rows show what
 * segmentation costs before any crypto is involved.
 *
 * The device is the CLIENT and the PC runs the echo server (host/echo_server.py).
 * That matches the eventual TLS roles, so this code carries over rather than
 * being thrown away.
 *
 * Uses the zsock_* API directly rather than the POSIX aliases: it is always
 * available and does not drag in another feature-test-macro dependency.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>

#include "bench.h"

#ifndef PQC_PEER_IP
#define PQC_PEER_IP "192.168.1.100"     /* override with -DPEER_IP=... */
#endif
#ifndef PQC_PEER_PORT
#define PQC_PEER_PORT 5001
#endif

#define NET_BENCH_ITERS 50
#define MAX_PAYLOAD 4608                /* > an ML-DSA-87 signature (4627 -> see note) */

static uint8_t tx_buf[MAX_PAYLOAD];
static uint8_t rx_buf[MAX_PAYLOAD];
static int sock = -1;
static size_t cur_len;

/* One echo exchange: send `cur_len` bytes, read exactly that many back.
 * Short reads are normal on TCP - a payload larger than the MTU arrives in
 * several segments - so the read loops until the full echo is in. */
static int op_echo(void *c)
{
	size_t sent = 0, got = 0;
	ARG_UNUSED(c);

	while (sent < cur_len) {
		ssize_t n = zsock_send(sock, tx_buf + sent, cur_len - sent, 0);

		if (n <= 0) {
			return -1;
		}
		sent += (size_t)n;
	}
	while (got < cur_len) {
		ssize_t n = zsock_recv(sock, rx_buf + got, cur_len - got, 0);

		if (n <= 0) {
			return -2;
		}
		got += (size_t)n;
	}
	/* Correctness matters even here: a silently truncated or corrupted echo
	 * would otherwise be reported as a fast round trip. */
	return memcmp(tx_buf, rx_buf, cur_len) == 0 ? 0 : -3;
}

static int wait_for_link(void)
{
	struct net_if *iface = net_if_get_default();
	char addr[NET_IPV4_ADDR_LEN];

	if (iface == NULL) {
		printk("NET FAIL: no default interface (is the MAC enabled?)\n");
		return -1;
	}

	/* The PHY needs a moment to negotiate; poll rather than assume. */
	for (int i = 0; i < 100; i++) {
		if (net_if_is_up(iface)) {
			break;
		}
		k_msleep(100);
	}
	if (!net_if_is_up(iface)) {
		printk("NET FAIL: interface never came up after 10 s "
		       "(cable? link LED?)\n");
		return -2;
	}

	struct net_if_ipv4 *ipv4 = iface->config.ip.ipv4;

	if (ipv4 == NULL || ipv4->unicast[0].ipv4.address.family != AF_INET) {
		printk("NET FAIL: no IPv4 address configured\n");
		return -3;
	}
	net_addr_ntop(AF_INET, &ipv4->unicast[0].ipv4.address.in_addr,
		      addr, sizeof(addr));

	/* Print the netmask and gateway the stack ACTUALLY applied, not what
	 * the .conf asked for. If the mask is wrong the peer looks off-subnet,
	 * the board ARPs for a gateway that does not exist, and connect()
	 * fails locally - which looks identical to a peer-side firewall drop
	 * unless these are visible. */
	char mask[NET_IPV4_ADDR_LEN], gw[NET_IPV4_ADDR_LEN];
	struct net_in_addr gw_addr = net_if_ipv4_get_gw(iface);

	net_addr_ntop(AF_INET, &ipv4->unicast[0].netmask, mask, sizeof(mask));
	net_addr_ntop(AF_INET, &gw_addr, gw, sizeof(gw));

	printk("# net: link up, ip=%s mask=%s gw=%s peer=%s:%d\n",
	       addr, mask, gw, PQC_PEER_IP, PQC_PEER_PORT);
	return 0;
}

static int connect_peer(void)
{
	struct sockaddr_in peer = { 0 };
	int rc;

	peer.sin_family = AF_INET;
	peer.sin_port = htons(PQC_PEER_PORT);
	if (zsock_inet_pton(AF_INET, PQC_PEER_IP, &peer.sin_addr) != 1) {
		printk("NET FAIL: bad peer address %s\n", PQC_PEER_IP);
		return -1;
	}

	sock = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock < 0) {
		printk("NET FAIL: socket() rc=%d\n", sock);
		return -2;
	}
	int64_t t0 = k_uptime_get();

	rc = zsock_connect(sock, (struct sockaddr *)&peer, sizeof(peer));
	if (rc < 0) {
		int err = errno;
		int64_t elapsed = k_uptime_get() - t0;

		/* errno is the whole diagnosis here, and how long it took
		 * separates "dropped on the wire" from "failed locally":
		 *   ETIMEDOUT      - the SYN went out and nothing came back.
		 *                    Peer firewall, or nothing listening on
		 *                    that port. Takes seconds.
		 *   EHOSTUNREACH   - ARP for the peer never resolved. The peer
		 *   ENETUNREACH      is not actually on our subnet, or the
		 *                    netmask is wrong. Usually fast.
		 *   ECONNREFUSED   - reached the host, port closed. Fast.
		 */
		printk("NET FAIL: connect() to %s:%d rc=%d errno=%d after %lld ms\n",
		       PQC_PEER_IP, PQC_PEER_PORT, rc, err, elapsed);
		printk("#   ETIMEDOUT(%d)=SYN dropped (peer firewall?)  "
		       "EHOSTUNREACH(%d)/ENETUNREACH(%d)=ARP or netmask  "
		       "ECONNREFUSED(%d)=port closed\n",
		       ETIMEDOUT, EHOSTUNREACH, ENETUNREACH, ECONNREFUSED);
		zsock_close(sock);
		sock = -1;
		return -3;
	}
	printk("# net: connected\n");
	return 0;
}

void net_bench_run(void)
{
	/* Payload sizes bracketing real PQ flights: one small control message,
	 * one just under the Ethernet MTU, then two that must be segmented -
	 * roughly an ML-KEM public key and an ML-DSA signature. */
	static const size_t sizes[] = { 64, 1024, 1440, 2048, 4608 };
	struct bench_stats s;
	char label[32];

	if (wait_for_link() != 0 || connect_peer() != 0) {
		return;
	}

	for (size_t i = 0; i < sizeof(tx_buf); i++) {
		tx_buf[i] = (uint8_t)i;          /* recognisable, non-constant */
	}

	for (size_t i = 0; i < ARRAY_SIZE(sizes); i++) {
		cur_len = sizes[i];

		/* Prove the exchange works before measuring it. */
		if (op_echo(NULL) != 0) {
			printk("SELFTEST FAIL (echo %u B)\n", (unsigned)cur_len);
			continue;
		}
		printk("SELFTEST PASS (echo %u B)\n", (unsigned)cur_len);

		snprintk(label, sizeof(label), "tcp-echo-%u", (unsigned)cur_len);
		bench_run(label, "roundtrip", op_echo, NULL, NET_BENCH_ITERS, &s);
	}

	zsock_close(sock);
	sock = -1;
	printk("# net: done. These are BARE transport costs - subtract them "
	       "when reporting handshake latency.\n");
}
