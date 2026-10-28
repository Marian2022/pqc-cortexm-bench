/*******************************************************************************
 * File name:   handshake_wire.h
 *
 * Description: HandshakeWire - byte-level framing for the WP5 handshake
 *              (docs/wp5-protocol-spec.md). Encode/decode only: no crypto, no
 *              sockets, no Zephyr - plain C11 so it compiles for the host test
 *              (tests/host_c/test_handshake_wire.c) exactly like bench_stats.c.
 *
 *              One header (msg_type + u24 length) in front of every message,
 *              then a message-specific body. Decoding never trusts the wire:
 *              every length is bounds-checked against the caller's buffer
 *              before anything is read out of it (spec SS9, truncated/
 *              oversized-flight negative tests).
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_HANDSHAKE_WIRE_H_
#define COMPARE_PQC_HANDSHAKE_WIRE_H_

/************************ Includes ********************************************/

#include <stddef.h>
#include <stdint.h>

/************************ Defines *********************************************/

/* 1 B msg_type + 3 B big-endian length (spec SS3). */
#define HANDSHAKE_WIRE_HEADER_BYTES 4U

#define HANDSHAKE_WIRE_RANDOM_BYTES   32U
#define HANDSHAKE_WIRE_FINISHED_BYTES 32U

/* u24 cannot express more than this; the real messages are far smaller
 * (spec SS3's largest ServerHello is under 9 KiB), but a value this side of
 * the field's own ceiling can still never be truncation - it is definitely
 * malformed. */
#define HANDSHAKE_WIRE_MAX_BODY_BYTES 0x00FFFFFFUL

/* Returned by every decode/encode function below. */
#define HANDSHAKE_WIRE_OK 0
/* Fewer bytes are available than the message needs - ask for more and retry,
 * never an error on its own (spec SS9: a flight spans several TCP segments). */
#define HANDSHAKE_WIRE_ERR_TRUNCATED (-1)
/* The body/message would not fit the caller's buffer even if fully present. */
#define HANDSHAKE_WIRE_ERR_TOO_LARGE (-2)
/* A length field inside the body is inconsistent with the body itself (spec
 * SS9: this is what a bit-flipped or hand-crafted message trips). */
#define HANDSHAKE_WIRE_ERR_MALFORMED (-3)
/* A NULL pointer or a buffer too small to even hold a fixed-size field. */
#define HANDSHAKE_WIRE_ERR_BAD_ARGUMENT (-4)

/************************ Types ***********************************************/

typedef enum {
   HANDSHAKE_WIRE_MSG_CLIENT_HELLO = 1,
   HANDSHAKE_WIRE_MSG_SERVER_HELLO = 2,
   HANDSHAKE_WIRE_MSG_FINISHED = 3,
} HandshakeWire_MessageType_t;

/* Decoded ClientHello: client_random is copied out (fixed size); key_share
 * points INSIDE the caller's body buffer rather than being copied, since the
 * largest one (an ML-KEM-1024 encapsulation key) is already sitting in a
 * buffer sized for it - see spec SS3, "ek". */
typedef struct {
   uint8_t kemLevel;
   uint8_t clientRandom[HANDSHAKE_WIRE_RANDOM_BYTES];
   const uint8_t *keyShare; /* the ek (PQC profile) or EC point (classical) */
   size_t keyShareLengthBytes;
} HandshakeWire_ClientHello_t;

/* Decoded ServerHello. signedPrefixLengthBytes is how many bytes of the
 * ORIGINAL body (starting at byte 0) are covered by sig/finished - i.e.
 * everything up to and including publicKey - so the caller can hash
 * body[0..signedPrefixLengthBytes) for transcript_hash_1 (spec SS3) without
 * this module knowing anything about hashing. */
typedef struct {
   uint8_t serverRandom[HANDSHAKE_WIRE_RANDOM_BYTES];
   const uint8_t *keyShare; /* the ct (PQC profile) or EC point (classical) */
   size_t keyShareLengthBytes;
   uint8_t dsaLevel;
   const uint8_t *publicKey; /* the server's raw signing public key */
   size_t publicKeyLengthBytes;
   const uint8_t *signature;
   size_t signatureLengthBytes;
   uint8_t finished[HANDSHAKE_WIRE_FINISHED_BYTES];
   size_t signedPrefixLengthBytes;
} HandshakeWire_ServerHello_t;

typedef struct {
   uint8_t verifyData[HANDSHAKE_WIRE_FINISHED_BYTES];
} HandshakeWire_Finished_t;

/************************ Public Function Declarations **************************/

/**
 * @brief  Try to read the 4-byte message header out of `buffer`.
 *
 * @param[in]  buffer           Bytes received so far.
 * @param      bufferLengthBytes How many of them are valid.
 * @param[out] messageType      Set on success.
 * @param[out] bodyLengthBytes  Set on success.
 *
 * @return HANDSHAKE_WIRE_OK, HANDSHAKE_WIRE_ERR_TRUNCATED (fewer than
 *         HANDSHAKE_WIRE_HEADER_BYTES available - read more and retry), or
 *         HANDSHAKE_WIRE_ERR_BAD_ARGUMENT.
 */
int HandshakeWire_DecodeHeader(const uint8_t *const buffer, size_t bufferLengthBytes, uint8_t *const messageType,
                               uint32_t *const bodyLengthBytes);

/**
 * @brief  Write the 4-byte message header into `buffer`.
 *
 * @return HANDSHAKE_WIRE_OK, HANDSHAKE_WIRE_ERR_TOO_LARGE (buffer too small,
 *         or bodyLengthBytes exceeds HANDSHAKE_WIRE_MAX_BODY_BYTES), or
 *         HANDSHAKE_WIRE_ERR_BAD_ARGUMENT.
 */
int HandshakeWire_EncodeHeader(uint8_t *const buffer, size_t bufferLengthBytes, uint8_t messageType,
                               uint32_t bodyLengthBytes);

/* Exact ClientHello body size for a given key-share length (spec SS3: 2 + 32
 * + 1 + 2 + keyShareLengthBytes). Lets a caller size its send buffer before
 * encoding. */
size_t HandshakeWire_ClientHelloBodyBytes(size_t keyShareLengthBytes);

/**
 * @brief  Encode a ClientHello body (everything after the 4-byte header).
 *
 * @param[out] encodedLengthBytes  Bytes actually written; untouched on error.
 *
 * @return HANDSHAKE_WIRE_OK, HANDSHAKE_WIRE_ERR_TOO_LARGE, or
 *         HANDSHAKE_WIRE_ERR_BAD_ARGUMENT (NULL keyShare with nonzero
 *         length, or a length that would not round-trip through the 16-bit
 *         ek_len field).
 */
int HandshakeWire_EncodeClientHello(uint8_t *const buffer, size_t bufferLengthBytes, uint8_t kemLevel,
                                    const uint8_t clientRandom[HANDSHAKE_WIRE_RANDOM_BYTES],
                                    const uint8_t *const keyShare, size_t keyShareLengthBytes,
                                    size_t *const encodedLengthBytes);

/**
 * @brief  Decode a ClientHello body. `out->keyShare` points INTO `body`, so
 *         `body` must stay valid for as long as `out` is used.
 *
 * @param  bodyLengthBytes  Exactly the body length a header decode reported -
 *                          a short body is HANDSHAKE_WIRE_ERR_TRUNCATED, a
 *                          body with trailing bytes past the declared
 *                          key-share length is HANDSHAKE_WIRE_ERR_MALFORMED.
 *
 * @return HANDSHAKE_WIRE_OK, HANDSHAKE_WIRE_ERR_TRUNCATED,
 *         HANDSHAKE_WIRE_ERR_MALFORMED, or HANDSHAKE_WIRE_ERR_BAD_ARGUMENT.
 */
int HandshakeWire_DecodeClientHello(const uint8_t *const body, size_t bodyLengthBytes,
                                    HandshakeWire_ClientHello_t *const out);

/* Exact ServerHello body size for given field lengths (spec SS3). */
size_t HandshakeWire_ServerHelloBodyBytes(size_t keyShareLengthBytes, size_t publicKeyLengthBytes,
                                          size_t signatureLengthBytes);

/**
 * @brief  Encode a ServerHello body.
 *
 * @return HANDSHAKE_WIRE_OK, HANDSHAKE_WIRE_ERR_TOO_LARGE, or
 *         HANDSHAKE_WIRE_ERR_BAD_ARGUMENT.
 */
int HandshakeWire_EncodeServerHello(uint8_t *const buffer, size_t bufferLengthBytes,
                                    const uint8_t serverRandom[HANDSHAKE_WIRE_RANDOM_BYTES],
                                    const uint8_t *const keyShare, size_t keyShareLengthBytes, uint8_t dsaLevel,
                                    const uint8_t *const publicKey, size_t publicKeyLengthBytes,
                                    const uint8_t *const signature, size_t signatureLengthBytes,
                                    const uint8_t finished[HANDSHAKE_WIRE_FINISHED_BYTES],
                                    size_t *const encodedLengthBytes);

/**
 * @brief  Decode a ServerHello body. `out->keyShare`, `out->publicKey` and
 *         `out->signature` point INTO `body`.
 *
 * @return HANDSHAKE_WIRE_OK, HANDSHAKE_WIRE_ERR_TRUNCATED,
 *         HANDSHAKE_WIRE_ERR_MALFORMED, or HANDSHAKE_WIRE_ERR_BAD_ARGUMENT.
 */
int HandshakeWire_DecodeServerHello(const uint8_t *const body, size_t bodyLengthBytes,
                                    HandshakeWire_ServerHello_t *const out);

/* Fixed size: HANDSHAKE_WIRE_FINISHED_BYTES. */
int HandshakeWire_EncodeFinished(uint8_t *const buffer, size_t bufferLengthBytes,
                                 const uint8_t verifyData[HANDSHAKE_WIRE_FINISHED_BYTES],
                                 size_t *const encodedLengthBytes);

int HandshakeWire_DecodeFinished(const uint8_t *const body, size_t bodyLengthBytes,
                                 HandshakeWire_Finished_t *const out);

#endif /* COMPARE_PQC_HANDSHAKE_WIRE_H_ */
