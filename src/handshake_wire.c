/*******************************************************************************
 * File name:   handshake_wire.c
 *
 * Description: HandshakeWire - implementation. Every decode function walks
 *              the body with a cursor and a remaining-bytes counter that is
 *              checked before every read, so a truncated or hand-crafted
 *              buffer is rejected rather than read out of bounds (spec SS9).
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "handshake_wire.h"

#include <string.h>

/************************ Defines *********************************************/

#define HANDSHAKE_WIRE_U16_BYTES 2U

#define HANDSHAKE_WIRE_MAX_U16 0xFFFFUL

/* ClientHello.protocol_version (spec SS3): the only value this document
 * defines. A decoder that let any value through would silently accept a
 * future, incompatible wire format. */
#define HANDSHAKE_WIRE_PROTOCOL_VERSION 1U

/************************ Private Function Declarations ***********************/

static void HandshakeWire_PutU16(uint8_t *const buffer, uint16_t value);
static uint16_t HandshakeWire_GetU16(const uint8_t *const buffer);
static void HandshakeWire_PutU24(uint8_t *const buffer, uint32_t value);
static uint32_t HandshakeWire_GetU24(const uint8_t *const buffer);

/* A read cursor over a body being decoded: tracks how many bytes remain so
 * every field access can be bounds-checked in one place. */
typedef struct {
   const uint8_t *data;
   size_t remainingBytes;
} HandshakeWire_Cursor_t;

static int HandshakeWire_CursorTakeFixed(HandshakeWire_Cursor_t *const cursor, size_t lengthBytes,
                                         const uint8_t **const out);
static int HandshakeWire_CursorTakeU8(HandshakeWire_Cursor_t *const cursor, uint8_t *const out);
static int HandshakeWire_CursorTakeU16(HandshakeWire_Cursor_t *const cursor, uint16_t *const out);
static int HandshakeWire_CursorTakeVariable(HandshakeWire_Cursor_t *const cursor, const uint8_t **const out,
                                            size_t *const outLengthBytes);

/************************ Public Functions ***************************************/

int HandshakeWire_DecodeHeader(const uint8_t *const buffer, size_t bufferLengthBytes, uint8_t *const messageType,
                               uint32_t *const bodyLengthBytes)
{
   if ((buffer == NULL) || (messageType == NULL) || (bodyLengthBytes == NULL)) {
      return HANDSHAKE_WIRE_ERR_BAD_ARGUMENT;
   }
   if (bufferLengthBytes < HANDSHAKE_WIRE_HEADER_BYTES) {
      return HANDSHAKE_WIRE_ERR_TRUNCATED;
   }

   *messageType = buffer[0];
   *bodyLengthBytes = HandshakeWire_GetU24(&buffer[1]);
   return HANDSHAKE_WIRE_OK;
}

int HandshakeWire_EncodeHeader(uint8_t *const buffer, size_t bufferLengthBytes, uint8_t messageType,
                               uint32_t bodyLengthBytes)
{
   if (buffer == NULL) {
      return HANDSHAKE_WIRE_ERR_BAD_ARGUMENT;
   }
   if ((bufferLengthBytes < HANDSHAKE_WIRE_HEADER_BYTES) || (bodyLengthBytes > HANDSHAKE_WIRE_MAX_BODY_BYTES)) {
      return HANDSHAKE_WIRE_ERR_TOO_LARGE;
   }

   buffer[0] = messageType;
   HandshakeWire_PutU24(&buffer[1], bodyLengthBytes);
   return HANDSHAKE_WIRE_OK;
}

size_t HandshakeWire_ClientHelloBodyBytes(size_t keyShareLengthBytes)
{
   /* version(2) + client_random(32) + kem_level(1) + ek_len(2) + ek */
   return HANDSHAKE_WIRE_U16_BYTES + HANDSHAKE_WIRE_RANDOM_BYTES + 1U + HANDSHAKE_WIRE_U16_BYTES +
         keyShareLengthBytes;
}

int HandshakeWire_EncodeClientHello(uint8_t *const buffer, size_t bufferLengthBytes, uint8_t kemLevel,
                                    const uint8_t clientRandom[HANDSHAKE_WIRE_RANDOM_BYTES],
                                    const uint8_t *const keyShare, size_t keyShareLengthBytes,
                                    size_t *const encodedLengthBytes)
{
   const size_t bodyLengthBytes = HandshakeWire_ClientHelloBodyBytes(keyShareLengthBytes);
   uint8_t *cursor;

   if ((buffer == NULL) || (clientRandom == NULL) || (encodedLengthBytes == NULL) ||
       ((keyShare == NULL) && (keyShareLengthBytes != 0U))) {
      return HANDSHAKE_WIRE_ERR_BAD_ARGUMENT;
   }
   if (keyShareLengthBytes > HANDSHAKE_WIRE_MAX_U16) {
      return HANDSHAKE_WIRE_ERR_BAD_ARGUMENT; /* would not round-trip through ek_len */
   }
   if (bufferLengthBytes < bodyLengthBytes) {
      return HANDSHAKE_WIRE_ERR_TOO_LARGE;
   }

   cursor = buffer;
   HandshakeWire_PutU16(cursor, (uint16_t)HANDSHAKE_WIRE_PROTOCOL_VERSION);
   cursor += HANDSHAKE_WIRE_U16_BYTES;
   (void)memcpy(cursor, clientRandom, HANDSHAKE_WIRE_RANDOM_BYTES);
   cursor += HANDSHAKE_WIRE_RANDOM_BYTES;
   *cursor = kemLevel;
   cursor += 1U;
   HandshakeWire_PutU16(cursor, (uint16_t)keyShareLengthBytes);
   cursor += HANDSHAKE_WIRE_U16_BYTES;
   if (keyShareLengthBytes > 0U) {
      (void)memcpy(cursor, keyShare, keyShareLengthBytes);
   }

   *encodedLengthBytes = bodyLengthBytes;
   return HANDSHAKE_WIRE_OK;
}

int HandshakeWire_DecodeClientHello(const uint8_t *const body, size_t bodyLengthBytes,
                                    HandshakeWire_ClientHello_t *const out)
{
   HandshakeWire_Cursor_t cursor = {body, bodyLengthBytes};
   const uint8_t *fixedField;
   uint16_t protocolVersion;
   int rc;

   if ((body == NULL) || (out == NULL)) {
      return HANDSHAKE_WIRE_ERR_BAD_ARGUMENT;
   }

   rc = HandshakeWire_CursorTakeU16(&cursor, &protocolVersion);
   if (rc != HANDSHAKE_WIRE_OK) {
      return rc;
   }
   if (protocolVersion != HANDSHAKE_WIRE_PROTOCOL_VERSION) {
      return HANDSHAKE_WIRE_ERR_MALFORMED;
   }
   rc = HandshakeWire_CursorTakeFixed(&cursor, HANDSHAKE_WIRE_RANDOM_BYTES, &fixedField);
   if (rc != HANDSHAKE_WIRE_OK) {
      return rc;
   }
   (void)memcpy(out->clientRandom, fixedField, HANDSHAKE_WIRE_RANDOM_BYTES);
   rc = HandshakeWire_CursorTakeU8(&cursor, &out->kemLevel);
   if (rc != HANDSHAKE_WIRE_OK) {
      return rc;
   }
   rc = HandshakeWire_CursorTakeVariable(&cursor, &out->keyShare, &out->keyShareLengthBytes);
   if (rc != HANDSHAKE_WIRE_OK) {
      return rc;
   }

   /* Trailing bytes beyond the declared fields are not a short read - they
	 * are bytes that do not belong to any field, which is malformed, not
	 * truncated. */
   if (cursor.remainingBytes != 0U) {
      return HANDSHAKE_WIRE_ERR_MALFORMED;
   }
   return HANDSHAKE_WIRE_OK;
}

size_t HandshakeWire_ServerHelloBodyBytes(size_t keyShareLengthBytes, size_t publicKeyLengthBytes,
                                          size_t signatureLengthBytes)
{
   /* server_random(32) + ct_len(2)+ct + dsa_level(1) + pk_len(2)+pk +
	 * sig_len(2)+sig + finished(32) */
   return HANDSHAKE_WIRE_RANDOM_BYTES + HANDSHAKE_WIRE_U16_BYTES + keyShareLengthBytes + 1U +
         HANDSHAKE_WIRE_U16_BYTES + publicKeyLengthBytes + HANDSHAKE_WIRE_U16_BYTES + signatureLengthBytes +
         HANDSHAKE_WIRE_FINISHED_BYTES;
}

int HandshakeWire_EncodeServerHello(uint8_t *const buffer, size_t bufferLengthBytes,
                                    const uint8_t serverRandom[HANDSHAKE_WIRE_RANDOM_BYTES],
                                    const uint8_t *const keyShare, size_t keyShareLengthBytes, uint8_t dsaLevel,
                                    const uint8_t *const publicKey, size_t publicKeyLengthBytes,
                                    const uint8_t *const signature, size_t signatureLengthBytes,
                                    const uint8_t finished[HANDSHAKE_WIRE_FINISHED_BYTES],
                                    size_t *const encodedLengthBytes)
{
   const size_t bodyLengthBytes =
         HandshakeWire_ServerHelloBodyBytes(keyShareLengthBytes, publicKeyLengthBytes, signatureLengthBytes);
   uint8_t *cursor;

   if ((buffer == NULL) || (serverRandom == NULL) || (finished == NULL) || (encodedLengthBytes == NULL) ||
       ((keyShare == NULL) && (keyShareLengthBytes != 0U)) ||
       ((publicKey == NULL) && (publicKeyLengthBytes != 0U)) ||
       ((signature == NULL) && (signatureLengthBytes != 0U))) {
      return HANDSHAKE_WIRE_ERR_BAD_ARGUMENT;
   }
   if ((keyShareLengthBytes > HANDSHAKE_WIRE_MAX_U16) || (publicKeyLengthBytes > HANDSHAKE_WIRE_MAX_U16) ||
       (signatureLengthBytes > HANDSHAKE_WIRE_MAX_U16)) {
      return HANDSHAKE_WIRE_ERR_BAD_ARGUMENT;
   }
   if (bufferLengthBytes < bodyLengthBytes) {
      return HANDSHAKE_WIRE_ERR_TOO_LARGE;
   }

   cursor = buffer;
   (void)memcpy(cursor, serverRandom, HANDSHAKE_WIRE_RANDOM_BYTES);
   cursor += HANDSHAKE_WIRE_RANDOM_BYTES;
   HandshakeWire_PutU16(cursor, (uint16_t)keyShareLengthBytes);
   cursor += HANDSHAKE_WIRE_U16_BYTES;
   if (keyShareLengthBytes > 0U) {
      (void)memcpy(cursor, keyShare, keyShareLengthBytes);
      cursor += keyShareLengthBytes;
   }
   *cursor = dsaLevel;
   cursor += 1U;
   HandshakeWire_PutU16(cursor, (uint16_t)publicKeyLengthBytes);
   cursor += HANDSHAKE_WIRE_U16_BYTES;
   if (publicKeyLengthBytes > 0U) {
      (void)memcpy(cursor, publicKey, publicKeyLengthBytes);
      cursor += publicKeyLengthBytes;
   }
   HandshakeWire_PutU16(cursor, (uint16_t)signatureLengthBytes);
   cursor += HANDSHAKE_WIRE_U16_BYTES;
   if (signatureLengthBytes > 0U) {
      (void)memcpy(cursor, signature, signatureLengthBytes);
      cursor += signatureLengthBytes;
   }
   (void)memcpy(cursor, finished, HANDSHAKE_WIRE_FINISHED_BYTES);

   *encodedLengthBytes = bodyLengthBytes;
   return HANDSHAKE_WIRE_OK;
}

int HandshakeWire_DecodeServerHello(const uint8_t *const body, size_t bodyLengthBytes,
                                    HandshakeWire_ServerHello_t *const out)
{
   HandshakeWire_Cursor_t cursor = {body, bodyLengthBytes};
   const uint8_t *fixedField;
   int rc;

   if ((body == NULL) || (out == NULL)) {
      return HANDSHAKE_WIRE_ERR_BAD_ARGUMENT;
   }

   rc = HandshakeWire_CursorTakeFixed(&cursor, HANDSHAKE_WIRE_RANDOM_BYTES, &fixedField);
   if (rc != HANDSHAKE_WIRE_OK) {
      return rc;
   }
   (void)memcpy(out->serverRandom, fixedField, HANDSHAKE_WIRE_RANDOM_BYTES);

   rc = HandshakeWire_CursorTakeVariable(&cursor, &out->keyShare, &out->keyShareLengthBytes);
   if (rc != HANDSHAKE_WIRE_OK) {
      return rc;
   }
   rc = HandshakeWire_CursorTakeU8(&cursor, &out->dsaLevel);
   if (rc != HANDSHAKE_WIRE_OK) {
      return rc;
   }
   rc = HandshakeWire_CursorTakeVariable(&cursor, &out->publicKey, &out->publicKeyLengthBytes);
   if (rc != HANDSHAKE_WIRE_OK) {
      return rc;
   }
   /* Everything up to and including the public key is what the signature
	 * covers (spec SS3's transcript_hash_1) - capture the boundary before
	 * consuming sig_len/sig/finished. */
   out->signedPrefixLengthBytes = bodyLengthBytes - cursor.remainingBytes;

   rc = HandshakeWire_CursorTakeVariable(&cursor, &out->signature, &out->signatureLengthBytes);
   if (rc != HANDSHAKE_WIRE_OK) {
      return rc;
   }
   rc = HandshakeWire_CursorTakeFixed(&cursor, HANDSHAKE_WIRE_FINISHED_BYTES, &fixedField);
   if (rc != HANDSHAKE_WIRE_OK) {
      return rc;
   }
   (void)memcpy(out->finished, fixedField, HANDSHAKE_WIRE_FINISHED_BYTES);

   if (cursor.remainingBytes != 0U) {
      return HANDSHAKE_WIRE_ERR_MALFORMED;
   }
   return HANDSHAKE_WIRE_OK;
}

int HandshakeWire_EncodeFinished(uint8_t *const buffer, size_t bufferLengthBytes,
                                 const uint8_t verifyData[HANDSHAKE_WIRE_FINISHED_BYTES],
                                 size_t *const encodedLengthBytes)
{
   if ((buffer == NULL) || (verifyData == NULL) || (encodedLengthBytes == NULL)) {
      return HANDSHAKE_WIRE_ERR_BAD_ARGUMENT;
   }
   if (bufferLengthBytes < HANDSHAKE_WIRE_FINISHED_BYTES) {
      return HANDSHAKE_WIRE_ERR_TOO_LARGE;
   }

   (void)memcpy(buffer, verifyData, HANDSHAKE_WIRE_FINISHED_BYTES);
   *encodedLengthBytes = HANDSHAKE_WIRE_FINISHED_BYTES;
   return HANDSHAKE_WIRE_OK;
}

int HandshakeWire_DecodeFinished(const uint8_t *const body, size_t bodyLengthBytes,
                                 HandshakeWire_Finished_t *const out)
{
   if ((body == NULL) || (out == NULL)) {
      return HANDSHAKE_WIRE_ERR_BAD_ARGUMENT;
   }
   if (bodyLengthBytes < HANDSHAKE_WIRE_FINISHED_BYTES) {
      return HANDSHAKE_WIRE_ERR_TRUNCATED;
   }
   if (bodyLengthBytes > HANDSHAKE_WIRE_FINISHED_BYTES) {
      return HANDSHAKE_WIRE_ERR_MALFORMED; /* trailing bytes past the fixed field */
   }

   (void)memcpy(out->verifyData, body, HANDSHAKE_WIRE_FINISHED_BYTES);
   return HANDSHAKE_WIRE_OK;
}

/************************ Private Functions ***************************************/

static void HandshakeWire_PutU16(uint8_t *const buffer, uint16_t value)
{
   buffer[0] = (uint8_t)(value >> 8);
   buffer[1] = (uint8_t)(value & 0xFFU);
}

static uint16_t HandshakeWire_GetU16(const uint8_t *const buffer)
{
   return (uint16_t)(((uint16_t)buffer[0] << 8) | (uint16_t)buffer[1]);
}

static void HandshakeWire_PutU24(uint8_t *const buffer, uint32_t value)
{
   buffer[0] = (uint8_t)((value >> 16) & 0xFFU);
   buffer[1] = (uint8_t)((value >> 8) & 0xFFU);
   buffer[2] = (uint8_t)(value & 0xFFU);
}

static uint32_t HandshakeWire_GetU24(const uint8_t *const buffer)
{
   return ((uint32_t)buffer[0] << 16) | ((uint32_t)buffer[1] << 8) | (uint32_t)buffer[2];
}

/* Hand back a pointer to the next `lengthBytes` of the cursor and advance it.
 * The only function here that can return an out-of-bounds pointer to the
 * caller is this one, and it never does so without the length check first. */
static int HandshakeWire_CursorTakeFixed(HandshakeWire_Cursor_t *const cursor, size_t lengthBytes,
                                         const uint8_t **const out)
{
   if (cursor->remainingBytes < lengthBytes) {
      return HANDSHAKE_WIRE_ERR_TRUNCATED;
   }
   *out = cursor->data;
   cursor->data += lengthBytes;
   cursor->remainingBytes -= lengthBytes;
   return HANDSHAKE_WIRE_OK;
}

static int HandshakeWire_CursorTakeU8(HandshakeWire_Cursor_t *const cursor, uint8_t *const out)
{
   const uint8_t *field;
   int rc = HandshakeWire_CursorTakeFixed(cursor, 1U, &field);

   if (rc == HANDSHAKE_WIRE_OK) {
      *out = field[0];
   }
   return rc;
}

static int HandshakeWire_CursorTakeU16(HandshakeWire_Cursor_t *const cursor, uint16_t *const out)
{
   const uint8_t *field;
   int rc = HandshakeWire_CursorTakeFixed(cursor, HANDSHAKE_WIRE_U16_BYTES, &field);

   if (rc == HANDSHAKE_WIRE_OK) {
      *out = HandshakeWire_GetU16(field);
   }
   return rc;
}

/* A u16 length prefix followed by that many bytes - the shape of ek/ct/pk/sig
 * in every message. `*out` points inside the cursor's own buffer. */
static int HandshakeWire_CursorTakeVariable(HandshakeWire_Cursor_t *const cursor, const uint8_t **const out,
                                            size_t *const outLengthBytes)
{
   uint16_t fieldLengthBytes;
   int rc = HandshakeWire_CursorTakeU16(cursor, &fieldLengthBytes);

   if (rc != HANDSHAKE_WIRE_OK) {
      return rc;
   }
   *outLengthBytes = fieldLengthBytes;
   return HandshakeWire_CursorTakeFixed(cursor, fieldLengthBytes, out);
}
