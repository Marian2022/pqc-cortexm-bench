/*******************************************************************************
 * File name:   test_handshake_wire.c
 *
 * Description: Host unit tests for src/handshake_wire.c - the WP5 handshake
 *              wire framing (docs/wp5-protocol-spec.md SS3). Plain C11, no
 *              framework: compiled and run by scripts/check.py (ctest) with
 *              gcc/clang or WSL gcc, exactly like test_bench_stats.c.
 *
 *              Covers encode/decode round trips for every message type, and
 *              the negative cases spec SS9 asks the implementation to fail
 *              closed on: a truncated buffer, a wrong protocol version, and
 *              trailing bytes past a message's declared fields.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "handshake_wire.h"

/************************ Defines *********************************************/

static unsigned test_failures;
static unsigned test_checks;

#define CHECK_EQ_INT(actual, expected)                                            \
   do {                                                                           \
      int check_actual = (int)(actual);                                          \
      int check_expected = (int)(expected);                                      \
      test_checks++;                                                             \
      if (check_actual != check_expected) {                                      \
         test_failures++;                                                        \
         printf("%s:%d: expected %d, got %d\n", __FILE__, __LINE__, check_expected, \
                check_actual);                                                   \
      }                                                                          \
   } while (0)

#define CHECK_EQ_SIZE(actual, expected)                                            \
   do {                                                                           \
      size_t check_actual = (size_t)(actual);                                     \
      size_t check_expected = (size_t)(expected);                                  \
      test_checks++;                                                             \
      if (check_actual != check_expected) {                                      \
         test_failures++;                                                        \
         printf("%s:%d: expected %zu, got %zu\n", __FILE__, __LINE__, check_expected, \
                check_actual);                                                   \
      }                                                                          \
   } while (0)

#define CHECK_TRUE(condition)                                                     \
   do {                                                                           \
      test_checks++;                                                             \
      if (!(condition)) {                                                        \
         test_failures++;                                                        \
         printf("%s:%d: expected true: %s\n", __FILE__, __LINE__, #condition);   \
      }                                                                          \
   } while (0)

/************************ Tests ***************************************************/

static void FillPattern(uint8_t *const buffer, size_t lengthBytes, uint8_t seed)
{
   size_t index;

   for (index = 0U; index < lengthBytes; index++) {
      buffer[index] = (uint8_t)(seed + index);
   }
}

static void test_header_round_trip(void)
{
   uint8_t buffer[HANDSHAKE_WIRE_HEADER_BYTES];
   uint8_t messageType = 0U;
   uint32_t bodyLengthBytes = 0U;

   CHECK_EQ_INT(HandshakeWire_EncodeHeader(buffer, sizeof(buffer), HANDSHAKE_WIRE_MSG_SERVER_HELLO, 8858U),
               HANDSHAKE_WIRE_OK);
   CHECK_EQ_INT(HandshakeWire_DecodeHeader(buffer, sizeof(buffer), &messageType, &bodyLengthBytes),
               HANDSHAKE_WIRE_OK);
   CHECK_EQ_INT(messageType, HANDSHAKE_WIRE_MSG_SERVER_HELLO);
   CHECK_EQ_SIZE(bodyLengthBytes, 8858U);

   /* One byte short of the header: ask for more, never read garbage. */
   CHECK_EQ_INT(HandshakeWire_DecodeHeader(buffer, HANDSHAKE_WIRE_HEADER_BYTES - 1U, &messageType, &bodyLengthBytes),
               HANDSHAKE_WIRE_ERR_TRUNCATED);

   /* A length that would not fit a real message is still a valid header
	 * encode (the wire format does not know the hard cap) but too large to
	 * decode into a small buffer later - EncodeHeader itself only rejects
	 * past HANDSHAKE_WIRE_MAX_BODY_BYTES. */
   CHECK_EQ_INT(HandshakeWire_EncodeHeader(buffer, sizeof(buffer), HANDSHAKE_WIRE_MSG_FINISHED,
                                           HANDSHAKE_WIRE_MAX_BODY_BYTES + 1U),
               HANDSHAKE_WIRE_ERR_TOO_LARGE);
}

static void test_client_hello_round_trip(void)
{
   uint8_t keyShare[1568]; /* an ML-KEM-1024 encapsulation key, spec SS3 */
   uint8_t clientRandom[HANDSHAKE_WIRE_RANDOM_BYTES];
   uint8_t buffer[2048];
   size_t encodedLengthBytes = 0U;
   HandshakeWire_ClientHello_t decoded;

   FillPattern(keyShare, sizeof(keyShare), 0x11U);
   FillPattern(clientRandom, sizeof(clientRandom), 0x22U);

   CHECK_EQ_SIZE(HandshakeWire_ClientHelloBodyBytes(sizeof(keyShare)), 2U + 32U + 1U + 2U + sizeof(keyShare));

   CHECK_EQ_INT(HandshakeWire_EncodeClientHello(buffer, sizeof(buffer), 2U /* ml-kem-1024 */, clientRandom, keyShare,
                                                sizeof(keyShare), &encodedLengthBytes),
               HANDSHAKE_WIRE_OK);
   CHECK_EQ_SIZE(encodedLengthBytes, HandshakeWire_ClientHelloBodyBytes(sizeof(keyShare)));

   CHECK_EQ_INT(HandshakeWire_DecodeClientHello(buffer, encodedLengthBytes, &decoded), HANDSHAKE_WIRE_OK);
   CHECK_EQ_INT(decoded.kemLevel, 2U);
   CHECK_TRUE(memcmp(decoded.clientRandom, clientRandom, sizeof(clientRandom)) == 0);
   CHECK_EQ_SIZE(decoded.keyShareLengthBytes, sizeof(keyShare));
   CHECK_TRUE(memcmp(decoded.keyShare, keyShare, sizeof(keyShare)) == 0);

   /* A body one byte short of what it declares is truncated, not malformed -
	 * more of it may simply not have arrived over TCP yet (spec SS9). */
   CHECK_EQ_INT(HandshakeWire_DecodeClientHello(buffer, encodedLengthBytes - 1U, &decoded),
               HANDSHAKE_WIRE_ERR_TRUNCATED);

   /* One byte MORE than the body declares: a stray trailing byte is not a
	 * missing read, it is a message that does not match its own length. */
   buffer[encodedLengthBytes] = 0xFFU;
   CHECK_EQ_INT(HandshakeWire_DecodeClientHello(buffer, encodedLengthBytes + 1U, &decoded),
               HANDSHAKE_WIRE_ERR_MALFORMED);

   /* Corrupt protocol_version: must be rejected before anything else is
	 * trusted. */
   buffer[1] = (uint8_t)(buffer[1] ^ 0x01U);
   CHECK_EQ_INT(HandshakeWire_DecodeClientHello(buffer, encodedLengthBytes, &decoded), HANDSHAKE_WIRE_ERR_MALFORMED);

   /* A buffer too small to even hold the encode. */
   CHECK_EQ_INT(HandshakeWire_EncodeClientHello(buffer, 4U, 0U, clientRandom, keyShare, sizeof(keyShare),
                                                &encodedLengthBytes),
               HANDSHAKE_WIRE_ERR_TOO_LARGE);
}

static void test_server_hello_round_trip(void)
{
   uint8_t keyShare[1568];  /* ct, ml-kem-1024 */
   uint8_t publicKey[2592]; /* pk, ml-dsa-87   */
   uint8_t signature[4627]; /* sig, ml-dsa-87  */
   uint8_t serverRandom[HANDSHAKE_WIRE_RANDOM_BYTES];
   uint8_t finished[HANDSHAKE_WIRE_FINISHED_BYTES];
   uint8_t buffer[9000];
   size_t encodedLengthBytes = 0U;
   HandshakeWire_ServerHello_t decoded;
   size_t expectedSignedPrefixBytes;

   FillPattern(keyShare, sizeof(keyShare), 0x33U);
   FillPattern(publicKey, sizeof(publicKey), 0x44U);
   FillPattern(signature, sizeof(signature), 0x55U);
   FillPattern(serverRandom, sizeof(serverRandom), 0x66U);
   FillPattern(finished, sizeof(finished), 0x77U);

   CHECK_EQ_INT(HandshakeWire_EncodeServerHello(buffer, sizeof(buffer), serverRandom, keyShare, sizeof(keyShare),
                                                2U /* ml-dsa-87 */, publicKey, sizeof(publicKey), signature,
                                                sizeof(signature), finished, &encodedLengthBytes),
               HANDSHAKE_WIRE_OK);
   CHECK_EQ_SIZE(encodedLengthBytes,
                HandshakeWire_ServerHelloBodyBytes(sizeof(keyShare), sizeof(publicKey), sizeof(signature)));

   CHECK_EQ_INT(HandshakeWire_DecodeServerHello(buffer, encodedLengthBytes, &decoded), HANDSHAKE_WIRE_OK);
   CHECK_TRUE(memcmp(decoded.serverRandom, serverRandom, sizeof(serverRandom)) == 0);
   CHECK_EQ_SIZE(decoded.keyShareLengthBytes, sizeof(keyShare));
   CHECK_TRUE(memcmp(decoded.keyShare, keyShare, sizeof(keyShare)) == 0);
   CHECK_EQ_INT(decoded.dsaLevel, 2U);
   CHECK_EQ_SIZE(decoded.publicKeyLengthBytes, sizeof(publicKey));
   CHECK_TRUE(memcmp(decoded.publicKey, publicKey, sizeof(publicKey)) == 0);
   CHECK_EQ_SIZE(decoded.signatureLengthBytes, sizeof(signature));
   CHECK_TRUE(memcmp(decoded.signature, signature, sizeof(signature)) == 0);
   CHECK_TRUE(memcmp(decoded.finished, finished, sizeof(finished)) == 0);

   /* signedPrefixLengthBytes must point exactly past publicKey - the field
	 * the signature is defined to cover (spec SS3), no more and no less. */
   expectedSignedPrefixBytes = HANDSHAKE_WIRE_RANDOM_BYTES + 2U + sizeof(keyShare) + 1U + 2U + sizeof(publicKey);
   CHECK_EQ_SIZE(decoded.signedPrefixLengthBytes, expectedSignedPrefixBytes);

   /* Truncated: missing the whole Finished field. */
   CHECK_EQ_INT(HandshakeWire_DecodeServerHello(buffer, encodedLengthBytes - sizeof(finished), &decoded),
               HANDSHAKE_WIRE_ERR_TRUNCATED);
}

static void test_finished_round_trip(void)
{
   uint8_t verifyData[HANDSHAKE_WIRE_FINISHED_BYTES];
   uint8_t buffer[HANDSHAKE_WIRE_FINISHED_BYTES + 1U];
   size_t encodedLengthBytes = 0U;
   HandshakeWire_Finished_t decoded;

   FillPattern(verifyData, sizeof(verifyData), 0x88U);

   CHECK_EQ_INT(HandshakeWire_EncodeFinished(buffer, sizeof(buffer), verifyData, &encodedLengthBytes),
               HANDSHAKE_WIRE_OK);
   CHECK_EQ_SIZE(encodedLengthBytes, HANDSHAKE_WIRE_FINISHED_BYTES);

   CHECK_EQ_INT(HandshakeWire_DecodeFinished(buffer, HANDSHAKE_WIRE_FINISHED_BYTES, &decoded), HANDSHAKE_WIRE_OK);
   CHECK_TRUE(memcmp(decoded.verifyData, verifyData, sizeof(verifyData)) == 0);

   CHECK_EQ_INT(HandshakeWire_DecodeFinished(buffer, HANDSHAKE_WIRE_FINISHED_BYTES - 1U, &decoded),
               HANDSHAKE_WIRE_ERR_TRUNCATED);
   /* One byte past the fixed field: a Finished message cannot legitimately
	 * carry anything else. */
   CHECK_EQ_INT(HandshakeWire_DecodeFinished(buffer, HANDSHAKE_WIRE_FINISHED_BYTES + 1U, &decoded),
               HANDSHAKE_WIRE_ERR_MALFORMED);
}

static void test_bad_arguments(void)
{
   uint8_t buffer[64];
   uint8_t messageType = 0U;
   uint32_t bodyLengthBytes = 0U;
   size_t encodedLengthBytes = 0U;

   CHECK_EQ_INT(HandshakeWire_DecodeHeader(NULL, sizeof(buffer), &messageType, &bodyLengthBytes),
               HANDSHAKE_WIRE_ERR_BAD_ARGUMENT);
   CHECK_EQ_INT(HandshakeWire_EncodeHeader(buffer, sizeof(buffer), HANDSHAKE_WIRE_MSG_CLIENT_HELLO, 0U),
               HANDSHAKE_WIRE_OK);
   /* A nonzero length with a NULL pointer can never be a valid message. */
   CHECK_EQ_INT(
         HandshakeWire_EncodeClientHello(buffer, sizeof(buffer), 0U, buffer, NULL, 10U, &encodedLengthBytes),
         HANDSHAKE_WIRE_ERR_BAD_ARGUMENT);
}

/************************ Entry point *****************************************/

int main(void)
{
   test_header_round_trip();
   test_client_hello_round_trip();
   test_server_hello_round_trip();
   test_finished_round_trip();
   test_bad_arguments();

   if (test_failures != 0U) {
      printf("handshake_wire: %u of %u checks FAILED\n", test_failures, test_checks);
      return EXIT_FAILURE;
   }
   printf("handshake_wire: all %u checks passed\n", test_checks);
   return EXIT_SUCCESS;
}
