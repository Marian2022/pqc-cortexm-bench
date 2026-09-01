/*******************************************************************************
 * File name:   baseline_classic.c
 *
 * Description: BaselineClassic - RSA-2048 and ECDSA P-256 (thesis objective
 *              O3), measured through the SAME Bench harness as the PQC schemes
 *              so the "cost of transition" comparison is apples-to-apples.
 *
 *              Zephyr 4.4 moved Mbed TLS to the TF-PSA-Crypto split, where the
 *              legacy mbedtls_rsa_* / mbedtls_ecdsa_* headers are private.
 *              This module therefore targets the PSA Crypto API
 *              (psa/crypto.h). The provider and primitives are enabled by
 *              conf/mbedtls.conf, which the top-level CMakeLists layers in
 *              ONLY for SCHEME=rsa-2048 / ecdsa-p256.
 *
 *              The file is always compiled, but the body is active only for
 *              those two schemes (SCHEME_KIND_RSA / SCHEME_KIND_ECDSA, set
 *              globally by pqm4_glue).
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#if defined(SCHEME_KIND_RSA) || defined(SCHEME_KIND_ECDSA)

#include "baseline_classic.h"

#if defined(CONFIG_MBEDTLS_PSA_CRYPTO_C)

#include <stddef.h>
#include <stdint.h>

#include <psa/crypto.h>

#include "bench.h"

/************************ Defines *********************************************/

/* Message signed by the baseline, matching the fixed-length test message the
 * PQC images use. The length includes the terminating NUL. */
#define BASELINE_MESSAGE_LENGTH_BYTES 32U

#define BASELINE_DIGEST_LENGTH_BYTES PSA_HASH_LENGTH(PSA_ALG_SHA_256)

#if defined(SCHEME_KIND_RSA)
#define BASELINE_SCHEME_NAME        "rsa-2048"
#define BASELINE_SIGNATURE_ALGORITHM PSA_ALG_RSA_PKCS1V15_SIGN(PSA_ALG_SHA_256)
#define BASELINE_KEY_TYPE           PSA_KEY_TYPE_RSA_KEY_PAIR
#define BASELINE_KEY_LENGTH_BITS    2048U
/* RSA key generation is a rejection-sampling search for primes: a single run
 * can take seconds and the spread between runs is enormous. Measuring it 100
 * times would dominate the bench session without adding information, so one
 * sample is taken and reported as such. */
#define BASELINE_KEYGEN_ITERATION_COUNT 1U
/* A PKCS#1 v1.5 signature is exactly one modulus wide. */
#define BASELINE_SIGNATURE_MAX_LENGTH_BYTES (BASELINE_KEY_LENGTH_BITS / 8U)
#else /* SCHEME_KIND_ECDSA */
#define BASELINE_SCHEME_NAME        "ecdsa-p256"
#define BASELINE_SIGNATURE_ALGORITHM PSA_ALG_ECDSA(PSA_ALG_SHA_256)
#define BASELINE_KEY_TYPE           PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1)
#define BASELINE_KEY_LENGTH_BITS    256U
#define BASELINE_KEYGEN_ITERATION_COUNT BENCH_DEFAULT_ITERATION_COUNT
/* An ECDSA signature is the pair (r, s), each one coordinate wide. */
#define BASELINE_SIGNATURE_MAX_LENGTH_BYTES (2U * (BASELINE_KEY_LENGTH_BITS / 8U))
#endif

/* The signature sizes above are derived from BASELINE_KEY_LENGTH_BITS rather
 * than hand-written, so changing the key size cannot leave a stale buffer
 * bound behind. PSA's own PSA_SIGN_OUTPUT_SIZE() is deliberately not used:
 * for the ECC branch it does not reduce to an integer constant expression, so
 * the buffer below becomes a variably modified type at file scope, which GCC
 * warns about and MISRA forbids. */

/* PSA reserves 0 (PSA_KEY_ID_NULL) to mean "no key". */
#define BASELINE_NO_KEY ((psa_key_id_t)0)

/************************ Private Variables ***********************************/

static const uint8_t baseline_message_buffer[BASELINE_MESSAGE_LENGTH_BYTES] =
	"compare_pqc_algo baseline msg..";

/* SHA-256 of baseline_message_buffer, computed once at startup: the baselines
 * sign a digest, and hashing inside the measured window would add a cost that
 * is not part of the signature primitive. */
static uint8_t baseline_digest_buffer[BASELINE_DIGEST_LENGTH_BYTES];
static size_t baseline_digest_length_bytes;

static uint8_t baseline_signature_buffer[BASELINE_SIGNATURE_MAX_LENGTH_BYTES];
static size_t baseline_signature_length_bytes;

/* Current key pair, replaced by every key generation iteration. */
static psa_key_id_t baseline_key_id = BASELINE_NO_KEY;

/************************ Private Function Declarations ***********************/

static int BaselineClassic_GenerateKeyOperation(void *context);
static int BaselineClassic_SignOperation(void *context);
static int BaselineClassic_VerifyOperation(void *context);
static void BaselineClassic_DestroyKey(void);

/************************ Public Functions ************************************/

void BaselineClassic_RunBenchmarks(void)
{
	Bench_Stats_t stats = { 0 };
	psa_status_t psa_status;
	int rc;

	/* Idempotent: Zephyr's zephyr_init.c already initialises PSA at boot,
	 * but calling it here keeps this module usable on its own. */
	psa_status = psa_crypto_init();
	if (psa_status != PSA_SUCCESS) {
		printk("%s: psa_crypto_init failed: %d\n", BASELINE_SCHEME_NAME,
		       (int)psa_status);
		return;
	}

	psa_status = psa_hash_compute(PSA_ALG_SHA_256, baseline_message_buffer,
				      sizeof(baseline_message_buffer),
				      baseline_digest_buffer,
				      sizeof(baseline_digest_buffer),
				      &baseline_digest_length_bytes);
	if (psa_status != PSA_SUCCESS) {
		printk("%s: psa_hash_compute failed: %d\n", BASELINE_SCHEME_NAME,
		       (int)psa_status);
		return;
	}

	/* Establish a key and a valid signature before the sign/verify runs, so
	 * those benchmarks measure success paths rather than early rejections. */
	rc = BaselineClassic_GenerateKeyOperation(NULL);
	if (rc != 0) {
		printk("%s: keygen failed\n", BASELINE_SCHEME_NAME);
		return;
	}
	rc = BaselineClassic_SignOperation(NULL);
	if (rc != 0) {
		printk("%s: initial sign failed\n", BASELINE_SCHEME_NAME);
		BaselineClassic_DestroyKey();
		return;
	}

	/* Bench_RunOperation() prints the CSV row that is this function's whole
	 * output, so its status is explicitly discarded here. */
	(void)Bench_RunOperation(BASELINE_SCHEME_NAME, "keygen",
				 BaselineClassic_GenerateKeyOperation, NULL,
				 BASELINE_KEYGEN_ITERATION_COUNT, &stats);
	(void)Bench_RunOperation(BASELINE_SCHEME_NAME, "sign",
				 BaselineClassic_SignOperation, NULL,
				 BENCH_DEFAULT_ITERATION_COUNT, &stats);
	(void)Bench_RunOperation(BASELINE_SCHEME_NAME, "verify",
				 BaselineClassic_VerifyOperation, NULL,
				 BENCH_DEFAULT_ITERATION_COUNT, &stats);

	/* Release the last key: a PSA key slot is a finite resource, and leaving
	 * one occupied would make a second run in the same boot fail for a
	 * reason unrelated to the algorithm. */
	BaselineClassic_DestroyKey();
}

/************************ Private Functions ***********************************/

/**
 * @brief Generate a fresh key pair, replacing any previous one.
 *
 * @param[in] context Unused; required by Bench_OperationFunction_t.
 *
 * @return 0 on success, or the psa_status_t value on failure.
 *
 * @note The destruction of the previous key happens inside the measured window.
 *       It is a slot-bookkeeping operation, negligible beside RSA prime search
 *       and small beside an ECDSA key generation, but it is a known bias in the
 *       "keygen" row and is documented here rather than silently ignored.
 */
static int BaselineClassic_GenerateKeyOperation(void *context)
{
	psa_key_attributes_t key_attributes = PSA_KEY_ATTRIBUTES_INIT;

	ARG_UNUSED(context);

	/* Without this the repeated keygen iterations would exhaust the PSA key
	 * slot table part-way through the run. */
	BaselineClassic_DestroyKey();

	psa_set_key_usage_flags(&key_attributes,
				PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_VERIFY_HASH);
	psa_set_key_algorithm(&key_attributes, BASELINE_SIGNATURE_ALGORITHM);
	psa_set_key_type(&key_attributes, BASELINE_KEY_TYPE);
	psa_set_key_bits(&key_attributes, BASELINE_KEY_LENGTH_BITS);

	return (int)psa_generate_key(&key_attributes, &baseline_key_id);
}

static int BaselineClassic_SignOperation(void *context)
{
	ARG_UNUSED(context);
	return (int)psa_sign_hash(baseline_key_id, BASELINE_SIGNATURE_ALGORITHM,
				  baseline_digest_buffer, baseline_digest_length_bytes,
				  baseline_signature_buffer,
				  sizeof(baseline_signature_buffer),
				  &baseline_signature_length_bytes);
}

static int BaselineClassic_VerifyOperation(void *context)
{
	ARG_UNUSED(context);
	return (int)psa_verify_hash(baseline_key_id, BASELINE_SIGNATURE_ALGORITHM,
				    baseline_digest_buffer, baseline_digest_length_bytes,
				    baseline_signature_buffer,
				    baseline_signature_length_bytes);
}

/* Destroying an already-destroyed or never-created key is a caller error in
 * PSA, so the sentinel is checked first and reset afterwards. */
static void BaselineClassic_DestroyKey(void)
{
	psa_status_t psa_status;

	if (baseline_key_id == BASELINE_NO_KEY) {
		return;
	}

	psa_status = psa_destroy_key(baseline_key_id);
	baseline_key_id = BASELINE_NO_KEY;

	if (psa_status != PSA_SUCCESS) {
		/* A leaked slot eventually turns into a keygen failure with a
		 * misleading status, so surface it where it happens. */
		printk("# WARNING: %s: psa_destroy_key failed: %d\n",
		       BASELINE_SCHEME_NAME, (int)psa_status);
	}
}

#else /* !CONFIG_MBEDTLS_PSA_CRYPTO_C - compile-only stub, no crypto linked */

void BaselineClassic_RunBenchmarks(void)
{
#if defined(SCHEME_KIND_RSA)
	static const char *const scheme_name = "rsa-2048";
#else
	static const char *const scheme_name = "ecdsa-p256";
#endif

	printk("classical baseline '%s' not built: Mbed TLS PSA crypto disabled "
	       "(see conf/mbedtls.conf / O3).\n", scheme_name);
}

#endif /* CONFIG_MBEDTLS_PSA_CRYPTO_C */

#endif /* SCHEME_KIND_RSA || SCHEME_KIND_ECDSA */
