/*******************************************************************************
 * File name:   handshake_crypto.c
 *
 * Description: HandshakeCrypto - implementation. HKDF-Extract and
 *              HKDF-Expand are PSA's own separate algorithms (not the combined
 *              PSA_ALG_HKDF), because the TLS 1.3-shaped schedule extracts a
 *              PRK once and expands it under several different labels - the
 *              combined algorithm only supports one extract-then-expand per
 *              operation object.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "handshake_crypto.h"

#include <string.h>

/************************ Defines *********************************************/

#define HANDSHAKE_CRYPTO_LABEL_PREFIX       "pqcb "
#define HANDSHAKE_CRYPTO_LABEL_PREFIX_BYTES (sizeof(HANDSHAKE_CRYPTO_LABEL_PREFIX) - 1U)

/* HkdfLabel (RFC 8446 SS7.1, "pqcb " prefix instead of "tls13 "):
 *   u16 output_length
 *   u8  label_length; opaque label[label_length]    (= prefix + text)
 *   u8  context_length; opaque context[context_length]
 */
#define HANDSHAKE_CRYPTO_HKDF_LABEL_MAX_BYTES                                                                        \
   (2U + 1U + HANDSHAKE_CRYPTO_LABEL_PREFIX_BYTES + HANDSHAKE_CRYPTO_MAX_LABEL_TEXT_BYTES + 1U +                     \
    HANDSHAKE_CRYPTO_HASH_BYTES)

/* No key derivation/key-agreement feature here: the finished key is a plain
 * byte string imported for one HMAC call, so PSA_KEY_USAGE_SIGN_MESSAGE is
 * the only usage psa_mac_compute() needs. */
#define HANDSHAKE_CRYPTO_NO_KEY ((psa_key_id_t)0)

/************************ Private Function Declarations ***********************/

static size_t HandshakeCrypto_BuildHkdfLabel(const char *const label, size_t outputLengthBytes,
                                             const uint8_t *const context, size_t contextLengthBytes,
                                             uint8_t *const out);

/************************ Public Functions ***************************************/

int HandshakeCrypto_HkdfExtract(const uint8_t *const salt, size_t saltLengthBytes, const uint8_t *const ikm,
                                size_t ikmLengthBytes, uint8_t prk[HANDSHAKE_CRYPTO_HASH_BYTES])
{
   psa_key_derivation_operation_t operation = PSA_KEY_DERIVATION_OPERATION_INIT;
   psa_status_t psaStatus;

   psaStatus = psa_key_derivation_setup(&operation, PSA_ALG_HKDF_EXTRACT(PSA_ALG_SHA_256));
   if (psaStatus == PSA_SUCCESS) {
      psaStatus = psa_key_derivation_input_bytes(&operation, PSA_KEY_DERIVATION_INPUT_SALT, salt, saltLengthBytes);
   }
   if (psaStatus == PSA_SUCCESS) {
      psaStatus = psa_key_derivation_input_bytes(&operation, PSA_KEY_DERIVATION_INPUT_SECRET, ikm, ikmLengthBytes);
   }
   if (psaStatus == PSA_SUCCESS) {
      psaStatus = psa_key_derivation_output_bytes(&operation, prk, HANDSHAKE_CRYPTO_HASH_BYTES);
   }
   (void)psa_key_derivation_abort(&operation); /* safe even after a clean finish */
   return (int)psaStatus;
}

int HandshakeCrypto_HkdfExpandLabel(const uint8_t *const secret, size_t secretLengthBytes, const char *const label,
                                    const uint8_t *const context, size_t contextLengthBytes, uint8_t *const output,
                                    size_t outputLengthBytes)
{
   psa_key_derivation_operation_t operation = PSA_KEY_DERIVATION_OPERATION_INIT;
   uint8_t hkdfLabel[HANDSHAKE_CRYPTO_HKDF_LABEL_MAX_BYTES];
   size_t hkdfLabelLengthBytes;
   psa_status_t psaStatus;

   if ((label == NULL) || (strlen(label) > HANDSHAKE_CRYPTO_MAX_LABEL_TEXT_BYTES) ||
       (contextLengthBytes > HANDSHAKE_CRYPTO_HASH_BYTES)) {
      return (int)PSA_ERROR_INVALID_ARGUMENT;
   }
   hkdfLabelLengthBytes =
         HandshakeCrypto_BuildHkdfLabel(label, outputLengthBytes, context, contextLengthBytes, hkdfLabel);

   psaStatus = psa_key_derivation_setup(&operation, PSA_ALG_HKDF_EXPAND(PSA_ALG_SHA_256));
   if (psaStatus == PSA_SUCCESS) {
      psaStatus = psa_key_derivation_input_bytes(&operation, PSA_KEY_DERIVATION_INPUT_SECRET, secret,
                                                 secretLengthBytes);
   }
   if (psaStatus == PSA_SUCCESS) {
      psaStatus =
            psa_key_derivation_input_bytes(&operation, PSA_KEY_DERIVATION_INPUT_INFO, hkdfLabel, hkdfLabelLengthBytes);
   }
   if (psaStatus == PSA_SUCCESS) {
      psaStatus = psa_key_derivation_output_bytes(&operation, output, outputLengthBytes);
   }
   (void)psa_key_derivation_abort(&operation);
   return (int)psaStatus;
}

int HandshakeCrypto_HmacSha256(const uint8_t *const key, size_t keyLengthBytes, const uint8_t *const message,
                               size_t messageLengthBytes, uint8_t mac[HANDSHAKE_CRYPTO_HASH_BYTES])
{
   psa_key_attributes_t keyAttributes = PSA_KEY_ATTRIBUTES_INIT;
   psa_key_id_t keyId = HANDSHAKE_CRYPTO_NO_KEY;
   size_t macLengthBytes = 0U;
   psa_status_t psaStatus;

   psa_set_key_usage_flags(&keyAttributes, PSA_KEY_USAGE_SIGN_MESSAGE);
   psa_set_key_algorithm(&keyAttributes, PSA_ALG_HMAC(PSA_ALG_SHA_256));
   psa_set_key_type(&keyAttributes, PSA_KEY_TYPE_HMAC);

   psaStatus = psa_import_key(&keyAttributes, key, keyLengthBytes, &keyId);
   if (psaStatus != PSA_SUCCESS) {
      return (int)psaStatus;
   }

   psaStatus = psa_mac_compute(keyId, PSA_ALG_HMAC(PSA_ALG_SHA_256), message, messageLengthBytes, mac,
                               HANDSHAKE_CRYPTO_HASH_BYTES, &macLengthBytes);
   (void)psa_destroy_key(keyId); /* a leaked HMAC key slot would fail a later, unrelated call */
   return (int)psaStatus;
}

int HandshakeCrypto_Sha256OfEmpty(uint8_t digest[HANDSHAKE_CRYPTO_HASH_BYTES])
{
   /* Never read (input_length is 0): a dedicated dummy, rather than aliasing
	 * `digest` itself, so the input and output buffers are never the same
	 * object even in the degenerate zero-length case. */
   static const uint8_t emptyInput[1] = {0U};
   size_t digestLengthBytes = 0U;
   psa_status_t psaStatus = psa_hash_compute(PSA_ALG_SHA_256, emptyInput, 0U, digest, HANDSHAKE_CRYPTO_HASH_BYTES,
                                             &digestLengthBytes);

   return (int)psaStatus;
}

/************************ Private Functions ***************************************/

/* Serializes the HkdfLabel struct described at the top of this file into
 * `out`, which must be at least HANDSHAKE_CRYPTO_HKDF_LABEL_MAX_BYTES long -
 * guaranteed by every caller here, both of which bound label/context first. */
static size_t HandshakeCrypto_BuildHkdfLabel(const char *const label, size_t outputLengthBytes,
                                             const uint8_t *const context, size_t contextLengthBytes,
                                             uint8_t *const out)
{
   const size_t labelTextLengthBytes = strlen(label);
   const size_t fullLabelLengthBytes = HANDSHAKE_CRYPTO_LABEL_PREFIX_BYTES + labelTextLengthBytes;
   size_t offset = 0U;

   out[offset] = (uint8_t)((outputLengthBytes >> 8) & 0xFFU);
   out[offset + 1U] = (uint8_t)(outputLengthBytes & 0xFFU);
   offset += 2U;

   out[offset] = (uint8_t)fullLabelLengthBytes;
   offset += 1U;
   (void)memcpy(&out[offset], HANDSHAKE_CRYPTO_LABEL_PREFIX, HANDSHAKE_CRYPTO_LABEL_PREFIX_BYTES);
   offset += HANDSHAKE_CRYPTO_LABEL_PREFIX_BYTES;
   (void)memcpy(&out[offset], label, labelTextLengthBytes);
   offset += labelTextLengthBytes;

   out[offset] = (uint8_t)contextLengthBytes;
   offset += 1U;
   if (contextLengthBytes > 0U) {
      (void)memcpy(&out[offset], context, contextLengthBytes);
      offset += contextLengthBytes;
   }

   return offset;
}
