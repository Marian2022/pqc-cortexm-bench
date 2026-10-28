/*******************************************************************************
 * File name:   handshake.h
 *
 * Description: HandshakeBench - the board (client) side of the WP5 secure
 *              channel (docs/wp5-protocol-spec.md), measured through the same
 *              Bench harness as every other provider. One "connect" operation
 *              per security-level profile ("pqc-512"/"pqc-768"/"pqc-1024") is
 *              one full handshake attempt: TCP connect, the three flights,
 *              teardown - all inside the measured window, the same way
 *              net_bench.c measures a bare round trip.
 *
 *              The client state machine (WBS T5.3.1/T5.3.2), wired to the
 *              pqm4 registry for ML-KEM/ML-DSA, with the server's raw public
 *              keys pinned in handshake.c (D6). The record layer (T5.3.3) is
 *              not implemented - the handshake completes at ClientFinished.
 *              Peer: host/pqbench/handshake_server.py.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_HANDSHAKE_H_
#define COMPARE_PQC_HANDSHAKE_H_

/************************ Includes ********************************************/

#include "bench_provider.h"

/************************ Public Variables ************************************/

/* One scheme per security level ("pqc-512", "pqc-768", "pqc-1024"), one
 * operation ("connect"). Every attempt's rc lands in the CSV `rc` column
 * verbatim, so a SELFTEST FAIL line always says exactly which step failed. */
extern const BenchProvider_t HandshakeBench_Provider;

#endif /* COMPARE_PQC_HANDSHAKE_H_ */
