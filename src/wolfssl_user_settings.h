/*******************************************************************************
 * File name:   wolfssl_user_settings.h
 *
 * Description: wolfSSL build configuration for the benchmark images, selected
 *              through CONFIG_WOLFSSL_SETTINGS_FILE.
 *
 *              WHY THIS EXISTS
 *              wolfSSL's stock Zephyr user_settings.h configures BOTH PQC
 *              families for minimum size:
 *                ML-KEM: WOLFSSL_MLKEM_{NO_LARGE_CODE,SMALL,MAKEKEY_SMALL_MEM,
 *                        ENCAPSULATE_SMALL_MEM,DYNAMIC_KEYS}
 *                ML-DSA: WOLFSSL_MLDSA_{NO_LARGE_CODE,SMALL,VERIFY_SMALL_MEM,
 *                        DYNAMIC_KEYS,SIGN_SMALL_MEM,MAKE_KEY_SMALL_MEM}
 *
 *              Benchmarking that against pqm4's SPEED-optimized m4fspeed / m4f
 *              would compare a small build against a fast one and report a
 *              configuration artifact as if it were a property of the
 *              implementations. NO_LARGE_CODE in particular is likely to
 *              bypass wolfSSL's own thumb2-mlkem-asm.S, which is exactly the
 *              code the comparison is about.
 *
 *              So: start from their settings, then switch the PQC paths to
 *              speed. The size paths remain interesting - but their honest
 *              counterpart is pqm4's m4fstack (low-RAM) variant, measured as a
 *              separate axis, not against m4fspeed.
 *
 *              DYNAMIC_KEYS is also dropped so key structures can be
 *              statically allocated. That keeps malloc out of the measured
 *              region, matching how the pqm4 images use static buffers -
 *              otherwise allocator behaviour leaks into the numbers.
 *
 *              This file configures a third-party library, so every macro name
 *              below is wolfSSL's and keeps its upstream spelling.
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef PQC_BENCH_WOLFSSL_USER_SETTINGS_H
#define PQC_BENCH_WOLFSSL_USER_SETTINGS_H

/* Start from wolfSSL's own Zephyr defaults, then override the PQC knobs.
 *
 * Getting at them takes a small trick. Their user_settings.h is a dispatcher:
 *
 *     #ifdef WOLFSSL_SETTINGS_FILE
 *     #include WOLFSSL_SETTINGS_FILE      <- this file
 *     #else
 *     ...their whole default configuration...
 *     #endif
 *
 * so a plain #include from here bounces straight back, and their
 * USER_SETTINGS_H guard then blocks the re-entry - leaving wolfSSL with no
 * configuration at all, and every ML-KEM and ML-DSA declaration vanishing
 * along with it.
 *
 * Undefining both macros makes the re-inclusion take their fallback branch, so
 * we inherit the full default configuration and can then adjust it. Restoring
 * WOLFSSL_SETTINGS_FILE afterwards keeps the build definition intact for any
 * other consumer that inspects it.
 *
 * If wolfSSL restructures this header upstream, this fails loudly at compile
 * time rather than silently producing a misconfigured build.
 */
#undef WOLFSSL_SETTINGS_FILE
#undef USER_SETTINGS_H
#include <user_settings.h>
#define WOLFSSL_SETTINGS_FILE "wolfssl_user_settings.h"

/* ---- ML-KEM: size -> speed ---- */
#ifdef WOLFSSL_MLKEM_NO_LARGE_CODE
#undef WOLFSSL_MLKEM_NO_LARGE_CODE
#endif
#ifdef WOLFSSL_MLKEM_SMALL
#undef WOLFSSL_MLKEM_SMALL
#endif
#ifdef WOLFSSL_MLKEM_MAKEKEY_SMALL_MEM
#undef WOLFSSL_MLKEM_MAKEKEY_SMALL_MEM
#endif
#ifdef WOLFSSL_MLKEM_ENCAPSULATE_SMALL_MEM
#undef WOLFSSL_MLKEM_ENCAPSULATE_SMALL_MEM
#endif
#ifdef WOLFSSL_MLKEM_DYNAMIC_KEYS
#undef WOLFSSL_MLKEM_DYNAMIC_KEYS
#endif

/* ---- ML-DSA: size -> speed ---- */
#ifdef WOLFSSL_MLDSA_NO_LARGE_CODE
#undef WOLFSSL_MLDSA_NO_LARGE_CODE
#endif
#ifdef WOLFSSL_MLDSA_SMALL
#undef WOLFSSL_MLDSA_SMALL
#endif
#ifdef WOLFSSL_MLDSA_VERIFY_SMALL_MEM
#undef WOLFSSL_MLDSA_VERIFY_SMALL_MEM
#endif
#ifdef WOLFSSL_MLDSA_SIGN_SMALL_MEM
#undef WOLFSSL_MLDSA_SIGN_SMALL_MEM
#endif
#ifdef WOLFSSL_MLDSA_MAKE_KEY_SMALL_MEM
#undef WOLFSSL_MLDSA_MAKE_KEY_SMALL_MEM
#endif
#ifdef WOLFSSL_MLDSA_DYNAMIC_KEYS
#undef WOLFSSL_MLDSA_DYNAMIC_KEYS
#endif

/* All three ML-KEM security levels, so one image covers the same KEM matrix as
 * the pqm4 SCHEME=all image.
 *
 * The ML-DSA levels (44 / 65 / 87) are NOT forced here: they are inherited from
 * the wolfSSL defaults included above, which enable all three. src/wolf_bench.c
 * benchmarks all three, so if an upstream change ever narrows that default the
 * failure is loud - wc_MlDsaKey_SetParams() rejects the level and the SELFTEST
 * line for that scheme reports FAIL rather than silently skipping it. */
#define WOLFSSL_WC_ML_KEM_512
#define WOLFSSL_WC_ML_KEM_768
#define WOLFSSL_WC_ML_KEM_1024

#endif /* PQC_BENCH_WOLFSSL_USER_SETTINGS_H */
