/*******************************************************************************
 * File name:   baseline_classic.c
 *
 * Description: BaselineClassic - RSA-2048 and ECDSA P-256 (thesis objective
 *              O3), measured through the SAME Bench harness as the PQC schemes
 *              so the "cost of transition" comparison is apples-to-apples.
 *
 *              Zephyr 4.4's TF-PSA-Crypto split makes the legacy mbedtls_rsa_*
 *              headers private, so this targets the PSA Crypto API. Primitives
 *              are enabled by conf/mbedtls.conf.
 *
 *              Two signing interfaces are measured, because they bill
 *              different work:
 *                sign / verify          psa_sign_hash: the SHA-256 digest is
 *                                       computed once, outside the window -
 *                                       the bare signature primitive.
 *                sign-msg / verify-msg  psa_sign_message: hashing inside the
 *                                       window, which is what ML-DSA's sign
 *                                       row always includes (it hashes the
 *                                       message internally).
 *              Compare ML-DSA against the -msg rows for like-for-like work.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/*********************** Includes **********************************************/

#include "baseline_classic.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <psa/crypto.h>
#if defined(CONFIG_MBEDTLS_MEMORY_DEBUG)
#include <mbedtls/memory_buffer_alloc.h>
#endif

#include "bench.h"
#include "bench_message.h"

/*********************** Defines ***********************************************/

#define BASELINE_PROVIDER_NAME "mbedtls"

#define BASELINE_OP_KEYGEN         "keygen"
#define BASELINE_OP_SIGN           "sign"
#define BASELINE_OP_VERIFY         "verify"
#define BASELINE_OP_VERIFY_REJECT  "verify-reject"
#define BASELINE_OP_SIGN_MESSAGE   "sign-msg"
#define BASELINE_OP_VERIFY_MESSAGE "verify-msg"

#define BASELINE_DIGEST_LENGTH_BYTES PSA_HASH_LENGTH(PSA_ALG_SHA_256)

#define BASELINE_RSA_KEY_LENGTH_BITS   2048U
#define BASELINE_ECDSA_KEY_LENGTH_BITS 256U

/* RSA key generation is a rejection-sampling search for primes: one run can
 * take seconds and the spread between runs is enormous. By default one sample
 * is taken and reported as such (percentiles blank); an explicit RUN iteration
 * count overrides it. */
#define BASELINE_RSA_KEYGEN_DEFAULT_ITERATIONS 1U

/* Signature sizes, derived from the key size so changing a key size cannot leave
 * a stale buffer bound behind. PKCS#1 v1.5 is one modulus wide; ECDSA is (r, s).
 *
 * PSA_SIGN_OUTPUT_SIZE() is deliberately not used: for the ECC branch it does
 * not reduce to an integer constant expression, so a file-scope buffer would
 * become a variably modified type - which GCC warns about and MISRA forbids. */
#define BASELINE_RSA_SIGNATURE_LENGTH_BYTES   (BASELINE_RSA_KEY_LENGTH_BITS / 8U)
#define BASELINE_ECDSA_SIGNATURE_LENGTH_BYTES (2U * (BASELINE_ECDSA_KEY_LENGTH_BITS / 8U))
#define BASELINE_SIGNATURE_MAX_LENGTH_BYTES   BASELINE_RSA_SIGNATURE_LENGTH_BYTES

/* PSA reserves 0 (PSA_KEY_ID_NULL) to mean "no key". */
#define BASELINE_NO_KEY ((psa_key_id_t)0)

/* rc of verify-reject when a tampered signature was ACCEPTED. Positive and far
 * from PSA's negative error range. */
#define BASELINE_ERROR_TAMPER_ACCEPTED 1001

#define BASELINE_TAMPER_MASK 0x01U

/*********************** Types *************************************************/

/* One classical baseline algorithm, as measured. */
typedef struct {
   const char *scheme_name;             /* CSV label, e.g. "rsa-2048"   */
   psa_algorithm_t signature_algorithm; /* PSA signature algorithm id   */
   psa_key_type_t key_type;             /* PSA key type to generate     */
   size_t key_length_bits;
   size_t signature_length_bytes;      /* expected signature size      */
   uint32_t keygen_default_iterations; /* see RSA note above           */
} BaselineClassic_Algorithm_t;

/* Mutable state for the algorithm under measurement, passed as the Bench
 * context so it is visible at the call site rather than hidden in a global. */
typedef struct {
   const BaselineClassic_Algorithm_t *algorithm;
   psa_key_id_t key_id;
   size_t signature_length_bytes;
   size_t message_signature_length_bytes;
} BaselineClassic_Context_t;

/*********************** Private Variables *************************************/

static const BaselineClassic_Algorithm_t baseline_algorithms[] = {
      {
            .scheme_name = "rsa-2048",
            .signature_algorithm = PSA_ALG_RSA_PKCS1V15_SIGN(PSA_ALG_SHA_256),
            .key_type = PSA_KEY_TYPE_RSA_KEY_PAIR,
            .key_length_bits = BASELINE_RSA_KEY_LENGTH_BITS,
            .signature_length_bytes = BASELINE_RSA_SIGNATURE_LENGTH_BYTES,
            .keygen_default_iterations = BASELINE_RSA_KEYGEN_DEFAULT_ITERATIONS,
      },
      {
            .scheme_name = "ecdsa-p256",
            .signature_algorithm = PSA_ALG_ECDSA(PSA_ALG_SHA_256),
            .key_type = PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1),
            .key_length_bits = BASELINE_ECDSA_KEY_LENGTH_BITS,
            .signature_length_bytes = BASELINE_ECDSA_SIGNATURE_LENGTH_BYTES,
            .keygen_default_iterations = 0U, /* 0 = the harness default */
      },
};

static const char *const baseline_operations[] = {
      BASELINE_OP_KEYGEN,        BASELINE_OP_SIGN,         BASELINE_OP_VERIFY,
      BASELINE_OP_VERIFY_REJECT, BASELINE_OP_SIGN_MESSAGE, BASELINE_OP_VERIFY_MESSAGE,
};

/* SHA-256 of bench_message_buffer, computed once: the hash-interface rows sign
 * a digest, so hashing inside their window would bill a cost that is not part
 * of the signature primitive. */
static uint8_t baseline_digest_buffer[BASELINE_DIGEST_LENGTH_BYTES];
static size_t baseline_digest_length_bytes;

static uint8_t baseline_signature_buffer[BASELINE_SIGNATURE_MAX_LENGTH_BYTES];
static uint8_t baseline_tampered_signature_buffer[BASELINE_SIGNATURE_MAX_LENGTH_BYTES];
static uint8_t baseline_message_signature_buffer[BASELINE_SIGNATURE_MAX_LENGTH_BYTES];

#if defined(CONFIG_MBEDTLS_MEMORY_DEBUG)
static size_t baseline_mbedtls_used_at_begin;
static bool baseline_is_heap_probe_registered;
#endif

/*********************** Private Function Declarations *************************/

static int BaselineClassic_Run(const BenchProvider_Request_t *const request);
static void BaselineClassic_ListCells(BenchProvider_CellVisitor_t visitor, void *user_context);
static int BaselineClassic_GenerateKeyOperation(void *context);
static int BaselineClassic_DestroyKeyCleanup(void *context);
static int BaselineClassic_SignOperation(void *context);
static int BaselineClassic_VerifyOperation(void *context);
static int BaselineClassic_VerifyRejectOperation(void *context);
static int BaselineClassic_SignMessageOperation(void *context);
static int BaselineClassic_VerifyMessageOperation(void *context);
static void BaselineClassic_DestroyKey(BaselineClassic_Context_t *const state);
static int BaselineClassic_PrepareDigest(void);
static int BaselineClassic_MeasureAlgorithm(const BaselineClassic_Algorithm_t *const algorithm,
                                            const BenchProvider_Request_t *const request);
#if defined(CONFIG_MBEDTLS_MEMORY_DEBUG)
static void BaselineClassic_HeapBegin(void);
static bool BaselineClassic_HeapEnd(size_t *const peak_bytes);

static const Bench_HeapProbe_t baseline_mbedtls_heap_probe = {
      .name = "mbedtls",
      .begin = BaselineClassic_HeapBegin,
      .end = BaselineClassic_HeapEnd,
};
#endif

/*********************** Public Variables **************************************/

const BenchProvider_t BaselineClassic_Provider = {
      .name = BASELINE_PROVIDER_NAME,
      .run = BaselineClassic_Run,
      .list_cells = BaselineClassic_ListCells,
};

/*********************** Private Functions *************************************/

static int BaselineClassic_Run(const BenchProvider_Request_t *const request)
{
   int rows = 0;
   size_t index;

   Bench_SetProvider(BASELINE_PROVIDER_NAME);
   if (BaselineClassic_PrepareDigest() != 0) {
      return -1;
   }

#if defined(CONFIG_MBEDTLS_MEMORY_DEBUG)
   if (!baseline_is_heap_probe_registered) {
      baseline_is_heap_probe_registered = (Bench_RegisterHeapProbe(&baseline_mbedtls_heap_probe) == BENCH_STATUS_OK);
      printk("# note: Mbed TLS memory debug is ON (mem-profile build) - "
             "heap column valid, classical cycle counts NOT comparable\n");
   }
#endif

   for (index = 0U; index < ARRAY_SIZE(baseline_algorithms); index++) {
      if (Bench_IsAborted()) {
         break; /* a host asked for command mode */
      }

      if (Bench_MatchesFilter(request->scheme_filter, baseline_algorithms[index].scheme_name)) {
         rows += BaselineClassic_MeasureAlgorithm(&baseline_algorithms[index], request);
      }
   }
   return rows;
}

static void BaselineClassic_ListCells(BenchProvider_CellVisitor_t visitor, void *user_context)
{
   size_t scheme_index;
   size_t operation_index;

   for (scheme_index = 0U; scheme_index < ARRAY_SIZE(baseline_algorithms); scheme_index++) {
      for (operation_index = 0U; operation_index < ARRAY_SIZE(baseline_operations); operation_index++) {
         visitor(BASELINE_PROVIDER_NAME, baseline_algorithms[scheme_index].scheme_name,
                 baseline_operations[operation_index], user_context);
      }
   }
}

/* Hash the fixed message once. Idempotent: a command loop can reach this many
 * times in one boot, and rehashing identical input would only burn cycles. */
static int BaselineClassic_PrepareDigest(void)
{
   psa_status_t psa_status;

   if (baseline_digest_length_bytes != 0U) {
      return 0;
   }

   /* Idempotent: Zephyr's zephyr_init.c already initialises PSA at boot, but
	 * calling it here keeps this module usable on its own. */
   psa_status = psa_crypto_init();
   if (psa_status != PSA_SUCCESS) {
      printk("SELFTEST FAIL (psa_crypto_init) rc=%d\n", (int)psa_status);
      return -1;
   }

   psa_status = psa_hash_compute(PSA_ALG_SHA_256, bench_message_buffer, sizeof(bench_message_buffer),
                                 baseline_digest_buffer, sizeof(baseline_digest_buffer), &baseline_digest_length_bytes);
   if (psa_status != PSA_SUCCESS) {
      printk("SELFTEST FAIL (psa_hash_compute) rc=%d\n", (int)psa_status);
      baseline_digest_length_bytes = 0U;
      return -2;
   }

   return 0;
}

/**
 * @brief Establish a key and signatures, then measure the selected operations.
 *
 * @return Number of rows printed.
 *
 * @post No PSA key slot is left occupied, whether or not the run succeeded.
 */
static int BaselineClassic_MeasureAlgorithm(const BaselineClassic_Algorithm_t *const algorithm,
                                            const BenchProvider_Request_t *const request)
{
   const uint32_t default_iterations = Bench_GetDefaultIterationCount();
   const uint32_t keygen_iterations = BenchProvider_ResolveIterations(
         request,
         (algorithm->keygen_default_iterations != 0U) ? algorithm->keygen_default_iterations : default_iterations);
   const uint32_t iterations = BenchProvider_ResolveIterations(request, default_iterations);
   BaselineClassic_Context_t state = {
         .algorithm = algorithm,
         .key_id = BASELINE_NO_KEY,
         .signature_length_bytes = 0U,
         .message_signature_length_bytes = 0U,
   };
   const Bench_Operation_t keygen_operation = {
         .scheme_name = algorithm->scheme_name,
         .operation_name = BASELINE_OP_KEYGEN,
         .operation_function = BaselineClassic_GenerateKeyOperation,
         .cleanup_function = BaselineClassic_DestroyKeyCleanup,
         .context = &state,
   };
   Bench_Stats_t stats;
   int rows = 0;
   int rc;

   /* Refuse rather than overflow. */
   if (algorithm->signature_length_bytes > sizeof(baseline_signature_buffer)) {
      printk("SELFTEST FAIL (%s) rc=-1 - signature buffer too small\n", algorithm->scheme_name);
      return 0;
   }

   /* Gate: a key, a valid signature that verifies, and a tampered one that
	 * does not - so every measured row runs the path it claims to. */
   rc = BaselineClassic_GenerateKeyOperation(&state);
   if (rc == 0) {
      rc = BaselineClassic_SignOperation(&state);
   }
   if (rc == 0) {
      rc = BaselineClassic_VerifyOperation(&state);
   }
   if (rc == 0) {
      (void)memcpy(baseline_tampered_signature_buffer, baseline_signature_buffer, state.signature_length_bytes);
      baseline_tampered_signature_buffer[0] ^= BASELINE_TAMPER_MASK;
      rc = BaselineClassic_VerifyRejectOperation(&state);
   }
   if (rc == 0) {
      rc = BaselineClassic_SignMessageOperation(&state);
   }
   if (rc == 0) {
      rc = BaselineClassic_VerifyMessageOperation(&state);
   }
   printk("SELFTEST %s (%s) rc=%d\n", (rc == 0) ? "PASS" : "FAIL", algorithm->scheme_name, rc);
   BaselineClassic_DestroyKey(&state);
   if (rc != 0) {
      return 0;
   }

   /* Bench_Run...() prints the row, so its status is explicitly discarded.
	 * Keygen destroys each new key in the cleanup hook, OUTSIDE the window:
	 * key-slot bookkeeping is not part of key generation. */
   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_KEYGEN)) {
      (void)Bench_RunOperationEx(&keygen_operation, keygen_iterations, &stats);
      rows++;
   }

   /* Re-establish one key and both signatures for the remaining rows; the
	 * sign loops re-sign under this same key, so their output stays valid. */
   rc = BaselineClassic_GenerateKeyOperation(&state);
   if (rc == 0) {
      rc = BaselineClassic_SignOperation(&state);
   }
   if (rc == 0) {
      rc = BaselineClassic_SignMessageOperation(&state);
   }
   if (rc != 0) {
      printk("SETUP FAIL (%s re-key) rc=%d\n", algorithm->scheme_name, rc);
      BaselineClassic_DestroyKey(&state);
      return rows;
   }
   (void)memcpy(baseline_tampered_signature_buffer, baseline_signature_buffer, state.signature_length_bytes);
   baseline_tampered_signature_buffer[0] ^= BASELINE_TAMPER_MASK;

   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_SIGN)) {
      (void)Bench_RunOperation(algorithm->scheme_name, BASELINE_OP_SIGN, BaselineClassic_SignOperation, &state,
                               iterations, &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_VERIFY)) {
      (void)Bench_RunOperation(algorithm->scheme_name, BASELINE_OP_VERIFY, BaselineClassic_VerifyOperation, &state,
                               iterations, &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_VERIFY_REJECT)) {
      (void)Bench_RunOperation(algorithm->scheme_name, BASELINE_OP_VERIFY_REJECT, BaselineClassic_VerifyRejectOperation,
                               &state, iterations, &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_SIGN_MESSAGE)) {
      (void)Bench_RunOperation(algorithm->scheme_name, BASELINE_OP_SIGN_MESSAGE, BaselineClassic_SignMessageOperation,
                               &state, iterations, &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_VERIFY_MESSAGE)) {
      (void)Bench_RunOperation(algorithm->scheme_name, BASELINE_OP_VERIFY_MESSAGE,
                               BaselineClassic_VerifyMessageOperation, &state, iterations, &stats);
      rows++;
   }

   /* PSA key slots are finite; the next command must not fail for a reason
	 * unrelated to what it measures. */
   BaselineClassic_DestroyKey(&state);
   return rows;
}

/**
 * @brief Generate a fresh key pair into the context.
 *
 * @pre The context holds no key (the cleanup hook or DestroyKey released it).
 *
 * @return 0 on success, or the psa_status_t value on failure.
 */
static int BaselineClassic_GenerateKeyOperation(void *context)
{
   BaselineClassic_Context_t *const state = (BaselineClassic_Context_t *)context;
   psa_key_attributes_t key_attributes = PSA_KEY_ATTRIBUTES_INIT;

   psa_set_key_usage_flags(&key_attributes, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_VERIFY_HASH |
                                                  PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_VERIFY_MESSAGE);
   psa_set_key_algorithm(&key_attributes, state->algorithm->signature_algorithm);
   psa_set_key_type(&key_attributes, state->algorithm->key_type);
   psa_set_key_bits(&key_attributes, state->algorithm->key_length_bits);

   return (int)psa_generate_key(&key_attributes, &state->key_id);
}

/* Bench cleanup hook: release the key the keygen call just created, between
 * iterations and outside the measured window. */
static int BaselineClassic_DestroyKeyCleanup(void *context)
{
   BaselineClassic_DestroyKey((BaselineClassic_Context_t *)context);
   return 0;
}

static int BaselineClassic_SignOperation(void *context)
{
   BaselineClassic_Context_t *const state = (BaselineClassic_Context_t *)context;

   return (int)psa_sign_hash(state->key_id, state->algorithm->signature_algorithm, baseline_digest_buffer,
                             baseline_digest_length_bytes, baseline_signature_buffer, sizeof(baseline_signature_buffer),
                             &state->signature_length_bytes);
}

static int BaselineClassic_VerifyOperation(void *context)
{
   BaselineClassic_Context_t *const state = (BaselineClassic_Context_t *)context;

   return (int)psa_verify_hash(state->key_id, state->algorithm->signature_algorithm, baseline_digest_buffer,
                               baseline_digest_length_bytes, baseline_signature_buffer, state->signature_length_bytes);
}

/* Returns 0 only when the tampered signature is rejected as INVALID_SIGNATURE;
 * any other failure is reported verbatim, acceptance as TAMPER_ACCEPTED. */
static int BaselineClassic_VerifyRejectOperation(void *context)
{
   BaselineClassic_Context_t *const state = (BaselineClassic_Context_t *)context;
   psa_status_t psa_status;

   psa_status = psa_verify_hash(state->key_id, state->algorithm->signature_algorithm, baseline_digest_buffer,
                                baseline_digest_length_bytes, baseline_tampered_signature_buffer,
                                state->signature_length_bytes);
   if (psa_status == PSA_ERROR_INVALID_SIGNATURE) {
      return 0;
   }
   return (psa_status == PSA_SUCCESS) ? BASELINE_ERROR_TAMPER_ACCEPTED : (int)psa_status;
}

static int BaselineClassic_SignMessageOperation(void *context)
{
   BaselineClassic_Context_t *const state = (BaselineClassic_Context_t *)context;

   return (int)psa_sign_message(state->key_id, state->algorithm->signature_algorithm, bench_message_buffer,
                                sizeof(bench_message_buffer), baseline_message_signature_buffer,
                                sizeof(baseline_message_signature_buffer), &state->message_signature_length_bytes);
}

static int BaselineClassic_VerifyMessageOperation(void *context)
{
   BaselineClassic_Context_t *const state = (BaselineClassic_Context_t *)context;

   return (int)psa_verify_message(state->key_id, state->algorithm->signature_algorithm, bench_message_buffer,
                                  sizeof(bench_message_buffer), baseline_message_signature_buffer,
                                  state->message_signature_length_bytes);
}

/* Destroying a never-created key is a caller error in PSA, so the sentinel is
 * checked first and reset afterwards. */
static void BaselineClassic_DestroyKey(BaselineClassic_Context_t *const state)
{
   psa_status_t psa_status;

   if (state->key_id == BASELINE_NO_KEY) {
      return;
   }

   psa_status = psa_destroy_key(state->key_id);
   state->key_id = BASELINE_NO_KEY;

   if (psa_status != PSA_SUCCESS) {
      /* A leaked slot eventually turns into a keygen failure carrying a
		 * misleading status, so surface it where it actually happens. */
      printk("# WARNING: %s: psa_destroy_key failed: %d\n", state->algorithm->scheme_name, (int)psa_status);
   }
}

#if defined(CONFIG_MBEDTLS_MEMORY_DEBUG)
/* Mbed TLS's own allocator (CONFIG_MBEDTLS_ENABLE_HEAP) is invisible to the
 * kernel heap statistics. Its peak counter only exists with memory debug on,
 * which also slows every allocation - hence a separate mem-profile build. */
static void BaselineClassic_HeapBegin(void)
{
   size_t used_bytes = 0U;
   size_t used_blocks = 0U;

   mbedtls_memory_buffer_alloc_cur_get(&used_bytes, &used_blocks);
   baseline_mbedtls_used_at_begin = used_bytes;
   mbedtls_memory_buffer_alloc_max_reset();
}

static bool BaselineClassic_HeapEnd(size_t *const peak_bytes)
{
   size_t maximum_used_bytes = 0U;
   size_t maximum_used_blocks = 0U;

   mbedtls_memory_buffer_alloc_max_get(&maximum_used_bytes, &maximum_used_blocks);
   *peak_bytes = (maximum_used_bytes > baseline_mbedtls_used_at_begin)
                       ? (maximum_used_bytes - baseline_mbedtls_used_at_begin)
                       : 0U;
   return true;
}
#endif /* CONFIG_MBEDTLS_MEMORY_DEBUG */
