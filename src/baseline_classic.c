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
#define BASELINE_OP_DERIVE         "derive"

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

/* --- ECDHE P-256 key agreement (thesis objective O3/O4) ---
 *
 * ML-KEM's counterpart in a handshake is ECDH, not ECDSA: one establishes a
 * shared secret, the other authenticates. Without this row the classical side
 * of a handshake comparison has no key-establishment cost at all, and summing
 * ECDSA against ML-KEM would silently compare two different jobs.
 *
 * Sizes are written out rather than taken from PSA_RAW_KEY_AGREEMENT_OUTPUT_SIZE
 * / PSA_EXPORT_PUBLIC_KEY_OUTPUT_SIZE for the reason given above the signature
 * bounds: the ECC branch of those macros is not an integer constant expression,
 * so a file-scope buffer built from one becomes a variably modified type.
 */
#define BASELINE_ECDH_SCHEME_NAME     "ecdh-p256"
#define BASELINE_ECDH_KEY_LENGTH_BITS 256U

/* Uncompressed SEC1 point, which is the format psa_export_public_key() emits
 * and psa_raw_key_agreement() expects for a peer key: 0x04 || X || Y. */
#define BASELINE_ECDH_PUBLIC_KEY_LENGTH_BYTES (1U + (2U * (BASELINE_ECDH_KEY_LENGTH_BITS / 8U)))

/* ECDH on P-256 yields the x-coordinate of the shared point, one field wide. */
#define BASELINE_ECDH_SHARED_SECRET_LENGTH_BYTES (BASELINE_ECDH_KEY_LENGTH_BITS / 8U)

/* Public-key export buffer, sized for the largest scheme here: an RSA-2048
 * RSAPublicKey DER is about 270 B, a P-256 uncompressed point is 65 B.
 *
 * Every keygen row exports the public key INSIDE the measured window. That is
 * not padding - PSA's ECC key generation produces only the private scalar and
 * defers the base-point multiplication to the first export, so a keygen row
 * that skips the export measures a random draw and a modular reduction rather
 * than a key generation. Measured: ~8.5 k cycles without the export against
 * tens of millions with it. A key pair whose public half does not exist cannot
 * be sent in a handshake, so the export is part of the operation being
 * compared against ML-KEM keygen. For RSA the export is negligible next to the
 * prime search, so the same rule costs that row nothing.
 */
#define BASELINE_PUBLIC_KEY_MAX_LENGTH_BYTES 400U

/* PSA reserves 0 (PSA_KEY_ID_NULL) to mean "no key". */
#define BASELINE_NO_KEY ((psa_key_id_t)0)

/* rc of verify-reject when a tampered signature was ACCEPTED. Positive and far
 * from PSA's negative error range. */
#define BASELINE_ERROR_TAMPER_ACCEPTED 1001

/* rc when the two ends of the agreement derived different shared secrets, or
 * one of unexpected length. Same range as above, distinct value. */
#define BASELINE_ERROR_SECRET_MISMATCH 1002
#define BASELINE_ERROR_SECRET_LENGTH   1003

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

/* Mutable state for the key-agreement rows. Two independent key pairs stand in
 * for the two ends of a handshake; the measured `derive` is one side of it.
 * Both public keys are exported once, outside every measured window - on the
 * wire they would arrive in a flight, which is transport cost, not ECDH cost. */
typedef struct {
   psa_key_id_t local_key_id;
   psa_key_id_t peer_key_id;
   uint8_t local_public_key[BASELINE_ECDH_PUBLIC_KEY_LENGTH_BYTES];
   uint8_t peer_public_key[BASELINE_ECDH_PUBLIC_KEY_LENGTH_BYTES];
   size_t local_public_key_length_bytes;
   size_t peer_public_key_length_bytes;
   size_t shared_secret_length_bytes;
} BaselineClassic_AgreementContext_t;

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

/* ECDH has no signing interface, so it carries its own (shorter) operation
 * list rather than a filtered copy of the signature one. */
static const char *const baseline_agreement_operations[] = {
      BASELINE_OP_KEYGEN,
      BASELINE_OP_DERIVE,
};

/* SHA-256 of bench_message_buffer, computed once: the hash-interface rows sign
 * a digest, so hashing inside their window would bill a cost that is not part
 * of the signature primitive. */
static uint8_t baseline_digest_buffer[BASELINE_DIGEST_LENGTH_BYTES];
static size_t baseline_digest_length_bytes;

static uint8_t baseline_signature_buffer[BASELINE_SIGNATURE_MAX_LENGTH_BYTES];
static uint8_t baseline_tampered_signature_buffer[BASELINE_SIGNATURE_MAX_LENGTH_BYTES];
static uint8_t baseline_message_signature_buffer[BASELINE_SIGNATURE_MAX_LENGTH_BYTES];

/* The measured side's output, and the opposite side's, kept apart so the gate
 * can compare them. Only the first is written inside a measured window. */
static uint8_t baseline_shared_secret_buffer[BASELINE_ECDH_SHARED_SECRET_LENGTH_BYTES];
static uint8_t baseline_peer_shared_secret_buffer[BASELINE_ECDH_SHARED_SECRET_LENGTH_BYTES];

/* Destination for the keygen rows' public-key export; the bytes themselves are
 * not used, only the work of producing them is measured. */
static uint8_t baseline_public_key_buffer[BASELINE_PUBLIC_KEY_MAX_LENGTH_BYTES];
static size_t baseline_public_key_length_bytes;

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
static int BaselineClassic_GenerateAgreementKey(psa_key_id_t *const key_id);
static int BaselineClassic_GenerateAgreementKeyOperation(void *context);
static int BaselineClassic_DestroyAgreementKeyCleanup(void *context);
static int BaselineClassic_DeriveOperation(void *context);
static int BaselineClassic_PrepareAgreement(BaselineClassic_AgreementContext_t *const state);
static void BaselineClassic_DestroyAgreementKeys(BaselineClassic_AgreementContext_t *const state);
static int BaselineClassic_MeasureAgreement(const BenchProvider_Request_t *const request);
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

   if (!Bench_IsAborted() && Bench_MatchesFilter(request->scheme_filter, BASELINE_ECDH_SCHEME_NAME)) {
      rows += BaselineClassic_MeasureAgreement(request);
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

   for (operation_index = 0U; operation_index < ARRAY_SIZE(baseline_agreement_operations); operation_index++) {
      visitor(BASELINE_PROVIDER_NAME, BASELINE_ECDH_SCHEME_NAME, baseline_agreement_operations[operation_index],
              user_context);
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
      if (Bench_WasRowPrinted(Bench_RunOperationEx(&keygen_operation, keygen_iterations, &stats))) {
         rows++;
      }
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
      if (Bench_WasRowPrinted(Bench_RunOperation(algorithm->scheme_name, BASELINE_OP_SIGN,
                                                 BaselineClassic_SignOperation, &state, iterations, &stats))) {
         rows++;
      }
   }
   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_VERIFY)) {
      if (Bench_WasRowPrinted(Bench_RunOperation(algorithm->scheme_name, BASELINE_OP_VERIFY,
                                                 BaselineClassic_VerifyOperation, &state, iterations, &stats))) {
         rows++;
      }
   }
   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_VERIFY_REJECT)) {
      if (Bench_WasRowPrinted(Bench_RunOperation(algorithm->scheme_name, BASELINE_OP_VERIFY_REJECT,
                                                 BaselineClassic_VerifyRejectOperation, &state, iterations, &stats))) {
         rows++;
      }
   }
   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_SIGN_MESSAGE)) {
      if (Bench_WasRowPrinted(Bench_RunOperation(algorithm->scheme_name, BASELINE_OP_SIGN_MESSAGE,
                                                 BaselineClassic_SignMessageOperation, &state, iterations, &stats))) {
         rows++;
      }
   }
   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_VERIFY_MESSAGE)) {
      if (Bench_WasRowPrinted(Bench_RunOperation(algorithm->scheme_name, BASELINE_OP_VERIFY_MESSAGE,
                                                 BaselineClassic_VerifyMessageOperation, &state, iterations, &stats))) {
         rows++;
      }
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
   psa_status_t psa_status;

   psa_set_key_usage_flags(&key_attributes, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_VERIFY_HASH |
                                                  PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_VERIFY_MESSAGE);
   psa_set_key_algorithm(&key_attributes, state->algorithm->signature_algorithm);
   psa_set_key_type(&key_attributes, state->algorithm->key_type);
   psa_set_key_bits(&key_attributes, state->algorithm->key_length_bits);

   psa_status = psa_generate_key(&key_attributes, &state->key_id);
   if (psa_status != PSA_SUCCESS) {
      return (int)psa_status;
   }

   /* Inside the window on purpose - see BASELINE_PUBLIC_KEY_MAX_LENGTH_BYTES. */
   return (int)psa_export_public_key(state->key_id, baseline_public_key_buffer, sizeof(baseline_public_key_buffer),
                                     &baseline_public_key_length_bytes);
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

/* --- ECDHE P-256 key agreement ------------------------------------------- */

/**
 * @brief Generate one ephemeral P-256 key pair usable for ECDH.
 *
 * DERIVE is the only usage asked for: an agreement key must not be usable for
 * signing, and a narrower key is also what a real handshake would provision.
 *
 * @return 0 on success, or the psa_status_t value on failure.
 */
static int BaselineClassic_GenerateAgreementKey(psa_key_id_t *const key_id)
{
   psa_key_attributes_t key_attributes = PSA_KEY_ATTRIBUTES_INIT;

   psa_set_key_usage_flags(&key_attributes, PSA_KEY_USAGE_DERIVE);
   psa_set_key_algorithm(&key_attributes, PSA_ALG_ECDH);
   psa_set_key_type(&key_attributes, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
   psa_set_key_bits(&key_attributes, BASELINE_ECDH_KEY_LENGTH_BITS);

   return (int)psa_generate_key(&key_attributes, key_id);
}

/* Measured: the ephemeral key one end contributes to a handshake - private
 * scalar AND the public point that actually goes on the wire. This is the
 * classical counterpart of ML-KEM keygen, so it has to produce a sendable
 * public key; see BASELINE_PUBLIC_KEY_MAX_LENGTH_BYTES for why the export is
 * inside the window rather than beside it. */
static int BaselineClassic_GenerateAgreementKeyOperation(void *context)
{
   BaselineClassic_AgreementContext_t *const state = (BaselineClassic_AgreementContext_t *)context;
   int rc = BaselineClassic_GenerateAgreementKey(&state->local_key_id);

   if (rc != 0) {
      return rc;
   }

   return (int)psa_export_public_key(state->local_key_id, baseline_public_key_buffer,
                                     sizeof(baseline_public_key_buffer), &baseline_public_key_length_bytes);
}

/* Bench cleanup hook: release the key the keygen call just created, between
 * iterations and outside the measured window. */
static int BaselineClassic_DestroyAgreementKeyCleanup(void *context)
{
   BaselineClassic_AgreementContext_t *const state = (BaselineClassic_AgreementContext_t *)context;
   psa_status_t psa_status;

   if (state->local_key_id == BASELINE_NO_KEY) {
      return 0;
   }
   psa_status = psa_destroy_key(state->local_key_id);
   state->local_key_id = BASELINE_NO_KEY;

   return (psa_status == PSA_SUCCESS) ? 0 : (int)psa_status;
}

/* Measured: one end of the agreement. The peer's public key is already in the
 * context, so the window holds the scalar multiplication and nothing else -
 * the direct counterpart of an ML-KEM encaps/decaps row. */
static int BaselineClassic_DeriveOperation(void *context)
{
   BaselineClassic_AgreementContext_t *const state = (BaselineClassic_AgreementContext_t *)context;

   return (int)psa_raw_key_agreement(PSA_ALG_ECDH, state->local_key_id, state->peer_public_key,
                                     state->peer_public_key_length_bytes, baseline_shared_secret_buffer,
                                     sizeof(baseline_shared_secret_buffer), &state->shared_secret_length_bytes);
}

/**
 * @brief Establish both ends: two key pairs and their exported public keys.
 *
 * @return 0 on success, or the psa_status_t value on failure.
 *
 * @post On success the context holds two live keys; on failure it holds none.
 */
static int BaselineClassic_PrepareAgreement(BaselineClassic_AgreementContext_t *const state)
{
   psa_status_t psa_status;
   int rc;

   rc = BaselineClassic_GenerateAgreementKey(&state->local_key_id);
   if (rc != 0) {
      state->local_key_id = BASELINE_NO_KEY;
      return rc;
   }
   rc = BaselineClassic_GenerateAgreementKey(&state->peer_key_id);
   if (rc != 0) {
      state->peer_key_id = BASELINE_NO_KEY;
      BaselineClassic_DestroyAgreementKeys(state);
      return rc;
   }

   psa_status = psa_export_public_key(state->local_key_id, state->local_public_key,
                                      sizeof(state->local_public_key), &state->local_public_key_length_bytes);
   if (psa_status == PSA_SUCCESS) {
      psa_status = psa_export_public_key(state->peer_key_id, state->peer_public_key, sizeof(state->peer_public_key),
                                         &state->peer_public_key_length_bytes);
   }
   if (psa_status != PSA_SUCCESS) {
      BaselineClassic_DestroyAgreementKeys(state);
      return (int)psa_status;
   }

   return 0;
}

/* Both slots are released unconditionally; a leaked slot eventually turns into
 * a keygen failure carrying a misleading status. */
static void BaselineClassic_DestroyAgreementKeys(BaselineClassic_AgreementContext_t *const state)
{
   psa_status_t psa_status;

   if (state->local_key_id != BASELINE_NO_KEY) {
      psa_status = psa_destroy_key(state->local_key_id);
      state->local_key_id = BASELINE_NO_KEY;
      if (psa_status != PSA_SUCCESS) {
         printk("# WARNING: %s: psa_destroy_key failed: %d\n", BASELINE_ECDH_SCHEME_NAME, (int)psa_status);
      }
   }
   if (state->peer_key_id != BASELINE_NO_KEY) {
      psa_status = psa_destroy_key(state->peer_key_id);
      state->peer_key_id = BASELINE_NO_KEY;
      if (psa_status != PSA_SUCCESS) {
         printk("# WARNING: %s: psa_destroy_key (peer) failed: %d\n", BASELINE_ECDH_SCHEME_NAME, (int)psa_status);
      }
   }
}

/**
 * @brief Gate and measure the ECDHE P-256 rows.
 *
 * The gate is the agreement property itself: both ends must derive the same
 * secret, byte for byte. That is the ECDH analogue of the KEM encap/decap
 * agreement check, and it follows the same rule - a scheme that fails its gate
 * is reported and skipped rather than measured.
 *
 * @return Number of rows printed.
 *
 * @post No PSA key slot is left occupied, whether or not the run succeeded.
 */
static int BaselineClassic_MeasureAgreement(const BenchProvider_Request_t *const request)
{
   const uint32_t iterations = BenchProvider_ResolveIterations(request, Bench_GetDefaultIterationCount());
   BaselineClassic_AgreementContext_t state = {
         .local_key_id = BASELINE_NO_KEY,
         .peer_key_id = BASELINE_NO_KEY,
         .local_public_key_length_bytes = 0U,
         .peer_public_key_length_bytes = 0U,
         .shared_secret_length_bytes = 0U,
   };
   const Bench_Operation_t keygen_operation = {
         .scheme_name = BASELINE_ECDH_SCHEME_NAME,
         .operation_name = BASELINE_OP_KEYGEN,
         .operation_function = BaselineClassic_GenerateAgreementKeyOperation,
         .cleanup_function = BaselineClassic_DestroyAgreementKeyCleanup,
         .context = &state,
   };
   size_t peer_secret_length_bytes = 0U;
   psa_status_t psa_status;
   Bench_Stats_t stats;
   int rows = 0;
   int rc;

   /* Gate: derive from each end and require the two secrets to match. */
   rc = BaselineClassic_PrepareAgreement(&state);
   if (rc == 0) {
      rc = BaselineClassic_DeriveOperation(&state);
   }
   if ((rc == 0) && (state.shared_secret_length_bytes != BASELINE_ECDH_SHARED_SECRET_LENGTH_BYTES)) {
      rc = BASELINE_ERROR_SECRET_LENGTH;
   }
   if (rc == 0) {
      psa_status = psa_raw_key_agreement(PSA_ALG_ECDH, state.peer_key_id, state.local_public_key,
                                         state.local_public_key_length_bytes, baseline_peer_shared_secret_buffer,
                                         sizeof(baseline_peer_shared_secret_buffer), &peer_secret_length_bytes);
      if (psa_status != PSA_SUCCESS) {
         rc = (int)psa_status;
      } else if (peer_secret_length_bytes != state.shared_secret_length_bytes) {
         rc = BASELINE_ERROR_SECRET_LENGTH;
      } else if (memcmp(baseline_shared_secret_buffer, baseline_peer_shared_secret_buffer,
                        state.shared_secret_length_bytes) != 0) {
         rc = BASELINE_ERROR_SECRET_MISMATCH;
      } else {
         rc = 0;
      }
   }
   printk("SELFTEST %s (%s) rc=%d\n", (rc == 0) ? "PASS" : "FAIL", BASELINE_ECDH_SCHEME_NAME, rc);

   /* The keygen row creates and destroys its own key every iteration, so the
	 * gate's pair is released first and the derive row re-establishes one. */
   BaselineClassic_DestroyAgreementKeys(&state);
   if (rc != 0) {
      return 0;
   }

   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_KEYGEN)) {
      if (Bench_WasRowPrinted(Bench_RunOperationEx(&keygen_operation, iterations, &stats))) {
         rows++;
      }
   }

   if (Bench_MatchesFilter(request->operation_filter, BASELINE_OP_DERIVE)) {
      rc = BaselineClassic_PrepareAgreement(&state);
      if (rc != 0) {
         printk("SETUP FAIL (%s re-key) rc=%d\n", BASELINE_ECDH_SCHEME_NAME, rc);
         return rows;
      }
      if (Bench_WasRowPrinted(Bench_RunOperation(BASELINE_ECDH_SCHEME_NAME, BASELINE_OP_DERIVE,
                                                 BaselineClassic_DeriveOperation, &state, iterations, &stats))) {
         rows++;
      }
      BaselineClassic_DestroyAgreementKeys(&state);
   }

   return rows;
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
