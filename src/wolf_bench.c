/*******************************************************************************
 * File name:   wolf_bench.c
 *
 * Description: WolfBench - wolfCrypt ML-KEM / ML-DSA benchmark
 *              (SCHEME=wolf-all).
 *
 *              The second crypto provider, measured through the SAME
 *              Bench_RunOperation() harness, on the same board, at the same
 *              clock, emitting the same CSV schema as the pqm4 images. That is
 *              the point: host/analyze.py can put wolfCrypt and pqm4 rows side
 *              by side without any special-casing.
 *
 *              Expect an asymmetry. wolfSSL ships thumb2-mlkem-asm.S and
 *              thumb2-sha3-asm.S (Cortex-M assembly for ML-KEM and Keccak) but
 *              has no ML-DSA assembly for this architecture, whereas pqm4 has
 *              hand-optimized assembly for both. So wolfCrypt should be
 *              competitive on ML-KEM and behind on ML-DSA.
 *
 *              Fairness: see src/wolfssl_user_settings.h. Without it this
 *              build would use wolfSSL's size-optimized PQC paths and the
 *              comparison would be meaningless.
 *
 *              wolfSSL's own identifiers (byte, word32, WC_RNG, MlKemKey,
 *              wc_MlDsaKey, the wc_* functions) are an external API and keep
 *              their upstream spelling.
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#if defined(SCHEME_KIND_WOLF)

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <wolfssl/wolfcrypt/settings.h>
#include <wolfssl/version.h>
#include <wolfssl/wolfcrypt/random.h>
#include <wolfssl/wolfcrypt/sha256.h>
#include <wolfssl/wolfcrypt/wc_mlkem.h>
#include <wolfssl/wolfcrypt/wc_mldsa.h>

#include "bench.h"
#include "wolf_bench.h"

/************************ Defines *********************************************/

/* Buffers are sized for the largest scheme measured here: ML-KEM-1024
 * ciphertext and ML-DSA-87 signature. */
#define WOLF_BENCH_MAX_CIPHERTEXT_LENGTH_BYTES 1568U
#define WOLF_BENCH_MAX_SIGNATURE_LENGTH_BYTES  4627U

/* FIPS 203 fixes the ML-KEM shared secret at 32 bytes for every parameter set,
 * so this is an exact length rather than an upper bound. */
#define WOLF_BENCH_SHARED_SECRET_LENGTH_BYTES 32U

/* Same fixed message the pqm4 images sign, including its terminating NUL, so
 * both providers sign byte-identical input. */
#define WOLF_BENCH_MESSAGE_LENGTH_BYTES 32U

/* wolfCrypt returns 1 from its verify functions to mean "signature valid"; the
 * function's own return code only says whether the check could be performed. */
#define WOLF_BENCH_VERIFY_RESULT_VALID 1

/* WolfBench_* internal failure codes, reported in the SELFTEST line and, for
 * the verify operation, in the CSV rc column. Negative so they cannot collide
 * with a wolfCrypt status, which is 0 on success. */
#define WOLF_BENCH_ERROR_SECRET_MISMATCH   (-1)
#define WOLF_BENCH_ERROR_SIGNATURE_REJECTED (-1)
#define WOLF_BENCH_ERROR_TAMPER_ACCEPTED   (-2)
#define WOLF_BENCH_ERROR_BUFFER_TOO_SMALL  (-3)

/************************ Types ***********************************************/

/**
 * @brief State one ML-KEM measurement needs, passed through the Bench context.
 */
typedef struct {
	MlKemKey *key;                 /**< Initialised wolfCrypt ML-KEM key. */
	WC_RNG *rng;                   /**< Seeded RNG. */
	word32 ciphertext_length_bytes;/**< Ciphertext size for this level. */
} WolfBench_KemContext_t;

/**
 * @brief State one ML-DSA measurement needs, passed through the Bench context.
 */
typedef struct {
	wc_MlDsaKey *key;              /**< Initialised wolfCrypt ML-DSA key. */
	WC_RNG *rng;                   /**< Seeded RNG. */
	word32 signature_length_bytes; /**< Length of the signature to verify. */
} WolfBench_SignContext_t;

/************************ Private Variables ***********************************/

static WC_RNG wolf_bench_rng;

static const byte wolf_bench_message_buffer[WOLF_BENCH_MESSAGE_LENGTH_BYTES] =
	"compare_pqc_algo benchmark msg.";

static MlKemKey wolf_bench_kem_key;
static byte wolf_bench_ciphertext_buffer[WOLF_BENCH_MAX_CIPHERTEXT_LENGTH_BYTES];
static byte wolf_bench_shared_secret_buffer[WOLF_BENCH_SHARED_SECRET_LENGTH_BYTES];

static wc_MlDsaKey wolf_bench_dsa_key;
static byte wolf_bench_signature_buffer[WOLF_BENCH_MAX_SIGNATURE_LENGTH_BYTES];

/************************ Private Function Declarations ***********************/

static int WolfBench_KemKeypairOperation(void *context);
static int WolfBench_KemEncapsulateOperation(void *context);
static int WolfBench_KemDecapsulateOperation(void *context);
static int WolfBench_SignKeypairOperation(void *context);
static int WolfBench_SignOperation(void *context);
static int WolfBench_VerifyOperation(void *context);
static int WolfBench_GateKem(WolfBench_KemContext_t *const kem_context);
static int WolfBench_GateSign(WolfBench_SignContext_t *const sign_context);
static void WolfBench_MeasureKem(const char *const scheme_name, int kem_type);
static void WolfBench_MeasureSign(const char *const scheme_name, byte security_level);

/************************ Public Functions ************************************/

void WolfBench_Run(void)
{
	int rc;

	printk("# provider: wolfSSL %s (crypto-only)\n", LIBWOLFSSL_VERSION_STRING);
#if defined(WOLFSSL_MLKEM_SMALL) || defined(WOLFSSL_MLDSA_SMALL)
	printk("# WARNING: size-optimized PQC paths are active - these numbers "
	       "are NOT comparable with pqm4's speed-optimized builds\n");
#else
	printk("# PQC configured for speed (see src/wolfssl_user_settings.h)\n");
#endif

	rc = wc_InitRng(&wolf_bench_rng);
	if (rc != 0) {
		printk("SELFTEST FAIL (wc_InitRng) rc=%d - no entropy, cannot "
		       "benchmark\n", rc);
		return;
	}

	WolfBench_MeasureKem("ml-kem-512", WC_ML_KEM_512);
	WolfBench_MeasureKem("ml-kem-768", WC_ML_KEM_768);
	WolfBench_MeasureKem("ml-kem-1024", WC_ML_KEM_1024);

	WolfBench_MeasureSign("ml-dsa-44", WC_ML_DSA_44);
	WolfBench_MeasureSign("ml-dsa-65", WC_ML_DSA_65);
	WolfBench_MeasureSign("ml-dsa-87", WC_ML_DSA_87);

	rc = wc_FreeRng(&wolf_bench_rng);
	if (rc != 0) {
		printk("# WARNING: wc_FreeRng rc=%d\n", rc);
	}
}

/************************ Private Functions ***********************************/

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

	return wc_MlKemKey_Encapsulate(kem_context->key, wolf_bench_ciphertext_buffer,
				       wolf_bench_shared_secret_buffer,
				       kem_context->rng);
}

static int WolfBench_KemDecapsulateOperation(void *context)
{
	WolfBench_KemContext_t *const kem_context = (WolfBench_KemContext_t *)context;

	return wc_MlKemKey_Decapsulate(kem_context->key,
				       wolf_bench_shared_secret_buffer,
				       wolf_bench_ciphertext_buffer,
				       kem_context->ciphertext_length_bytes);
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
	 * pqm4 images measure through crypto_sign_signature_ctx(..., NULL, 0). */
	return wc_MlDsaKey_SignCtx(sign_context->key, NULL, 0,
				   wolf_bench_signature_buffer, &signature_length_bytes,
				   wolf_bench_message_buffer,
				   sizeof(wolf_bench_message_buffer),
				   sign_context->rng);
}

static int WolfBench_VerifyOperation(void *context)
{
	WolfBench_SignContext_t *const sign_context = (WolfBench_SignContext_t *)context;
	int verify_result = 0;
	int rc;

	rc = wc_MlDsaKey_VerifyCtx(sign_context->key, wolf_bench_signature_buffer,
				   sign_context->signature_length_bytes, NULL, 0,
				   wolf_bench_message_buffer,
				   sizeof(wolf_bench_message_buffer), &verify_result);
	if (rc != 0) {
		return rc;
	}
	if (verify_result != WOLF_BENCH_VERIFY_RESULT_VALID) {
		/* The call succeeded but the signature was rejected. Reported as
		 * a failure so a row of "fast verifies" cannot hide a scheme
		 * that never actually validates anything. */
		return WOLF_BENCH_ERROR_SIGNATURE_REJECTED;
	}

	return 0;
}

/**
 * @brief Prove one ML-KEM level round-trips before it is measured.
 *
 * @param[in,out] kem_context Context holding an initialised key and RNG;
 *                            ciphertext_length_bytes is filled in on success.
 *
 * @return 0 on pass, or the failing wolfCrypt status / WOLF_BENCH_ERROR_* code.
 */
static int WolfBench_GateKem(WolfBench_KemContext_t *const kem_context)
{
	/* Second shared secret: decapsulation has to be compared against the
	 * encapsulated one, so both must exist at the same time. */
	byte decapsulated_secret_buffer[WOLF_BENCH_SHARED_SECRET_LENGTH_BYTES];
	int rc;

	rc = wc_MlKemKey_MakeKey(kem_context->key, kem_context->rng);
	if (rc == 0) {
		rc = wc_MlKemKey_CipherTextSize(kem_context->key,
						&kem_context->ciphertext_length_bytes);
	}
	if (rc == 0) {
		/* The buffer is sized for ML-KEM-1024; refuse rather than
		 * overflow if a larger parameter set is ever added. */
		if (kem_context->ciphertext_length_bytes >
		    (word32)sizeof(wolf_bench_ciphertext_buffer)) {
			rc = WOLF_BENCH_ERROR_BUFFER_TOO_SMALL;
		}
	}
	if (rc == 0) {
		rc = wc_MlKemKey_Encapsulate(kem_context->key,
					     wolf_bench_ciphertext_buffer,
					     wolf_bench_shared_secret_buffer,
					     kem_context->rng);
	}
	if (rc == 0) {
		rc = wc_MlKemKey_Decapsulate(kem_context->key,
					     decapsulated_secret_buffer,
					     wolf_bench_ciphertext_buffer,
					     kem_context->ciphertext_length_bytes);
	}
	if (rc == 0) {
		/* Plain memcmp: both secrets are locally generated test data, so
		 * there is no timing signal an attacker could observe. */
		if (memcmp(wolf_bench_shared_secret_buffer, decapsulated_secret_buffer,
			   sizeof(decapsulated_secret_buffer)) != 0) {
			rc = WOLF_BENCH_ERROR_SECRET_MISMATCH;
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
 *
 * @post On success wolf_bench_signature_buffer holds a valid signature over
 *       wolf_bench_message_buffer.
 */
static int WolfBench_GateSign(WolfBench_SignContext_t *const sign_context)
{
	int verify_result = 0;
	int rc;

	sign_context->signature_length_bytes = sizeof(wolf_bench_signature_buffer);

	rc = wc_MlDsaKey_MakeKey(sign_context->key, sign_context->rng);
	if (rc == 0) {
		rc = wc_MlDsaKey_SignCtx(sign_context->key, NULL, 0,
					 wolf_bench_signature_buffer,
					 &sign_context->signature_length_bytes,
					 wolf_bench_message_buffer,
					 sizeof(wolf_bench_message_buffer),
					 sign_context->rng);
	}
	if (rc == 0) {
		rc = wc_MlDsaKey_VerifyCtx(sign_context->key,
					   wolf_bench_signature_buffer,
					   sign_context->signature_length_bytes,
					   NULL, 0, wolf_bench_message_buffer,
					   sizeof(wolf_bench_message_buffer),
					   &verify_result);
		if ((rc == 0) && (verify_result != WOLF_BENCH_VERIFY_RESULT_VALID)) {
			rc = WOLF_BENCH_ERROR_SIGNATURE_REJECTED;
		}
	}
	if (rc == 0) {
		/* Flipping one bit must make verification fail. Without this a
		 * stubbed verify would pass the gate and then be reported as an
		 * implausibly fast "verify". */
		wolf_bench_signature_buffer[0] ^= 0x01U;
		verify_result = 0;
		rc = wc_MlDsaKey_VerifyCtx(sign_context->key,
					   wolf_bench_signature_buffer,
					   sign_context->signature_length_bytes,
					   NULL, 0, wolf_bench_message_buffer,
					   sizeof(wolf_bench_message_buffer),
					   &verify_result);
		/* A tampered signature may be rejected either by a nonzero
		 * status or by verify_result; only acceptance is a failure. */
		if (verify_result == WOLF_BENCH_VERIFY_RESULT_VALID) {
			rc = WOLF_BENCH_ERROR_TAMPER_ACCEPTED;
		} else {
			rc = 0;
		}
		wolf_bench_signature_buffer[0] ^= 0x01U;   /* restore */
	}

	return rc;
}

/**
 * @brief Gate and then benchmark one ML-KEM security level.
 *
 * @param[in] scheme_name CSV label, e.g. "ml-kem-768".
 * @param[in] kem_type wolfCrypt level selector, e.g. WC_ML_KEM_768.
 */
static void WolfBench_MeasureKem(const char *const scheme_name, int kem_type)
{
	Bench_Stats_t stats = { 0 };
	WolfBench_KemContext_t kem_context = { .key = &wolf_bench_kem_key,
					       .rng = &wolf_bench_rng,
					       .ciphertext_length_bytes = 0U };
	int rc;

	rc = wc_MlKemKey_Init(&wolf_bench_kem_key, kem_type, NULL, INVALID_DEVID);
	if (rc != 0) {
		printk("SELFTEST FAIL (%s init) rc=%d\n", scheme_name, rc);
		return;
	}

	/* Correctness gate: a scheme that cannot round-trip contributes no
	 * meaningful cycle counts, so prove it before measuring it. */
	rc = WolfBench_GateKem(&kem_context);
	printk("SELFTEST %s (%s) rc=%d\n", (rc == 0) ? "PASS" : "FAIL",
	       scheme_name, rc);
	if (rc != 0) {
		wc_MlKemKey_Free(&wolf_bench_kem_key);
		return;
	}

	(void)Bench_RunOperation(scheme_name, "keygen", WolfBench_KemKeypairOperation,
				 &kem_context, BENCH_DEFAULT_ITERATION_COUNT, &stats);

	/* The keygen loop left its own last key in place; re-establish a key and
	 * a matching ciphertext so encap and decap measure a valid pair. */
	rc = wc_MlKemKey_MakeKey(&wolf_bench_kem_key, &wolf_bench_rng);
	if (rc == 0) {
		rc = wc_MlKemKey_Encapsulate(&wolf_bench_kem_key,
					     wolf_bench_ciphertext_buffer,
					     wolf_bench_shared_secret_buffer,
					     &wolf_bench_rng);
	}
	if (rc != 0) {
		printk("SETUP FAIL (%s re-key) rc=%d\n", scheme_name, rc);
		wc_MlKemKey_Free(&wolf_bench_kem_key);
		return;
	}

	(void)Bench_RunOperation(scheme_name, "encap", WolfBench_KemEncapsulateOperation,
				 &kem_context, BENCH_DEFAULT_ITERATION_COUNT, &stats);
	(void)Bench_RunOperation(scheme_name, "decap", WolfBench_KemDecapsulateOperation,
				 &kem_context, BENCH_DEFAULT_ITERATION_COUNT, &stats);

	wc_MlKemKey_Free(&wolf_bench_kem_key);
}

/**
 * @brief Gate and then benchmark one ML-DSA security level.
 *
 * @param[in] scheme_name CSV label, e.g. "ml-dsa-65".
 * @param[in] security_level wolfCrypt level selector, e.g. WC_ML_DSA_65.
 */
static void WolfBench_MeasureSign(const char *const scheme_name, byte security_level)
{
	Bench_Stats_t stats = { 0 };
	WolfBench_SignContext_t sign_context = { .key = &wolf_bench_dsa_key,
						 .rng = &wolf_bench_rng,
						 .signature_length_bytes = 0U };
	int rc;

	rc = wc_MlDsaKey_Init(&wolf_bench_dsa_key, NULL, INVALID_DEVID);
	if (rc == 0) {
		rc = wc_MlDsaKey_SetParams(&wolf_bench_dsa_key, security_level);
	}
	if (rc != 0) {
		printk("SELFTEST FAIL (%s init) rc=%d\n", scheme_name, rc);
		return;
	}

	rc = WolfBench_GateSign(&sign_context);
	printk("SELFTEST %s (%s) rc=%d\n", (rc == 0) ? "PASS" : "FAIL",
	       scheme_name, rc);
	if (rc != 0) {
		wc_MlDsaKey_Free(&wolf_bench_dsa_key);
		return;
	}

	(void)Bench_RunOperation(scheme_name, "keygen", WolfBench_SignKeypairOperation,
				 &sign_context, BENCH_DEFAULT_ITERATION_COUNT, &stats);

	/* Fresh key plus a signature made under it, so verify measures a valid
	 * pair rather than a signature orphaned by the keygen loop. */
	sign_context.signature_length_bytes = sizeof(wolf_bench_signature_buffer);
	rc = wc_MlDsaKey_MakeKey(&wolf_bench_dsa_key, &wolf_bench_rng);
	if (rc == 0) {
		rc = wc_MlDsaKey_SignCtx(&wolf_bench_dsa_key, NULL, 0,
					 wolf_bench_signature_buffer,
					 &sign_context.signature_length_bytes,
					 wolf_bench_message_buffer,
					 sizeof(wolf_bench_message_buffer),
					 &wolf_bench_rng);
	}
	if (rc != 0) {
		printk("SETUP FAIL (%s re-sign) rc=%d\n", scheme_name, rc);
		wc_MlDsaKey_Free(&wolf_bench_dsa_key);
		return;
	}

	(void)Bench_RunOperation(scheme_name, "sign", WolfBench_SignOperation,
				 &sign_context, BENCH_DEFAULT_ITERATION_COUNT, &stats);
	(void)Bench_RunOperation(scheme_name, "verify", WolfBench_VerifyOperation,
				 &sign_context, BENCH_DEFAULT_ITERATION_COUNT, &stats);

	wc_MlDsaKey_Free(&wolf_bench_dsa_key);
}

#endif /* SCHEME_KIND_WOLF */
