/*******************************************************************************
 * File name:   net_bench.h
 *
 * Description: NetBench - Ethernet bring-up and bare TCP round-trip cost
 *              (images with the `net` feature: net-test, handshake-test,
 *              unified).
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_NET_BENCH_H_
#define COMPARE_PQC_NET_BENCH_H_

/************************ Includes ********************************************/

#include "bench_provider.h"

/************************ Public Variables ************************************/

/* Schemes "tcp-echo-<bytes>", one operation "roundtrip". Crypto-free on
 * purpose: handshake latency only means something once the transport cost
 * underneath it is known. Peer address is fixed at build time (-DPEER_IP). */
extern const BenchProvider_t NetBench_Provider;

/************************ Public Functions ************************************/

/* Call once at boot, before any crypto row: takes the default interface
 * administratively down so the network stack is idle while crypto is measured.
 * The transport run brings it back up. CONFIG_PQC_NET_HOLD_DOWN=n skips the
 * hold-down (the board then answers ping from boot) and says so. */
void NetBench_Prepare(void);

/* Bring the default interface up, wait (bounded) for the link and print the
 * addressing the stack actually applied - the same step every transport run
 * starts with. The interface is left up. Returns 0 when the link is up with an
 * IPv4 address, negative otherwise (diagnosed on the console). */
int NetBench_WaitForLink(void);

#endif /* COMPARE_PQC_NET_BENCH_H_ */
