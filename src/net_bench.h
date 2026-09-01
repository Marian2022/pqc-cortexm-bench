/*******************************************************************************
 * File name:   net_bench.h
 *
 * Description: Public interface of NetBench - Ethernet bring-up and bare TCP
 *              round-trip cost, built for SCHEME=net-test.
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_NET_BENCH_H_
#define COMPARE_PQC_NET_BENCH_H_

/************************ Public Functions ************************************/

/**
 * @brief Bring up the Ethernet link and measure bare TCP round-trip cost.
 *
 * Deliberately crypto-free. It answers two questions before TLS is allowed to
 * add its own variables: does the link come up on this board and with what
 * address, and what does a TCP round trip cost at the payload sizes that
 * matter. PQ handshake latency is only interpretable once the transport cost
 * underneath it is known and can be subtracted (WBS T5.1.4).
 *
 * The device is the client; the PC runs host/echo_server.py. That matches the
 * eventual TLS roles, so this code carries over rather than being discarded.
 *
 * @pre Bench_Initialize() has been called.
 * @pre The peer address is fixed at build time via -DPEER_IP / -DPEER_PORT.
 * @note Only defined when SCHEME_KIND_NET is set.
 */
void NetBench_Run(void);

#endif /* COMPARE_PQC_NET_BENCH_H_ */
