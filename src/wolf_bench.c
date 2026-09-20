/*******************************************************************************
 * File name:   wolf_bench.c
 *
 * Description: WolfBench - wolfCrypt ML-KEM / ML-DSA measurements. Same
 *              harness, board, clock and CSV schema as pqm4, and the same
 *              operation set (including the rejection paths), so both
 *              providers' rows compare directly.
 *
 *              Expect an asymmetry: wolfSSL has Cortex-M assembly for ML-KEM
 *              and Keccak but none for ML-DSA, where pqm4 has both.
 *
 *              Fairness depends on src/wolfssl_user_settings.h - without it the
 *              build uses wolfSSL's size-optimized PQC paths and the comparison
 *              is meaningless.
 *
 *              RNG: wolfCrypt draws from its own Hash-DRBG (seeded from the
 *              STM32 TRNG), while pqm4 draws from Zephyr's CSPRNG. The RNG rows
 *              (src/rng_bench.c) measure both paths so the share of each
 *              keygen/encap/sign that is RNG can be reported.
 *
 *              wolfSSL identifiers (byte, word32, WC_RNG, wc_*) are an external
 *              API and keep their upstream spelling.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "wolf_bench.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <wolfssl/wolfcrypt/settings.h>
#include <wolfssl/version.h>
#include <wolfssl/wolfcrypt/random.h>
#include <wolfssl/wolfcrypt/sha256.h>
#include <wolfssl/wolfcrypt/wc_mlkem.h>
#include <wolfssl/wolfcrypt/wc_mldsa.h>

#include "bench.h"
#include "bench_message.h"
#include "pqc_registry.h" /* PQC_REG_MAX_* object sizes only */

/************************ Defines *********************************************/

#define WOLF_BENCH_PROVIDER_NAME "wolfcrypt"

#define WOLF_BENCH_OP_KEYGEN        "keygen"
#define WOLF_BENCH_OP_ENCAP         "encap"
#define WOLF_BENCH_OP_DECAP         "decap"
#define WOLF_BENCH_OP_DECAP_REJECT  "decap-reject"
#define WOLF_BENCH_OP_SIGN          "sign"
#define WOLF_BENCH_OP_VERIFY        "verify"
#define WOLF_BENCH_OP_VERIFY_REJECT "verify-reject"

/* FIPS 203 fixes the ML-KEM shared secret at 32 bytes for every parameter set,
 * so this is an exact length rather than an upper bound. */
#define WOLF_BENCH_SHARED_SECRET_LENGTH_BYTES 32U

/* wolfCrypt returns 1 from its verify functions to mean "signature valid"; the
 * function's own return code only says whether the check could be performed. */
#define WOLF_BENCH_VERIFY_RESULT_VALID 1

/* WolfBench_* internal failure codes, reported in the SELFTEST line and the CSV
 * rc column. Negative and far from wolfCrypt's own error range. */
#define WOLF_BENCH_ERROR_SECRET_MISMATCH     (-1001)
#define WOLF_BENCH_ERROR_SIGNATURE_REJECTED  (-1002)
#define WOLF_BENCH_ERROR_TAMPER_ACCEPTED     (-1003)
#define WOLF_BENCH_ERROR_BUFFER_TOO_SMALL    (-1004)
#define WOLF_BENCH_ERROR_REJECT_NOT_IMPLICIT (-1005)

#define WOLF_BENCH_TAMPER_MASK 0x01U

/************************ Types ***********************************************/

/* State one ML-KEM measurement needs, passed through the Bench context. */
typedef struct {
   MlKemKey *key;                  /* initialised wolfCrypt ML-KEM key */
   WC_RNG *rng;                    /* seeded RNG                       */
   word32 ciphertext_length_bytes; /* ciphertext size for this level   */
} WolfBench_KemContext_t;

/* State one ML-DSA measurement needs, passed through the Bench context. */
typedef struct {
   wc_MlDsaKey *key;              /* initialised wolfCrypt ML-DSA key */
   WC_RNG *rng;                   /* seeded RNG                       */
   word32 signature_length_bytes; /* length of the signature to verify */
} WolfBench_SignContext_t;

typedef struct {
   const char *scheme_name;
   int kem_type;
} WolfBench_KemScheme_t;

typedef struct {
   const char *scheme_name;
   byte security_level;
} WolfBench_SignScheme_t;

/************************ Private Variables ***********************************/

static const WolfBench_KemScheme_t wolf_bench_kem_schemes[] = {
      {"ml-kem-512", WC_ML_KEM_512},
      {"ml-kem-768", WC_ML_KEM_768},
      {"ml-kem-1024", WC_ML_KEM_1024},
};

static const WolfBench_SignScheme_t wolf_bench_sign_schemes[] = {
      {"ml-dsa-44", WC_ML_DSA_44},
      {"ml-dsa-65", WC_ML_DSA_65},
      {"ml-dsa-87", WC_ML_DSA_87},
};

static const char *const wolf_bench_kem_operations[] = {
      WOLF_BENCH_OP_KEYGEN,
      WOLF_BENCH_OP_ENCAP,
      WOLF_BENCH_OP_DECAP,
      WOLF_BENCH_OP_DECAP_REJECT,
};

static const char *const wolf_bench_sign_operations[] = {
      WOLF_BENCH_OP_KEYGEN,
      WOLF_BENCH_OP_SIGN,
      WOLF_BENCH_OP_VERIFY,
      WOLF_BENCH_OP_VERIFY_REJECT,
};

static WC_RNG wolf_bench_rng;
static bool wolf_bench_is_rng_ready;

static MlKemKey wolf_bench_kem_key;
static byte wolf_bench_ciphertext_buffer[PQC_REG_MAX_CT];
static byte wolf_bench_tampered_ciphertext_buffer[PQC_REG_MAX_CT];
static byte wolf_bench_shared_secret_buffer[WOLF_BENCH_SHARED_SECRET_LENGTH_BYTES];

static wc_MlDsaKey wolf_bench_dsa_key;
static byte wolf_bench_signature_buffer[PQC_REG_MAX_SIG];
static byte wolf_bench_tampered_signature_buffer[PQC_REG_MAX_SIG];

/************************ Private Function Declarations ***********************/

static int WolfBench_Run(const BenchProvider_Request_t *const request);
static void WolfBench_ListCells(BenchProvider_CellVisitor_t visitor, void *user_context);
static bool WolfBench_IsAnyOperationSelected(const char *const operation_filter, const char *const *const operations,
                                             size_t operation_count);
static int WolfBench_KemKeypairOperation(void *context);
static int WolfBench_KemEncapsulateOperation(void *context);
static int WolfBench_KemDecapsulateOperation(void *context);
static int WolfBench_KemDecapsulateRejectOperation(void *context);
static int WolfBench_SignKeypairOperation(void *context);
static int WolfBench_SignOperation(void *context);
static int WolfBench_VerifyOperation(void *context);
static int WolfBench_VerifyRejectOperation(void *context);
static int WolfBench_GateKem(WolfBench_KemContext_t *const kem_context);
static int WolfBench_GateSign(WolfBench_SignContext_t *const sign_context);
static int WolfBench_MeasureKem(const WolfBench_KemScheme_t *const scheme,
                                const BenchProvider_Request_t *const request);
static int WolfBench_MeasureSign(const WolfBench_SignScheme_t *const scheme,
                                 const BenchProvider_Request_t *const request);

/************************ Public Variables ************************************/

const BenchProvider_t WolfBench_Provider = {
      .name = WOLF_BENCH_PROVIDER_NAME,
      .run = WolfBench_Run,
      .list_cells = WolfBench_ListCells,
};

/************************ Public Functions ************************************/

int WolfBench_GetRng(WC_RNG **const rng)
{
   int rc;

   if (rng == NULL) {
      return -1;
   }
   if (!wolf_bench_is_rng_ready) {
      rc = wc_InitRng(&wolf_bench_rng);
      if (rc != 0) {
         return rc;
      }
      wolf_bench_is_rng_ready = true;
   }
   *rng = &wolf_bench_rng;
   return 0;
}

/************************ Private Functions ***********************************/

static int WolfBench_Run(const BenchProvider_Request_t *const request)
{
   WC_RNG *rng = NULL;
   int rows = 0;
   size_t index;
   int rc;

   Bench_SetProvider(WOLF_BENCH_PROVIDER_NAME);
   printk("# provider: wolfSSL %s (crypto-only)\n", LIBWOLFSSL_VERSION_STRING);
#if defined(WOLFSSL_MLKEM_SMALL) || defined(WOLFSSL_MLDSA_SMALL)
   printk("# WARNING: size-optimized PQC paths are active - these numbers "
          "are NOT comparable with pqm4's speed-optimized builds\n");
#else
   printk("# PQC configured for speed (see src/wolfssl_user_settings.h)\n");
#endif

   /* The RNG stays initialised across runs: re-seeding per command would
	 * add a TRNG-dependent delay to the first keygen of every RUN. */
   rc = WolfBench_GetRng(&rng);
   if (rc != 0) {
      printk("SELFTEST FAIL (wc_InitRng) rc=%d - no entropy, cannot "
             "benchmark\n",
             rc);
      return -1;
   }

   for (index = 0U; index < ARRAY_SIZE(wolf_bench_kem_schemes); index++) {
      if (Bench_IsAborted()) {
         break; /* a host asked for command mode */
      }

      if (Bench_MatchesFilter(request->scheme_filter, wolf_bench_kem_schemes[index].scheme_name) &&
          WolfBench_IsAnyOperationSelected(request->operation_filter, wolf_bench_kem_operations,
                                           ARRAY_SIZE(wolf_bench_kem_operations))) {
         rows += WolfBench_MeasureKem(&wolf_bench_kem_schemes[index], request);
      }
   }
   for (index = 0U; index < ARRAY_SIZE(wolf_bench_sign_schemes); index++) {
      if (Bench_IsAborted()) {
         break; /* a host asked for command mode */
      }

      if (Bench_MatchesFilter(request->scheme_filter, wolf_bench_sign_schemes[index].scheme_name) &&
          WolfBench_IsAnyOperationSelected(request->operation_filter, wolf_bench_sign_operations,
                                           ARRAY_SIZE(wolf_bench_sign_operations))) {
         rows += WolfBench_MeasureSign(&wolf_bench_sign_schemes[index], request);
      }
   }

   return rows;
}

static void WolfBench_ListCells(BenchProvider_CellVisitor_t visitor, void *user_context)
{
   size_t scheme_index;
   size_t operation_index;

   for (scheme_index = 0U; scheme_index < ARRAY_SIZE(wolf_bench_kem_schemes); scheme_index++) {
      for (operation_index = 0U; operation_index < ARRAY_SIZE(wolf_bench_kem_operations); operation_index++) {
         visitor(WOLF_BENCH_PROVIDER_NAME, wolf_bench_kem_schemes[scheme_index].scheme_name,
                 wolf_bench_kem_operations[operation_index], user_context);
      }
   }
   for (scheme_index = 0U; scheme_index < ARRAY_SIZE(wolf_bench_sign_schemes); scheme_index++) {
      for (operation_index = 0U; operation_index < ARRAY_SIZE(wolf_bench_sign_operations); operation_index++) {
         visitor(WOLF_BENCH_PROVIDER_NAME, wolf_bench_sign_schemes[scheme_index].scheme_name,
                 wolf_bench_sign_operations[operation_index], user_context);
      }
   }
}

static bool WolfBench_IsAnyOperationSelected(const char *const operation_filter, const char *const *const operations,
                                             size_t operation_count)
{
   size_t index;

   for (index = 0U; index < operation_count; index++) {
      if (Bench_MatchesFilter(operation_filter, operations[index])) {
         return true;
      }
   }
   return false;
}

/* The operation callbacks run inside the measured window and therefore contain
 * nothing but the call under test. Their context is validated by the caller
 * before Bench_RunOperation() is invoked. */

static int WolfBench_KemKeypairOperation(void *context)
{
   WolfBench_KemContext_t *const kem_context = (WolfBench_KemContext_t *)context;

   return wc_MlKemKey_MakeKey(kem_context->key, kem_context->rng);
}

static int WolfBench_KemEncapsulateOperation(void *context)
{
   WolfBench_KemContext_t *const kem_context = (WolfBench_KemContext_t *)context;

   return wc_MlKemKey_Encapsulate(kem_context->key, wolf_bench_ciphertext_buffer, wolf_bench_shared_secret_buffer,
                                  kem_context->rng);
}

static int WolfBench_KemDecapsulateOperation(void *context)
{
   WolfBench_KemContext_t *const kem_context = (WolfBench_KemContext_t *)context;

   return wc_MlKemKey_Decapsulate(kem_context->key, wolf_bench_shared_secret_buffer, wolf_bench_ciphertext_buffer,
                                  kem_context->ciphertext_length_bytes);
}

/* Implicit rejection path: returns 0 with a pseudo-random secret. The gate
 * already proved that secret differs from the valid one. */
static int WolfBench_KemDecapsulateRejectOperation(void *context)
{
   WolfBench_KemContext_t *const kem_context = (WolfBench_KemContext_t *)context;

   return wc_MlKemKey_Decapsulate(kem_context->key, wolf_bench_shared_secret_buffer,
                                  wolf_bench_tampered_ciphertext_buffer, kem_context->ciphertext_length_bytes);
}

static int WolfBench_SignKeypairOperation(void *context)
{
   WolfBench_SignContext_t *const sign_context = (WolfBench_SignContext_t *)context;

   return wc_MlDsaKey_MakeKey(sign_context->key, sign_context->rng);
}

static int WolfBench_SignOperation(void *context)
{
   WolfBench_SignContext_t *const sign_context = (WolfBench_SignContext_t *)context;
   word32 signature_length_bytes = sizeof(wolf_bench_signature_buffer);

   /* Empty context string = a plain FIPS 204 signature, matching what the
	 * pqm4 rows measure through crypto_sign_signature_ctx(..., NULL, 0). */
   return wc_MlDsaKey_SignCtx(sign_context->key, NULL, 0, wolf_bench_signature_buffer, &signature_length_bytes,
                              bench_message_buffer, sizeof(bench_message_buffer), sign_context->rng);
}

static int WolfBench_VerifyOperation(void *context)
{
   WolfBench_SignContext_t *const sign_context = (WolfBench_SignContext_t *)context;
   int verify_result = 0;
   int rc;

   rc = wc_MlDsaKey_VerifyCtx(sign_context->key, wolf_bench_signature_buffer, sign_context->signature_length_bytes,
                              NULL, 0, bench_message_buffer, sizeof(bench_message_buffer), &verify_result);
   if (rc != 0) {
      return rc;
   }
   if (verify_result != WOLF_BENCH_VERIFY_RESULT_VALID) {
      /* The call succeeded but the signature was rejected. Reported as a
		 * failure so a row of "fast verifies" cannot hide a scheme that
		 * never actually validates anything. */
      return WOLF_BENCH_ERROR_SIGNATURE_REJECTED;
   }

   return 0;
}

/* Returns 0 only when the tampered signature is correctly rejected - by a
 * nonzero status or by verify_result, either counts. */
static int WolfBench_VerifyRejectOperation(void *context)
{
   WolfBench_SignContext_t *const sign_context = (WolfBench_SignContext_t *)context;
   int verify_result = 0;

   (void)wc_MlDsaKey_VerifyCtx(sign_context->key, wolf_bench_tampered_signature_buffer,
                               sign_context->signature_length_bytes, NULL, 0, bench_message_buffer,
                               sizeof(bench_message_buffer), &verify_result);
   return (verify_result == WOLF_BENCH_VERIFY_RESULT_VALID) ? WOLF_BENCH_ERROR_TAMPER_ACCEPTED : 0;
}

/**
 * @brief Prove one ML-KEM level round-trips and implicitly rejects a tampered
 *        ciphertext before it is measured.
 *
 * @param[in,out] kem_context Context holding an initialised key and RNG;
 *                            ciphertext_length_bytes is filled in on success.
 *
 * @return 0 on pass, or the failing wolfCrypt status / WOLF_BENCH_ERROR_* code.
 */
static int WolfBench_GateKem(WolfBench_KemContext_t *const kem_context)
{
   byte decapsulated_secret_buffer[WOLF_BENCH_SHARED_SECRET_LENGTH_BYTES];
   byte rejected_secret_buffer[WOLF_BENCH_SHARED_SECRET_LENGTH_BYTES];
   int rc;

   rc = wc_MlKemKey_MakeKey(kem_context->key, kem_context->rng);
   if (rc == 0) {
      rc = wc_MlKemKey_CipherTextSize(kem_context->key, &kem_context->ciphertext_length_bytes);
   }
   if ((rc == 0) && (kem_context->ciphertext_length_bytes > (word32)sizeof(wolf_bench_ciphertext_buffer))) {
      rc = WOLF_BENCH_ERROR_BUFFER_TOO_SMALL;
   }
   if (rc == 0) {
      rc = wc_MlKemKey_Encapsulate(kem_context->key, wolf_bench_ciphertext_buffer, wolf_bench_shared_secret_buffer,
                                   kem_context->rng);
   }
   if (rc == 0) {
      rc = wc_MlKemKey_Decapsulate(kem_context->key, decapsulated_secret_buffer, wolf_bench_ciphertext_buffer,
                                   kem_context->ciphertext_length_bytes);
   }
   if ((rc == 0) &&
       (memcmp(wolf_bench_shared_secret_buffer, decapsulated_secret_buffer, sizeof(decapsulated_secret_buffer)) != 0)) {
      /* Plain memcmp: locally generated test data, no attacker. */
      rc = WOLF_BENCH_ERROR_SECRET_MISMATCH;
   }
   if (rc == 0) {
      (void)memcpy(wolf_bench_tampered_ciphertext_buffer, wolf_bench_ciphertext_buffer,
                   kem_context->ciphertext_length_bytes);
      wolf_bench_tampered_ciphertext_buffer[0] ^= WOLF_BENCH_TAMPER_MASK;
      rc = wc_MlKemKey_Decapsulate(kem_context->key, rejected_secret_buffer, wolf_bench_tampered_ciphertext_buffer,
                                   kem_context->ciphertext_length_bytes);
      if ((rc != 0) ||
          (memcmp(rejected_secret_buffer, decapsulated_secret_buffer, sizeof(rejected_secret_buffer)) == 0)) {
         rc = WOLF_BENCH_ERROR_REJECT_NOT_IMPLICIT;
      }
   }

   return rc;
}

/**
 * @brief Prove one ML-DSA level accepts a valid signature and rejects a
 *        tampered one before it is measured.
 *
 * @param[in,out] sign_context Context holding an initialised key and RNG;
 *                             signature_length_bytes is filled in on success.
 *
 * @return 0 on pass, or the failing wolfCrypt status / WOLF_BENCH_ERROR_* code.
 */
static int WolfBench_GateSign(WolfBench_SignContext_t *const sign_context)
{
   int verify_result = 0;
   int rc;

   sign_context->signature_length_bytes = sizeof(wolf_bench_signature_buffer);

   rc = wc_MlDsaKey_MakeKey(sign_context->key, sign_context->rng);
   if (rc == 0) {
      rc = wc_MlDsaKey_SignCtx(sign_context->key, NULL, 0, wolf_bench_signature_buffer,
                               &sign_context->signature_length_bytes, bench_message_buffer,
                               sizeof(bench_message_buffer), sign_context->rng);
   }
   if (rc == 0) {
      rc = wc_MlDsaKey_VerifyCtx(sign_context->key, wolf_bench_signature_buffer, sign_context->signature_length_bytes,
                                 NULL, 0, bench_message_buffer, sizeof(bench_message_buffer), &verify_result);
      if ((rc == 0) && (verify_result != WOLF_BENCH_VERIFY_RESULT_VALID)) {
         rc = WOLF_BENCH_ERROR_SIGNATURE_REJECTED;
      }
   }
   if (rc == 0) {
      /* Flipping one bit must make verification fail. Without this a
		 * stubbed verify would pass the gate and then be reported as an
		 * implausibly fast "verify". */
      wolf_bench_signature_buffer[0] ^= WOLF_BENCH_TAMPER_MASK;
      verify_result = 0;
      (void)wc_MlDsaKey_VerifyCtx(sign_context->key, wolf_bench_signature_buffer, sign_context->signature_length_bytes,
                                  NULL, 0, bench_message_buffer, sizeof(bench_message_buffer), &verify_result);
      if (verify_result == WOLF_BENCH_VERIFY_RESULT_VALID) {
         rc = WOLF_BENCH_ERROR_TAMPER_ACCEPTED;
      }
      wolf_bench_signature_buffer[0] ^= WOLF_BENCH_TAMPER_MASK; /* restore */
   }

   return rc;
}

/**
 * @brief Gate and measure one ML-KEM level.
 *
 * @return Number of rows printed.
 */
static int WolfBench_MeasureKem(const WolfBench_KemScheme_t *const scheme, const BenchProvider_Request_t *const request)
{
   const uint32_t iterations = BenchProvider_ResolveIterations(request, Bench_GetDefaultIterationCount());
   WolfBench_KemContext_t kem_context = {
         .key = &wolf_bench_kem_key, .rng = &wolf_bench_rng, .ciphertext_length_bytes = 0U};
   Bench_Stats_t stats;
   int rows = 0;
   int rc;

   rc = wc_MlKemKey_Init(&wolf_bench_kem_key, scheme->kem_type, NULL, INVALID_DEVID);
   if (rc != 0) {
      printk("SELFTEST FAIL (%s init) rc=%d\n", scheme->scheme_name, rc);
      return 0;
   }

   rc = WolfBench_GateKem(&kem_context);
   printk("SELFTEST %s (%s) rc=%d\n", (rc == 0) ? "PASS" : "FAIL", scheme->scheme_name, rc);
   if (rc != 0) {
      wc_MlKemKey_Free(&wolf_bench_kem_key);
      return 0;
   }

   if (Bench_MatchesFilter(request->operation_filter, WOLF_BENCH_OP_KEYGEN)) {
      (void)Bench_RunOperation(scheme->scheme_name, WOLF_BENCH_OP_KEYGEN, WolfBench_KemKeypairOperation, &kem_context,
                               iterations, &stats);
      rows++;
   }

   /* The keygen loop left its own last key in place; re-establish a key, a
	 * matching ciphertext and its tampered copy so encap, decap and
	 * decap-reject measure valid inputs. */
   rc = wc_MlKemKey_MakeKey(&wolf_bench_kem_key, &wolf_bench_rng);
   if (rc == 0) {
      rc = wc_MlKemKey_Encapsulate(&wolf_bench_kem_key, wolf_bench_ciphertext_buffer, wolf_bench_shared_secret_buffer,
                                   &wolf_bench_rng);
   }
   if (rc != 0) {
      printk("SETUP FAIL (%s re-key) rc=%d\n", scheme->scheme_name, rc);
      wc_MlKemKey_Free(&wolf_bench_kem_key);
      return rows;
   }
   (void)memcpy(wolf_bench_tampered_ciphertext_buffer, wolf_bench_ciphertext_buffer,
                kem_context.ciphertext_length_bytes);
   wolf_bench_tampered_ciphertext_buffer[0] ^= WOLF_BENCH_TAMPER_MASK;

   if (Bench_MatchesFilter(request->operation_filter, WOLF_BENCH_OP_ENCAP)) {
      (void)Bench_RunOperation(scheme->scheme_name, WOLF_BENCH_OP_ENCAP, WolfBench_KemEncapsulateOperation,
                               &kem_context, iterations, &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, WOLF_BENCH_OP_DECAP)) {
      (void)Bench_RunOperation(scheme->scheme_name, WOLF_BENCH_OP_DECAP, WolfBench_KemDecapsulateOperation,
                               &kem_context, iterations, &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, WOLF_BENCH_OP_DECAP_REJECT)) {
      (void)Bench_RunOperation(scheme->scheme_name, WOLF_BENCH_OP_DECAP_REJECT, WolfBench_KemDecapsulateRejectOperation,
                               &kem_context, iterations, &stats);
      rows++;
   }

   wc_MlKemKey_Free(&wolf_bench_kem_key);
   return rows;
}

/**
 * @brief Gate and measure one ML-DSA level.
 *
 * @return Number of rows printed.
 */
static int WolfBench_MeasureSign(const WolfBench_SignScheme_t *const scheme,
                                 const BenchProvider_Request_t *const request)
{
   const uint32_t iterations = BenchProvider_ResolveIterations(request, Bench_GetDefaultIterationCount());
   WolfBench_SignContext_t sign_context = {
         .key = &wolf_bench_dsa_key, .rng = &wolf_bench_rng, .signature_length_bytes = 0U};
   Bench_Stats_t stats;
   int rows = 0;
   int rc;

   rc = wc_MlDsaKey_Init(&wolf_bench_dsa_key, NULL, INVALID_DEVID);
   if (rc == 0) {
      rc = wc_MlDsaKey_SetParams(&wolf_bench_dsa_key, scheme->security_level);
   }
   if (rc != 0) {
      printk("SELFTEST FAIL (%s init) rc=%d\n", scheme->scheme_name, rc);
      return 0;
   }

   rc = WolfBench_GateSign(&sign_context);
   printk("SELFTEST %s (%s) rc=%d\n", (rc == 0) ? "PASS" : "FAIL", scheme->scheme_name, rc);
   if (rc != 0) {
      wc_MlDsaKey_Free(&wolf_bench_dsa_key);
      return 0;
   }

   if (Bench_MatchesFilter(request->operation_filter, WOLF_BENCH_OP_KEYGEN)) {
      (void)Bench_RunOperation(scheme->scheme_name, WOLF_BENCH_OP_KEYGEN, WolfBench_SignKeypairOperation, &sign_context,
                               iterations, &stats);
      rows++;
   }

   /* Fresh key plus a signature made under it, and a tampered copy, so the
	 * sign loop, verify and verify-reject all run against the same key. */
   sign_context.signature_length_bytes = sizeof(wolf_bench_signature_buffer);
   rc = wc_MlDsaKey_MakeKey(&wolf_bench_dsa_key, &wolf_bench_rng);
   if (rc == 0) {
      rc = wc_MlDsaKey_SignCtx(&wolf_bench_dsa_key, NULL, 0, wolf_bench_signature_buffer,
                               &sign_context.signature_length_bytes, bench_message_buffer, sizeof(bench_message_buffer),
                               &wolf_bench_rng);
   }
   if (rc != 0) {
      printk("SETUP FAIL (%s re-sign) rc=%d\n", scheme->scheme_name, rc);
      wc_MlDsaKey_Free(&wolf_bench_dsa_key);
      return rows;
   }
   (void)memcpy(wolf_bench_tampered_signature_buffer, wolf_bench_signature_buffer, sign_context.signature_length_bytes);
   wolf_bench_tampered_signature_buffer[0] ^= WOLF_BENCH_TAMPER_MASK;

   if (Bench_MatchesFilter(request->operation_filter, WOLF_BENCH_OP_SIGN)) {
      (void)Bench_RunOperation(scheme->scheme_name, WOLF_BENCH_OP_SIGN, WolfBench_SignOperation, &sign_context,
                               iterations, &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, WOLF_BENCH_OP_VERIFY)) {
      (void)Bench_RunOperation(scheme->scheme_name, WOLF_BENCH_OP_VERIFY, WolfBench_VerifyOperation, &sign_context,
                               iterations, &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, WOLF_BENCH_OP_VERIFY_REJECT)) {
      (void)Bench_RunOperation(scheme->scheme_name, WOLF_BENCH_OP_VERIFY_REJECT, WolfBench_VerifyRejectOperation,
                               &sign_context, iterations, &stats);
      rows++;
   }

   wc_MlDsaKey_Free(&wolf_bench_dsa_key);
   return rows;
}
