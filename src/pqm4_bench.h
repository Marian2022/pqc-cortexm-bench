/*******************************************************************************
 * File name:   pqm4_bench.h
 *
 * Description: Pqm4Bench - pqm4 ML-KEM / ML-DSA measurements through the run-
 *              time registry (modules/pqc_core/gen/pqc_registry.h). All six
 *              schemes live in one image; the scheme under measurement is
 *              chosen per row, not per build.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_PQM4_BENCH_H_
#define COMPARE_PQC_PQM4_BENCH_H_

/************************ Includes ********************************************/

#include "bench_provider.h"

/************************ Public Variables ************************************/

/* Operations per KEM scheme: keygen, encap, decap, decap-reject.
 * Operations per SIGN scheme: keygen, sign, verify, verify-reject.
 * Every scheme passes a round-trip (and tamper-reject) gate before any of its
 * rows are measured; a failing scheme prints SELFTEST FAIL and is skipped. */
extern const BenchProvider_t Pqm4Bench_Provider;

#endif /* COMPARE_PQC_PQM4_BENCH_H_ */
