/*******************************************************************************
 * File name:   baseline_classic.h
 *
 * Description: Public interface of BaselineClassic - RSA-2048 and ECDSA P-256
 *              reference measurements (thesis objective O3), taken through the
 *              same Bench harness as the PQC schemes.
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_BASELINE_CLASSIC_H_
#define COMPARE_PQC_BASELINE_CLASSIC_H_

/************************ Public Functions ************************************/

/**
 * @brief Benchmark the classical baseline selected at build time.
 *
 * Runs key generation, signing and verification for RSA-2048 or ECDSA P-256,
 * depending on which of SCHEME_KIND_RSA / SCHEME_KIND_ECDSA the build defined,
 * and prints one CSV row per operation.
 *
 * Diagnostics are printed rather than returned: this is a top-level bench entry
 * point whose entire output is the captured serial log, and a partial run must
 * still leave that log self-explanatory.
 *
 * @pre Bench_Initialize() has been called.
 * @note Only defined when SCHEME_KIND_RSA or SCHEME_KIND_ECDSA is set. Callers
 *       must guard the call with the same condition.
 */
void BaselineClassic_RunBenchmarks(void);

#endif /* COMPARE_PQC_BASELINE_CLASSIC_H_ */
