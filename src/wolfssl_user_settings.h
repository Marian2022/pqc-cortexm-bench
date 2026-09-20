/*******************************************************************************
 * File name:   wolfssl_user_settings.h
 *
 * Description: wolfSSL build configuration for the benchmark images, selected
 *              through CONFIG_WOLFSSL_SETTINGS_FILE.
 *
 *              wolfSSL's stock Zephyr settings build both PQC families for
 *              minimum SIZE. Measuring that against pqm4's speed-optimized m4f
 *              would report a configuration artifact as an implementation
 *              difference - NO_LARGE_CODE alone likely bypasses wolfSSL's own
 *              thumb2-mlkem-asm.S, the very code under comparison. So inherit
 *              their defaults, then switch the PQC paths to speed. (The size
 *              paths are worth measuring, but against pqm4's m4fstack.)
 *
 *              DYNAMIC_KEYS is dropped too, so keys are static and malloc
 *              stays out of the measured region as it does for pqm4.
 *
 *              Macro names below are wolfSSL's; upstream spelling kept.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef PQC_BENCH_WOLFSSL_USER_SETTINGS_H
#define PQC_BENCH_WOLFSSL_USER_SETTINGS_H

/* Inherit wolfSSL's Zephyr defaults, then override the PQC knobs.
 *
 * Their user_settings.h is a dispatcher: with WOLFSSL_SETTINGS_FILE defined it
 * includes THIS file instead of its own defaults, so a plain #include bounces
 * straight back and their include guard blocks the re-entry - leaving wolfSSL
 * unconfigured and every ML-KEM/ML-DSA declaration gone. Undefining both makes
 * the re-inclusion take their default branch; the macro is restored after.
 * Fails loudly at compile time if upstream restructures. */
#undef WOLFSSL_SETTINGS_FILE
#undef USER_SETTINGS_H
#include <user_settings.h>
#define WOLFSSL_SETTINGS_FILE "wolfssl_user_settings.h"

/* ---- RNG: keep wolfCrypt self-contained ----
 *
 * Their settings react to CONFIG_MBEDTLS_PSA_CRYPTO_C with WOLFSSL_HAVE_PSA +
 * WC_NO_HASHDRBG, but random.h has no PSA branch and hits "No RNG source
 * defined!" - which is why the two libraries could not share an image.
 *
 * Undoing it is also measurement-correct: RNG sits on the keygen path, so
 * otherwise wolfCrypt's keygen figures would depend on whether Mbed TLS was
 * linked in. wolfCrypt keeps its own Hash-DRBG, seeded from the STM32 entropy
 * driver. random.h re-derives HAVE_HASHDRBG once WC_NO_HASHDRBG is gone. */
#ifdef WC_NO_HASHDRBG
#undef WC_NO_HASHDRBG
#endif
#ifdef WOLFSSL_HAVE_PSA
#undef WOLFSSL_HAVE_PSA
#endif
#ifdef WOLFSSL_PSA_GLOBAL_LOCK
#undef WOLFSSL_PSA_GLOBAL_LOCK
#endif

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
