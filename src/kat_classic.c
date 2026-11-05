/*******************************************************************************
 * File name:   kat_classic.c
 *
 * Description: KatClassic - known answers for RSA-2048 and ECDSA P-256 through
 *              the same PSA API the baseline benchmarks use.
 *
 *              Both signature schemes are exercised deterministically, so the
 *              device output must match a fixed answer byte for byte:
 *                ECDSA P-256  deterministic ECDSA (RFC 6979) reproduces the
 *                             published RFC 6979 A.2.5 signature
 *                RSA-2048     PKCS#1 v1.5 is deterministic; the answer was
 *                             computed by OpenSSL (tools/gen_classic_kat.py)
 *              and each known signature must verify, with a one-bit tamper
 *              rejected.
 *
 *              ECDH P-256 is checked too, against a shared secret OpenSSL
 *              computed for the same two fixed scalars. That is deliberately
 *              stronger than the round-trip gate the benchmark images run: a
 *              gate only shows the two ends agree with each other, which a
 *              uniformly broken implementation also manages.
 *
 *              The benchmarks measure randomized ECDSA (PSA_ALG_ECDSA); the KAT
 *              uses the deterministic variant only because a randomized
 *              signature has no fixed answer. Verification is identical for
 *              both, and it is checked with the benchmark's own algorithm id.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "kat_classic.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <psa/crypto.h>

#include "kat/classic_vectors.h"

/************************ Defines *********************************************/

#define KAT_CLASSIC_SIGNATURE_BUFFER_BYTES 256U
#define KAT_CLASSIC_TAMPER_MASK            0x01U

#define KAT_CLASSIC_ECDH_SCHEME_NAME "ecdh-p256"
#define KAT_CLASSIC_ECDH_KEY_BITS    256U

/************************ Types ***********************************************/

typedef struct {
   const char *scheme_name;
   psa_key_type_t key_pair_type;
   psa_key_type_t public_key_type;
   size_t key_bits;
   psa_algorithm_t sign_algorithm;   /* deterministic, for the known answer */
   psa_algorithm_t verify_algorithm; /* what the benchmark uses */
   const uint8_t *private_key;
   size_t private_key_length;
   const uint8_t *public_key;
   size_t public_key_length;
   const uint8_t *message;
   size_t message_length;
   const uint8_t *signature;
   size_t signature_length;
} KatClassic_Vector_t;

/************************ Private Variables ***********************************/

static const KatClassic_Vector_t kat_classic_vectors[] = {
      {
            .scheme_name = "ecdsa-p256",
            .key_pair_type = PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1),
            .public_key_type = PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1),
            .key_bits = 256U,
            .sign_algorithm = PSA_ALG_DETERMINISTIC_ECDSA(PSA_ALG_SHA_256),
            .verify_algorithm = PSA_ALG_ECDSA(PSA_ALG_SHA_256),
            .private_key = kat_ecdsa_p256_private_key,
            .private_key_length = sizeof(kat_ecdsa_p256_private_key),
            .public_key = kat_ecdsa_p256_public_key,
            .public_key_length = sizeof(kat_ecdsa_p256_public_key),
            .message = kat_ecdsa_p256_message,
            .message_length = sizeof(kat_ecdsa_p256_message),
            .signature = kat_ecdsa_p256_signature,
            .signature_length = sizeof(kat_ecdsa_p256_signature),
      },
      {
            .scheme_name = "rsa-2048",
            .key_pair_type = PSA_KEY_TYPE_RSA_KEY_PAIR,
            .public_key_type = PSA_KEY_TYPE_RSA_PUBLIC_KEY,
            .key_bits = 2048U,
            .sign_algorithm = PSA_ALG_RSA_PKCS1V15_SIGN(PSA_ALG_SHA_256),
            .verify_algorithm = PSA_ALG_RSA_PKCS1V15_SIGN(PSA_ALG_SHA_256),
            .private_key = kat_rsa_2048_private_key,
            .private_key_length = sizeof(kat_rsa_2048_private_key),
            .public_key = kat_rsa_2048_public_key,
            .public_key_length = sizeof(kat_rsa_2048_public_key),
            .message = kat_rsa_2048_message,
            .message_length = sizeof(kat_rsa_2048_message),
            .signature = kat_rsa_2048_signature,
            .signature_length = sizeof(kat_rsa_2048_signature),
      },
};

static uint8_t kat_classic_signature_buffer[KAT_CLASSIC_SIGNATURE_BUFFER_BYTES];

static uint8_t kat_classic_shared_secret_buffer[sizeof(kat_ecdh_p256_shared_secret)];
static uint8_t kat_classic_peer_key_buffer[sizeof(kat_ecdh_p256_peer_public_key)];

/************************ Private Function Declarations ***********************/

static int KatClassic_RunVector(const KatClassic_Vector_t *const vector);
static int KatClassic_RunAgreement(void);
static psa_status_t KatClassic_ImportKey(const KatClassic_Vector_t *const vector, bool is_key_pair,
                                         psa_key_id_t *const key_id);
static int KatClassic_Report(const char *const scheme_name, const char *const check_name, bool is_passed,
                             psa_status_t psa_status);

/************************ Public Functions ************************************/

int KatClassic_Run(void)
{
   psa_status_t psa_status = psa_crypto_init();
   int failures = 0;
   size_t index;

   printk("\n===== classical known answers (PSA) =====\n");
   if (psa_status != PSA_SUCCESS) {
      printk("CLASSICKAT FAIL: psa_crypto_init rc=%d\n", (int)psa_status);
      return (int)psa_status;
   }

   for (index = 0U; index < ARRAY_SIZE(kat_classic_vectors); index++) {
      failures += KatClassic_RunVector(&kat_classic_vectors[index]);
   }
   failures += KatClassic_RunAgreement();
   return failures;
}

/************************ Private Functions ***********************************/

/* Returns the number of failed checks for one vector. */
static int KatClassic_RunVector(const KatClassic_Vector_t *const vector)
{
   psa_key_id_t key_pair_id = PSA_KEY_ID_NULL;
   psa_key_id_t public_key_id = PSA_KEY_ID_NULL;
   size_t signature_length = 0U;
   psa_status_t psa_status;
   int failures = 0;

   /* Refuse rather than overflow - but fall through to the summary line, so
    * every vector reports one "KAT ... (scheme)" line whatever went wrong. */
   if (vector->signature_length > sizeof(kat_classic_signature_buffer)) {
      failures += KatClassic_Report(vector->scheme_name, "buffer", false, PSA_SUCCESS);
      printk("KAT FAIL (%s) failures=%d\n", vector->scheme_name, failures);
      return failures;
   }

   /* Sign with the imported private key: must reproduce the known answer. */
   psa_status = KatClassic_ImportKey(vector, true, &key_pair_id);
   if (psa_status == PSA_SUCCESS) {
      psa_status =
            psa_sign_message(key_pair_id, vector->sign_algorithm, vector->message, vector->message_length,
                             kat_classic_signature_buffer, sizeof(kat_classic_signature_buffer), &signature_length);
   }
   failures += KatClassic_Report(
         vector->scheme_name, "sign matches known answer",
         (psa_status == PSA_SUCCESS) && (signature_length == vector->signature_length) &&
               (memcmp(kat_classic_signature_buffer, vector->signature, vector->signature_length) == 0),
         psa_status);

   /* Verify the known signature with the imported public key. */
   psa_status = KatClassic_ImportKey(vector, false, &public_key_id);
   if (psa_status == PSA_SUCCESS) {
      psa_status = psa_verify_message(public_key_id, vector->verify_algorithm, vector->message, vector->message_length,
                                      vector->signature, vector->signature_length);
   }
   failures += KatClassic_Report(vector->scheme_name, "verify known signature", psa_status == PSA_SUCCESS, psa_status);

   /* A one-bit tamper must be rejected as an invalid signature. */
   if (public_key_id != PSA_KEY_ID_NULL) {
      (void)memcpy(kat_classic_signature_buffer, vector->signature, vector->signature_length);
      kat_classic_signature_buffer[0] ^= KAT_CLASSIC_TAMPER_MASK;
      psa_status = psa_verify_message(public_key_id, vector->verify_algorithm, vector->message, vector->message_length,
                                      kat_classic_signature_buffer, vector->signature_length);
      failures += KatClassic_Report(vector->scheme_name, "reject tampered signature",
                                    psa_status == PSA_ERROR_INVALID_SIGNATURE, psa_status);
   }

   if (key_pair_id != PSA_KEY_ID_NULL) {
      (void)psa_destroy_key(key_pair_id);
   }
   if (public_key_id != PSA_KEY_ID_NULL) {
      (void)psa_destroy_key(public_key_id);
   }

   printk("KAT %s (%s) failures=%d\n", (failures == 0) ? "PASS" : "FAIL", vector->scheme_name, failures);
   return failures;
}

/**
 * @brief Known-answer test for ECDH P-256 key agreement.
 *
 * ECDH does not fit the vector table above: there is no signature to reproduce
 * and none to tamper with. It gets its own function rather than a set of
 * unused fields.
 *
 * This is the check the board's own agreement gate cannot make. That gate has
 * both ends derive a secret and compares them, which an implementation that is
 * uniformly wrong would pass just as happily. Here the expected secret came
 * from OpenSSL (tools/gen_classic_kat.py), so what is tested is agreement with
 * an INDEPENDENT implementation - the same standard the pqm4 schemes are held
 * to by the NIST ACVP vectors.
 *
 * @return Number of failed checks.
 *
 * @post No PSA key slot is left occupied.
 */
static int KatClassic_RunAgreement(void)
{
   psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
   psa_key_id_t key_id = PSA_KEY_ID_NULL;
   size_t shared_secret_length = 0U;
   psa_status_t psa_status;
   int failures = 0;

   psa_set_key_type(&attributes, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
   psa_set_key_bits(&attributes, KAT_CLASSIC_ECDH_KEY_BITS);
   psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_DERIVE);
   psa_set_key_algorithm(&attributes, PSA_ALG_ECDH);

   psa_status = psa_import_key(&attributes, kat_ecdh_p256_private_key, sizeof(kat_ecdh_p256_private_key), &key_id);
   if (psa_status == PSA_SUCCESS) {
      psa_status = psa_raw_key_agreement(PSA_ALG_ECDH, key_id, kat_ecdh_p256_peer_public_key,
                                         sizeof(kat_ecdh_p256_peer_public_key), kat_classic_shared_secret_buffer,
                                         sizeof(kat_classic_shared_secret_buffer), &shared_secret_length);
   }
   failures += KatClassic_Report(
         KAT_CLASSIC_ECDH_SCHEME_NAME, "shared secret matches known answer",
         (psa_status == PSA_SUCCESS) && (shared_secret_length == sizeof(kat_ecdh_p256_shared_secret)) &&
               (memcmp(kat_classic_shared_secret_buffer, kat_ecdh_p256_shared_secret,
                       sizeof(kat_ecdh_p256_shared_secret)) == 0),
         psa_status);

   /* Negative case: a peer point that is no longer on the curve must be
	 * refused, not quietly used. Accepting one is the invalid-curve attack,
	 * and it leaks the private scalar. Flipping a bit of X is enough to leave
	 * the curve. Any non-success status counts as a correct refusal; which
	 * one PSA picks is an implementation detail. */
   if (key_id != PSA_KEY_ID_NULL) {
      (void)memcpy(kat_classic_peer_key_buffer, kat_ecdh_p256_peer_public_key,
                   sizeof(kat_ecdh_p256_peer_public_key));
      kat_classic_peer_key_buffer[1] ^= KAT_CLASSIC_TAMPER_MASK;
      psa_status = psa_raw_key_agreement(PSA_ALG_ECDH, key_id, kat_classic_peer_key_buffer,
                                         sizeof(kat_classic_peer_key_buffer), kat_classic_shared_secret_buffer,
                                         sizeof(kat_classic_shared_secret_buffer), &shared_secret_length);
      failures += KatClassic_Report(KAT_CLASSIC_ECDH_SCHEME_NAME, "reject off-curve peer key",
                                    psa_status != PSA_SUCCESS, psa_status);
      (void)psa_destroy_key(key_id);
   }

   printk("KAT %s (%s) failures=%d\n", (failures == 0) ? "PASS" : "FAIL", KAT_CLASSIC_ECDH_SCHEME_NAME, failures);
   return failures;
}

static psa_status_t KatClassic_ImportKey(const KatClassic_Vector_t *const vector, bool is_key_pair,
                                         psa_key_id_t *const key_id)
{
   psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;

   psa_set_key_type(&attributes, is_key_pair ? vector->key_pair_type : vector->public_key_type);
   psa_set_key_bits(&attributes, vector->key_bits);
   psa_set_key_usage_flags(&attributes, is_key_pair ? PSA_KEY_USAGE_SIGN_MESSAGE : PSA_KEY_USAGE_VERIFY_MESSAGE);
   psa_set_key_algorithm(&attributes, is_key_pair ? vector->sign_algorithm : vector->verify_algorithm);

   return psa_import_key(&attributes, is_key_pair ? vector->private_key : vector->public_key,
                         is_key_pair ? vector->private_key_length : vector->public_key_length, key_id);
}

/* Print one check. Returns 1 on failure, 0 on pass. */
static int KatClassic_Report(const char *const scheme_name, const char *const check_name, bool is_passed,
                             psa_status_t psa_status)
{
   printk("CLASSICKAT %s %s: %s (psa rc=%d)\n", scheme_name, check_name, is_passed ? "OK" : "MISMATCH",
          (int)psa_status);
   return is_passed ? 0 : 1;
}
