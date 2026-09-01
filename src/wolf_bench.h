/*******************************************************************************
 * File name:   wolf_bench.h
 *
 * Description: Public interface of WolfBench - wolfCrypt ML-KEM / ML-DSA
 *              measurements, built for SCHEME=wolf-*.
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_WOLF_BENCH_H_
#define COMPARE_PQC_WOLF_BENCH_H_

/************************ Public Functions ************************************/

/**
 * @brief Benchmark every wolfCrypt ML-KEM and ML-DSA level in one run.
 *
 * Uses the same Bench harness, board, clock and CSV schema as the pqm4 images,
 * so host/analyze.py can place wolfCrypt and pqm4 rows side by side without
 * special-casing either provider.
 *
 * Each scheme is gated by a round-trip correctness check first; a scheme that
 * fails is reported and skipped rather than contributing meaningless cycle
 * counts.
 *
 * @pre Bench_Initialize() has been called.
 * @note Only defined when SCHEME_KIND_WOLF is set.
 */
void WolfBench_Run(void);

#endif /* COMPARE_PQC_WOLF_BENCH_H_ */
