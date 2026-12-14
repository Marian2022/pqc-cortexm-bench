/*******************************************************************************
 * File name:   rng_bench.h
 *
 * Description: RngBench - the cost of drawing randomness, per source.
 *
 *              Keygen, encapsulation and (hedged) ML-DSA signing all draw
 *              randomness INSIDE their measured window, and the providers draw
 *              from different sources: pqm4 from Zephyr's CSPRNG, wolfCrypt from
 *              its own Hash-DRBG, Mbed TLS from the PSA DRBG. These rows measure
 *              one 32-byte draw from each source, so the RNG share of every
 *              provider's rows can be computed and reported rather than
 *              silently folded into the algorithm comparison.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_RNG_BENCH_H_
#define COMPARE_PQC_RNG_BENCH_H_

/************************ Includes ********************************************/

#include "bench_provider.h"

/************************ Public Variables ************************************/

/* Provider "rng", operation "gen32". Schemes, depending on the image:
 *   zephyr-csprng   sys_csrand_get()        - pqm4's randombytes() path
 *   stm32-trng      entropy_get_entropy()   - the raw hardware source
 *   wolfcrypt-drbg  wc_RNG_GenerateBlock()  - images with wolfCrypt
 *   psa-drbg        psa_generate_random()   - images with Mbed TLS */
extern const BenchProvider_t RngBench_Provider;

#endif /* COMPARE_PQC_RNG_BENCH_H_ */
