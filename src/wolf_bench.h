/*******************************************************************************
 * File name:   wolf_bench.h
 *
 * Description: WolfBench - wolfCrypt ML-KEM / ML-DSA measurements
 *              (images with the `wolf` feature: wolf-all, unified).
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_WOLF_BENCH_H_
#define COMPARE_PQC_WOLF_BENCH_H_

/************************ Includes ********************************************/

#include <wolfssl/wolfcrypt/settings.h>
#include <wolfssl/wolfcrypt/random.h>

#include "bench_provider.h"

/************************ Public Variables ************************************/

/* Same operation set as pqm4 (keygen/encap/decap/decap-reject and
 * keygen/sign/verify/verify-reject), so the two providers' rows line up. Each
 * scheme is gated by a correctness check; a failing scheme is skipped. */
extern const BenchProvider_t WolfBench_Provider;

/************************ Public Functions ************************************/

/* The wolfCrypt Hash-DRBG every WolfBench operation uses, initialised on first
 * use. Shared with src/rng_bench.c so the RNG row measures the very instance
 * the ML-KEM/ML-DSA rows draw from. Returns 0 or the wc_InitRng() status. */
int WolfBench_GetRng(WC_RNG **const rng);

#endif /* COMPARE_PQC_WOLF_BENCH_H_ */
