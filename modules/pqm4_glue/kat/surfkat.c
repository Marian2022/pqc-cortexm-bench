/*******************************************************************************
 * File name:   surfkat.c
 *
 * Description: SurfKat - pqm4 testvectors digest for every registry scheme.
 *
 *              Under CONFIG_PQM4_GLUE_RNG_SURF, randombytes_kat.c is a verbatim
 *              copy of the deterministic PRNG in mupq's testvectors harness.
 *              This file replays that harness's exact call sequence and absorbs
 *              the byte stream the host binary would print into SHAKE256, so one
 *              64-hex-character digest per scheme can be compared with
 *              `testvectors-host` (procedure: src/kat/README.md).
 *
 *              Mirrors, byte for byte:
 *                mupq/crypto_kem/testvectors.c   NTESTS = 2 iterations of
 *                    pk || sk || ct || key_b || key_a
 *                mupq/crypto_sign/testvectors.c  message lengths 0, 1, 2, 4 ...
 *                    below MAXMLEN = 2048, randombytes(m, len) BEFORE keypair,
 *                    then pk || sk || sm where sm = signature || message
 *
 *              The registry exposes detached signing; pqm4's attached form is
 *              exactly signature || message with the same single randombytes
 *              draw, so sm is rebuilt from the detached signature.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "surfkat.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "fips202.h"       /* shake256 incremental API, vendored mupq common */
#include "pqc_registry.h"
#include "randombytes.h"

/************************ Defines *********************************************/

/* If pqm4 ever changes these testvectors defaults, the digests stop lining up
 * with the host - keep them in step with mupq. */
#define SURFKAT_KEM_TEST_COUNT       2U
#define SURFKAT_SIGN_MAXIMUM_MESSAGE 2048U

#define SURFKAT_DIGEST_BYTES 32U

#define SURFKAT_ERROR_CALL_FAILED    (-1)
#define SURFKAT_ERROR_SECRET_MISMATCH (-2)

/************************ Private Variables ***********************************/

static uint8_t surfkat_public_key_buffer[PQC_REG_MAX_PK];
static uint8_t surfkat_secret_key_buffer[PQC_REG_MAX_SK];
static uint8_t surfkat_ciphertext_buffer[PQC_REG_MAX_CT];
static uint8_t surfkat_key_a_buffer[PQC_REG_MAX_SS];
static uint8_t surfkat_key_b_buffer[PQC_REG_MAX_SS];
static uint8_t surfkat_signature_buffer[PQC_REG_MAX_SIG];
static uint8_t surfkat_message_buffer[SURFKAT_SIGN_MAXIMUM_MESSAGE];

/************************ Private Function Declarations ***********************/

static int SurfKat_RunKem(const struct pqc_kem_impl *const kem,
			  uint8_t *const digest);
static int SurfKat_RunSign(const struct pqc_sign_impl *const sign,
			   uint8_t *const digest);
static void SurfKat_PrintDigest(const char *const scheme_name,
				const uint8_t *const digest);

/************************ Public Functions ************************************/

int SurfKat_Run(void)
{
	uint8_t digest[SURFKAT_DIGEST_BYTES];
	int result = 0;
	size_t index;

	printk("\n===== pqm4 testvectors digests (compare with testvectors-host) =====\n");

	for (index = 0U; index < pqc_kem_impl_count; index++) {
		int rc;

		RandomBytesKat_Reset();
		rc = SurfKat_RunKem(&pqc_kem_impls[index], digest);
		if (rc != 0) {
			printk("KAT run error rc=%d (%s)\n", rc, pqc_kem_impls[index].name);
			result = rc;
			continue;
		}
		SurfKat_PrintDigest(pqc_kem_impls[index].name, digest);
	}

	for (index = 0U; index < pqc_sign_impl_count; index++) {
		int rc;

		RandomBytesKat_Reset();
		rc = SurfKat_RunSign(&pqc_sign_impls[index], digest);
		if (rc != 0) {
			printk("KAT run error rc=%d (%s)\n", rc, pqc_sign_impls[index].name);
			result = rc;
			continue;
		}
		SurfKat_PrintDigest(pqc_sign_impls[index].name, digest);
	}

	printk("KAT: compare each digest against testvectors-host (src/kat/README.md)\n");
	return result;
}

/************************ Private Functions ***********************************/

static int SurfKat_RunKem(const struct pqc_kem_impl *const kem, uint8_t *const digest)
{
	shake256incctx hash_state;
	uint32_t test_index;
	int result = 0;

	shake256_inc_init(&hash_state);
	for (test_index = 0U; test_index < SURFKAT_KEM_TEST_COUNT; test_index++) {
		if (kem->keypair(surfkat_public_key_buffer, surfkat_secret_key_buffer) != 0) {
			result = SURFKAT_ERROR_CALL_FAILED;
			break;
		}
		shake256_inc_absorb(&hash_state, surfkat_public_key_buffer, kem->pk_bytes);
		shake256_inc_absorb(&hash_state, surfkat_secret_key_buffer, kem->sk_bytes);

		if (kem->enc(surfkat_ciphertext_buffer, surfkat_key_b_buffer,
			     surfkat_public_key_buffer) != 0) {
			result = SURFKAT_ERROR_CALL_FAILED;
			break;
		}
		shake256_inc_absorb(&hash_state, surfkat_ciphertext_buffer, kem->ct_bytes);
		shake256_inc_absorb(&hash_state, surfkat_key_b_buffer, kem->ss_bytes);

		if (kem->dec(surfkat_key_a_buffer, surfkat_ciphertext_buffer,
			     surfkat_secret_key_buffer) != 0) {
			result = SURFKAT_ERROR_CALL_FAILED;
			break;
		}
		shake256_inc_absorb(&hash_state, surfkat_key_a_buffer, kem->ss_bytes);

		if (memcmp(surfkat_key_a_buffer, surfkat_key_b_buffer, kem->ss_bytes) != 0) {
			result = SURFKAT_ERROR_SECRET_MISMATCH;
			break;
		}
	}
	shake256_inc_finalize(&hash_state);
	shake256_inc_squeeze(digest, SURFKAT_DIGEST_BYTES, &hash_state);
	shake256_inc_ctx_release(&hash_state);
	return result;
}

static int SurfKat_RunSign(const struct pqc_sign_impl *const sign, uint8_t *const digest)
{
	shake256incctx hash_state;
	size_t message_length;
	int result = 0;

	shake256_inc_init(&hash_state);
	for (message_length = 0U; message_length < SURFKAT_SIGN_MAXIMUM_MESSAGE;
	     message_length = (message_length == 0U) ? 1U : (message_length << 1)) {
		size_t signature_length_bytes = 0U;

		/* Message bytes are drawn BEFORE keypair, as in testvectors.c, so the
		 * PRNG stream stays aligned with the host. */
		(void)randombytes(surfkat_message_buffer, message_length);

		if (sign->keypair(surfkat_public_key_buffer, surfkat_secret_key_buffer) != 0) {
			result = SURFKAT_ERROR_CALL_FAILED;
			break;
		}
		shake256_inc_absorb(&hash_state, surfkat_public_key_buffer, sign->pk_bytes);
		shake256_inc_absorb(&hash_state, surfkat_secret_key_buffer, sign->sk_bytes);

		if (sign->sign(surfkat_signature_buffer, &signature_length_bytes,
			       surfkat_message_buffer, message_length,
			       surfkat_secret_key_buffer) != 0) {
			result = SURFKAT_ERROR_CALL_FAILED;
			break;
		}
		/* sm = signature || message, absorbed as one printed field. */
		shake256_inc_absorb(&hash_state, surfkat_signature_buffer,
				    signature_length_bytes);
		shake256_inc_absorb(&hash_state, surfkat_message_buffer, message_length);

		if (sign->verify(surfkat_signature_buffer, signature_length_bytes,
				 surfkat_message_buffer, message_length,
				 surfkat_public_key_buffer) != 0) {
			result = SURFKAT_ERROR_CALL_FAILED;
			break;
		}
	}
	shake256_inc_finalize(&hash_state);
	shake256_inc_squeeze(digest, SURFKAT_DIGEST_BYTES, &hash_state);
	shake256_inc_ctx_release(&hash_state);
	return result;
}

static void SurfKat_PrintDigest(const char *const scheme_name, const uint8_t *const digest)
{
	static const char hex_digits[] = "0123456789abcdef";
	char hex_text[(2U * SURFKAT_DIGEST_BYTES) + 1U];
	size_t index;

	for (index = 0U; index < SURFKAT_DIGEST_BYTES; index++) {
		hex_text[2U * index] = hex_digits[digest[index] >> 4];
		hex_text[(2U * index) + 1U] = hex_digits[digest[index] & 0x0FU];
	}
	hex_text[2U * SURFKAT_DIGEST_BYTES] = '\0';
	printk("KAT digest %s = %s\n", scheme_name, hex_text);
}
