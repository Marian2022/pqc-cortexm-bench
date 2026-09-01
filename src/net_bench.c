/*******************************************************************************
 * File name:   net_bench.c
 *
 * Description: NetBench - Ethernet transport bring-up and bare TCP round-trip
 *              cost (SCHEME=net-test).
 *
 *              Stage 3 of the TLS work, and deliberately crypto-free. It
 *              answers two questions before TLS is allowed to add its own
 *              variables:
 *                1. Does the link come up on this board, and with what address?
 *                2. What does a bare TCP round trip cost, at payload sizes
 *                   that matter?
 *
 *              The second is not a throwaway: PQ handshake latency is only
 *              interpretable once transport cost is known and can be
 *              subtracted (WBS T5.1.4). The sizes measured here bracket real
 *              PQ flights - the largest is several times the 1500-byte
 *              Ethernet MTU, so those rows show what segmentation costs before
 *              any crypto is involved.
 *
 *              The device is the CLIENT and the PC runs the echo server
 *              (host/echo_server.py). That matches the eventual TLS roles, so
 *              this code carries over rather than being thrown away.
 *
 *              Uses the zsock_* API directly rather than the POSIX aliases: it
 *              is always available and does not drag in another
 *              feature-test-macro dependency.
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#if defined(SCHEME_KIND_NET)

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>

#include "bench.h"
#include "net_bench.h"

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

/* Fewer iterations than the crypto benches: each one is a full network round
 * trip, so the wall-clock cost per sample is orders of magnitude higher. */
#define NET_BENCH_ITERATION_COUNT 50U

/* Largest payload exchanged, and the size of both transfer buffers.
 *
 * NOTE: this is 4608 B, which is slightly SMALLER than an ML-DSA-87 signature
 * (4627 B). The largest row therefore approximates, but does not fully cover, a
 * worst-case PQ signature flight. Raising it to 4736 B (4627 rounded up to a
 * 128-byte boundary) would close the gap at a cost of 256 B of additional
 * static RAM; that is a measurement-scope decision, so the value is left as it
 * was measured. */
#define NET_BENCH_MAX_PAYLOAD_BYTES 4608U

/* Link bring-up polling. The PHY needs time to auto-negotiate, so the interface
 * state is polled rather than assumed; the product of the two is the 10 s the
 * failure message quotes. */
#define NET_BENCH_LINK_POLL_INTERVAL_MS 100U
#define NET_BENCH_LINK_POLL_ATTEMPTS    100U

/* Label buffer for the per-size CSV scheme column, e.g. "tcp-echo-4608". */
#define NET_BENCH_LABEL_LENGTH_BYTES 32U

/* NetBench_EchoOperation() status codes, reported verbatim in the CSV rc
 * column. Distinct values so a failing row says which half of the exchange
 * broke. */
#define NET_BENCH_ECHO_OK           0
#define NET_BENCH_ECHO_SEND_FAILED  (-1)
#define NET_BENCH_ECHO_RECV_FAILED  (-2)
#define NET_BENCH_ECHO_DATA_MISMATCH (-3)

/************************ Types ***********************************************/

/**
 * @brief State one echo exchange needs, passed through the Bench context.
 *
 * Held in a context rather than in module statics so the socket and the payload
 * size under measurement are visible at the call site and cannot go stale
 * between runs.
 */
typedef struct {
	int socket_fd;                 /**< Connected TCP socket, >= 0. */
	size_t payload_length_bytes;   /**< <= NET_BENCH_MAX_PAYLOAD_BYTES. */
} NetBench_EchoContext_t;

/************************ Private Variables ***********************************/

static uint8_t net_bench_tx_buffer[NET_BENCH_MAX_PAYLOAD_BYTES];
static uint8_t net_bench_rx_buffer[NET_BENCH_MAX_PAYLOAD_BYTES];

/* Payload sizes bracketing real PQ flights: one small control message, one just
 * under the Ethernet MTU, then three that must be segmented - roughly an ML-KEM
 * public key and an ML-DSA signature. */
static const size_t net_bench_payload_sizes[] = { 64U, 1024U, 1440U, 2048U, 4608U };

/************************ Private Function Declarations ***********************/

static int NetBench_EchoOperation(void *context);
static int NetBench_WaitForLink(void);
static int NetBench_ConnectToPeer(int *const socket_fd);
static void NetBench_PrintConnectDiagnostics(int rc, int error_number,
					     int64_t elapsed_ms);

/************************ Public Functions ************************************/

void NetBench_Run(void)
{
	Bench_Stats_t stats = { 0 };
	NetBench_EchoContext_t echo_context = { .socket_fd = -1,
						.payload_length_bytes = 0U };
	char label[NET_BENCH_LABEL_LENGTH_BYTES];
	size_t fill_index;
	size_t size_index;

	if (NetBench_WaitForLink() != 0) {
		return;
	}
	if (NetBench_ConnectToPeer(&echo_context.socket_fd) != 0) {
		return;
	}

	/* Non-constant, position-dependent pattern: a truncated or misaligned
	 * echo shows up as a mismatch, which a buffer of zeroes would hide. */
	for (fill_index = 0U; fill_index < sizeof(net_bench_tx_buffer); fill_index++) {
		net_bench_tx_buffer[fill_index] = (uint8_t)fill_index;
	}

	for (size_index = 0U; size_index < ARRAY_SIZE(net_bench_payload_sizes);
	     size_index++) {
		size_t payload_length_bytes = net_bench_payload_sizes[size_index];

		/* The table and the buffers are edited independently; refuse an
		 * oversized entry rather than run past the buffers. */
		if (payload_length_bytes > sizeof(net_bench_tx_buffer)) {
			printk("# WARNING: payload size %u B exceeds the %u B "
			       "buffer - skipped\n",
			       (unsigned int)payload_length_bytes,
			       (unsigned int)sizeof(net_bench_tx_buffer));
			continue;
		}

		echo_context.payload_length_bytes = payload_length_bytes;

		/* Prove the exchange works before measuring it. */
		if (NetBench_EchoOperation(&echo_context) != NET_BENCH_ECHO_OK) {
			printk("SELFTEST FAIL (echo %u B)\n",
			       (unsigned int)payload_length_bytes);
			continue;
		}
		printk("SELFTEST PASS (echo %u B)\n",
		       (unsigned int)payload_length_bytes);

		/* Truncation would silently merge two rows under one label, so
		 * the buffer is sized for the longest possible size string and
		 * the result is checked. */
		if (snprintk(label, sizeof(label), "tcp-echo-%u",
			     (unsigned int)payload_length_bytes) >= (int)sizeof(label)) {
			printk("# WARNING: label truncated for %u B - skipped\n",
			       (unsigned int)payload_length_bytes);
			continue;
		}

		/* `label` is reused each iteration; Bench_RunOperation() copies
		 * nothing, but it also finishes with the pointer before this
		 * loop overwrites the buffer. */
		(void)Bench_RunOperation(label, "roundtrip", NetBench_EchoOperation,
					 &echo_context, NET_BENCH_ITERATION_COUNT,
					 &stats);
	}

	(void)zsock_close(echo_context.socket_fd);
	echo_context.socket_fd = -1;

	printk("# net: done. These are BARE transport costs - subtract them "
	       "when reporting handshake latency.\n");
}

/************************ Private Functions ***********************************/

/**
 * @brief Send one payload and read exactly the same number of bytes back.
 *
 * Short reads and short writes are normal on TCP - a payload larger than the
 * MTU arrives in several segments - so both directions loop until the full
 * exchange has completed.
 *
 * @param[in,out] context NetBench_EchoContext_t with a connected socket and the
 *                        payload length to exchange.
 *
 * @return NET_BENCH_ECHO_OK when the echo matched byte for byte.
 * @return NET_BENCH_ECHO_SEND_FAILED / NET_BENCH_ECHO_RECV_FAILED on a closed
 *         or failing socket.
 * @return NET_BENCH_ECHO_DATA_MISMATCH if the echoed bytes differ.
 *
 * @pre context is non-NULL and payload_length_bytes <= sizeof the buffers;
 *      guaranteed by NetBench_Run(), which validates before measuring.
 */
static int NetBench_EchoOperation(void *context)
{
	const NetBench_EchoContext_t *const echo_context =
		(const NetBench_EchoContext_t *)context;
	size_t sent_bytes = 0U;
	size_t received_bytes = 0U;

	while (sent_bytes < echo_context->payload_length_bytes) {
		ssize_t chunk_bytes = zsock_send(echo_context->socket_fd,
						 &net_bench_tx_buffer[sent_bytes],
						 echo_context->payload_length_bytes -
							 sent_bytes,
						 0);

		if (chunk_bytes <= 0) {
			return NET_BENCH_ECHO_SEND_FAILED;
		}
		sent_bytes += (size_t)chunk_bytes;
	}

	while (received_bytes < echo_context->payload_length_bytes) {
		ssize_t chunk_bytes = zsock_recv(echo_context->socket_fd,
						 &net_bench_rx_buffer[received_bytes],
						 echo_context->payload_length_bytes -
							 received_bytes,
						 0);

		if (chunk_bytes <= 0) {
			return NET_BENCH_ECHO_RECV_FAILED;
		}
		received_bytes += (size_t)chunk_bytes;
	}

	/* Correctness matters even here: a silently truncated or corrupted echo
	 * would otherwise be reported as a fast round trip. */
	if (memcmp(net_bench_tx_buffer, net_bench_rx_buffer,
		   echo_context->payload_length_bytes) != 0) {
		return NET_BENCH_ECHO_DATA_MISMATCH;
	}

	return NET_BENCH_ECHO_OK;
}

/**
 * @brief Wait for the default interface to come up and report its addressing.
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

	if (iface == NULL) {
		printk("NET FAIL: no default interface (is the MAC enabled?)\n");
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
	if ((ipv4_config == NULL) ||
	    (ipv4_config->unicast[0].ipv4.address.family != AF_INET)) {
		printk("NET FAIL: no IPv4 address configured\n");
		return -3;
	}

	/* Print the netmask and gateway the stack ACTUALLY applied, not what the
	 * .conf asked for. If the mask is wrong the peer looks off-subnet, the
	 * board ARPs for a gateway that does not exist, and connect() fails
	 * locally - which looks identical to a peer-side firewall drop unless
	 * these values are visible. */
	gateway_address = net_if_ipv4_get_gw(iface);
	(void)net_addr_ntop(AF_INET, &ipv4_config->unicast[0].ipv4.address.in_addr,
			    address_text, sizeof(address_text));
	(void)net_addr_ntop(AF_INET, &ipv4_config->unicast[0].netmask,
			    netmask_text, sizeof(netmask_text));
	(void)net_addr_ntop(AF_INET, &gateway_address, gateway_text,
			    sizeof(gateway_text));

	printk("# net: link up, ip=%s mask=%s gw=%s peer=%s:%d\n",
	       address_text, netmask_text, gateway_text, PQC_PEER_IP, PQC_PEER_PORT);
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
	struct sockaddr_in peer_address = { 0 };
	int64_t connect_start_ms;
	int local_socket_fd;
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
	rc = zsock_connect(local_socket_fd, (struct sockaddr *)&peer_address,
			   sizeof(peer_address));
	if (rc < 0) {
		/* Capture errno immediately: any intervening call may clobber it. */
		int error_number = errno;

		NetBench_PrintConnectDiagnostics(rc, error_number,
						 k_uptime_get() - connect_start_ms);
		(void)zsock_close(local_socket_fd);
		return -3;
	}

	*socket_fd = local_socket_fd;
	printk("# net: connected\n");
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
static void NetBench_PrintConnectDiagnostics(int rc, int error_number,
					     int64_t elapsed_ms)
{
	printk("NET FAIL: connect() to %s:%d rc=%d errno=%d after %lld ms\n",
	       PQC_PEER_IP, PQC_PEER_PORT, rc, error_number, elapsed_ms);
	printk("#   ETIMEDOUT(%d)=SYN dropped (peer firewall?)  "
	       "EHOSTUNREACH(%d)/ENETUNREACH(%d)=ARP or netmask  "
	       "ECONNREFUSED(%d)=port closed\n",
	       ETIMEDOUT, EHOSTUNREACH, ENETUNREACH, ECONNREFUSED);
}

#endif /* SCHEME_KIND_NET */
