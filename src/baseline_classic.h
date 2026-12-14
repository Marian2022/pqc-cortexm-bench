/*******************************************************************************
 * File name:   baseline_classic.h
 *
 * Description: BaselineClassic - RSA-2048 and ECDSA P-256 reference
 *              measurements (thesis objective O3), taken through the same
 *              Bench harness as the PQC schemes (images with the `classic`
 *              feature: classic, kat, unified).
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_BASELINE_CLASSIC_H_
#define COMPARE_PQC_BASELINE_CLASSIC_H_

/*********************** Includes **********************************************/

#include "bench_provider.h"

/*********************** Public Variables **************************************/

/* Operations per scheme: keygen, sign, verify, verify-reject (hash interface,
 * digest precomputed) and sign-msg, verify-msg (message interface, hashing
 * inside the window). Each scheme is gated by sign/verify/tamper-reject on
 * both interfaces before any row is measured. */
extern const BenchProvider_t BaselineClassic_Provider;

#endif /* COMPARE_PQC_BASELINE_CLASSIC_H_ */
