/*******************************************************************************
 * File name:   handshake_crypto.h
 *
 * Description: HandshakeCrypto - the HKDF-SHA256 key schedule primitives from
 *              docs/wp5-protocol-spec.md SS4 (HKDF-Extract, HKDF-Expand-Label)
 *              plus the HMAC-SHA256 Finished MAC, built on PSA Crypto. The
 *              running transcript hash itself stays in handshake.c, which owns
 *              the message flow; this module only turns secrets into other
 *              secrets.
 *
 *              HKDF-Expand-Label uses RFC 8446's own HkdfLabel wire shape with
 *              one deliberate difference: the label prefix is "pqcb " instead
 *              of "tls13 ", so a captured transcript can never be mistaken
 *              for a real TLS 1.3 one (spec SS4) even though the mechanics -
 *              and therefore the measured cost - are identical.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_HANDSHAKE_CRYPTO_H_
#define COMPARE_PQC_HANDSHAKE_CRYPTO_H_

/************************ Includes ********************************************/

#include <stddef.h>
#include <stdint.h>

#include <psa/crypto.h>

/************************ Defines *********************************************/

/* SHA-256 digest / PRK / traffic-secret size throughout this module. */
#define HANDSHAKE_CRYPTO_HASH_BYTES PSA_HASH_LENGTH(PSA_ALG_SHA_256)

/* Bound on the label text ("s hs traffic", the longest this handshake uses, is
 * 12 bytes), so HkdfLabel's stack buffer can be sized without a magic number. */
#define HANDSHAKE_CRYPTO_MAX_LABEL_TEXT_BYTES 16U

/************************ Public Function Declarations **************************/

/**
 * @brief  HKDF-Extract(salt, ikm) -> a HANDSHAKE_CRYPTO_HASH_BYTES PRK.
 *
 * @param[out] prk  Exactly HANDSHAKE_CRYPTO_HASH_BYTES long.
 *
 * @return 0 on success, the psa_status_t value (negated as needed - this
 *         project reports provider status codes verbatim) on failure.
 */
int HandshakeCrypto_HkdfExtract(const uint8_t *const salt, size_t saltLengthBytes, const uint8_t *const ikm,
                                size_t ikmLengthBytes, uint8_t prk[HANDSHAKE_CRYPTO_HASH_BYTES]);

/**
 * @brief  HKDF-Expand-Label(secret, label, context, outputLengthBytes).
 *
 *         context is normally a transcript hash (HANDSHAKE_CRYPTO_HASH_BYTES
 *         long) but may be any length up to that, matching RFC 8446's
 *         Derive-Secret(..., "derived", "") call with an empty context.
 *
 * @param  label             ASCII text; "pqcb " is prepended automatically.
 * @param[out] output        outputLengthBytes long.
 *
 * @return 0 on success, or a psa_status_t value.
 */
int HandshakeCrypto_HkdfExpandLabel(const uint8_t *const secret, size_t secretLengthBytes, const char *const label,
                                    const uint8_t *const context, size_t contextLengthBytes, uint8_t *const output,
                                    size_t outputLengthBytes);

/**
 * @brief  HMAC-SHA256(key, message) -> a HANDSHAKE_CRYPTO_HASH_BYTES MAC.
 *
 *         Used for both Finished_S and Finished_C (spec SS3/SS4): the finished
 *         key IS the HMAC key, imported for the one call and destroyed
 *         immediately after.
 *
 * @param[out] mac  Exactly HANDSHAKE_CRYPTO_HASH_BYTES long.
 */
int HandshakeCrypto_HmacSha256(const uint8_t *const key, size_t keyLengthBytes, const uint8_t *const message,
                               size_t messageLengthBytes, uint8_t mac[HANDSHAKE_CRYPTO_HASH_BYTES]);

/* SHA-256 of a zero-length input - the fixed constant RFC 8446's
 * Derive-Secret(Secret, "derived", "") hashes as its context. */
int HandshakeCrypto_Sha256OfEmpty(uint8_t digest[HANDSHAKE_CRYPTO_HASH_BYTES]);

#endif /* COMPARE_PQC_HANDSHAKE_CRYPTO_H_ */
