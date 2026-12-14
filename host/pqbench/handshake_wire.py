"""handshake_wire.py - byte-level framing for the WP5 handshake, host side.

A field-for-field port of src/handshake_wire.c (docs/wp5-protocol-spec.md
SS3): the C module is the one the board actually runs, so this has to agree
with it exactly rather than invent an equivalent encoding. Pure stdlib, no
crypto - handshake_crypto.py is the key schedule, handshake_server.py the
socket loop.

One header (msg_type: 1 B, body length: 3 B big-endian) in front of every
message, then a message-specific body:

  ClientHello   protocol_version(2) client_random(32) kem_level(1)
                ek_len(2) ek
  ServerHello   server_random(32) ct_len(2) ct dsa_level(1) pk_len(2) pk
                sig_len(2) sig finished(32)
  Finished      verify_data(32)
"""
from __future__ import annotations

from dataclasses import dataclass

PROTOCOL_VERSION = 1
HEADER_BYTES = 4
RANDOM_BYTES = 32
FINISHED_BYTES = 32
MAX_U16 = 0xFFFF

MSG_CLIENT_HELLO = 1
MSG_SERVER_HELLO = 2
MSG_FINISHED = 3


class WireError(Exception):
    """A header/body did not decode - truncated, malformed, or oversized.

    One exception type is enough here (unlike the C side's distinct rc
    codes): the caller already has to tell apart "need more bytes" from
    "this peer is misbehaving" by catching socket timeouts separately, and
    every other case is simply a fatal, logged failure of this attempt.
    """


# ---- header -----------------------------------------------------------

def encode_header(msg_type: int, body: bytes) -> bytes:
    if len(body) > 0xFFFFFF:
        raise WireError(f"body too large for the u24 length field: {len(body)} B")
    return bytes([msg_type]) + len(body).to_bytes(3, "big")


def decode_header(buf: bytes) -> tuple[int, int]:
    if len(buf) < HEADER_BYTES:
        raise WireError(f"header truncated: {len(buf)} of {HEADER_BYTES} B")
    return buf[0], int.from_bytes(buf[1:4], "big")


# ---- a read cursor, mirroring handshake_wire.c's bounds-checked walk ---

class _Cursor:
    def __init__(self, body: bytes):
        self._body = body
        self._offset = 0

    def take(self, n: int) -> bytes:
        if self._offset + n > len(self._body):
            raise WireError(f"body truncated at offset {self._offset}, need {n} more B")
        chunk = self._body[self._offset:self._offset + n]
        self._offset += n
        return chunk

    def take_u16(self) -> int:
        return int.from_bytes(self.take(2), "big")

    def take_variable(self) -> bytes:
        return self.take(self.take_u16())

    @property
    def offset(self) -> int:
        return self._offset

    def require_exhausted(self) -> None:
        if self._offset != len(self._body):
            raise WireError(f"{len(self._body) - self._offset} trailing B past the declared fields")


# ---- ClientHello --------------------------------------------------------

@dataclass
class ClientHello:
    kem_level: int
    client_random: bytes
    key_share: bytes  # the ek (PQC profile) or EC point (classical)


def encode_client_hello(kem_level: int, client_random: bytes, key_share: bytes) -> bytes:
    if len(client_random) != RANDOM_BYTES:
        raise WireError(f"client_random must be {RANDOM_BYTES} B, got {len(client_random)}")
    if len(key_share) > MAX_U16:
        raise WireError(f"key_share too large for ek_len: {len(key_share)} B")
    return (PROTOCOL_VERSION.to_bytes(2, "big") + client_random + bytes([kem_level])
            + len(key_share).to_bytes(2, "big") + key_share)


def decode_client_hello(body: bytes) -> ClientHello:
    cursor = _Cursor(body)
    version = cursor.take_u16()
    if version != PROTOCOL_VERSION:
        raise WireError(f"unexpected protocol_version {version} (expected {PROTOCOL_VERSION})")
    client_random = cursor.take(RANDOM_BYTES)
    kem_level = cursor.take(1)[0]
    key_share = cursor.take_variable()
    cursor.require_exhausted()
    return ClientHello(kem_level=kem_level, client_random=client_random, key_share=key_share)


# ---- ServerHello --------------------------------------------------------

@dataclass
class ServerHello:
    server_random: bytes
    key_share: bytes  # the ct (PQC profile) or EC point (classical)
    dsa_level: int
    public_key: bytes
    signature: bytes
    finished: bytes
    # Bytes of the ORIGINAL body, from offset 0, that the signature covers -
    # everything up to and including public_key (spec SS3's transcript_hash_1).
    signed_prefix_len: int


def encode_server_hello_signed_prefix(server_random: bytes, key_share: bytes, dsa_level: int,
                                      public_key: bytes) -> bytes:
    """Everything a ServerHello's signature covers (spec SS3's input to
    transcript_hash_1, after the ClientHello): server_random, key_share and
    public_key, with their length prefixes, but not yet signature/finished.

    The server signs exactly this; a client's decode_server_hello() exposes
    the same bytes as body[:signed_prefix_len]. One function for both sides
    to build/recognise it, so they can never drift apart.
    """
    if len(server_random) != RANDOM_BYTES:
        raise WireError(f"server_random must be {RANDOM_BYTES} B, got {len(server_random)}")
    for name, field in (("key_share", key_share), ("public_key", public_key)):
        if len(field) > MAX_U16:
            raise WireError(f"{name} too large for its u16 length field: {len(field)} B")
    return (server_random
            + len(key_share).to_bytes(2, "big") + key_share
            + bytes([dsa_level])
            + len(public_key).to_bytes(2, "big") + public_key)


def encode_server_hello(server_random: bytes, key_share: bytes, dsa_level: int,
                        public_key: bytes, signature: bytes, finished: bytes) -> bytes:
    if len(finished) != FINISHED_BYTES:
        raise WireError(f"finished must be {FINISHED_BYTES} B, got {len(finished)}")
    if len(signature) > MAX_U16:
        raise WireError(f"signature too large for its u16 length field: {len(signature)} B")
    prefix = encode_server_hello_signed_prefix(server_random, key_share, dsa_level, public_key)
    return prefix + len(signature).to_bytes(2, "big") + signature + finished


def decode_server_hello(body: bytes) -> ServerHello:
    cursor = _Cursor(body)
    server_random = cursor.take(RANDOM_BYTES)
    key_share = cursor.take_variable()
    dsa_level = cursor.take(1)[0]
    public_key = cursor.take_variable()
    # Everything up to and including public_key is what the signature covers -
    # capture the boundary before consuming sig_len/sig/finished, exactly as
    # src/handshake_wire.c's HandshakeWire_DecodeServerHello() does.
    signed_prefix_len = cursor.offset
    signature = cursor.take_variable()
    finished = cursor.take(FINISHED_BYTES)
    cursor.require_exhausted()
    return ServerHello(server_random=server_random, key_share=key_share, dsa_level=dsa_level,
                       public_key=public_key, signature=signature, finished=finished,
                       signed_prefix_len=signed_prefix_len)


# ---- Finished -----------------------------------------------------------

def encode_finished(verify_data: bytes) -> bytes:
    if len(verify_data) != FINISHED_BYTES:
        raise WireError(f"verify_data must be {FINISHED_BYTES} B, got {len(verify_data)}")
    return bytes(verify_data)


def decode_finished(body: bytes) -> bytes:
    if len(body) != FINISHED_BYTES:
        raise WireError(f"Finished body must be exactly {FINISHED_BYTES} B, got {len(body)}")
    return body
