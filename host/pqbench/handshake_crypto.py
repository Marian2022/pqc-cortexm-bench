"""handshake_crypto.py - the HKDF-SHA256 key schedule, host side.

A port of src/handshake_crypto.c (docs/wp5-protocol-spec.md SS4): separate
HKDF-Extract / HKDF-Expand steps (not the combined, single-shot HKDF) because
the schedule extracts one PRK and expands it under several different labels,
and the same RFC 8446 SS7.1 HkdfLabel wire shape with "pqcb " in place of
"tls13 " - see the C file's header for why. hashlib/hmac implement HKDF's two
primitives directly (RFC 5869): Extract is one HMAC call, Expand is an HMAC
chain. There is no PSA here; this is plain Python so a reviewer can read the
two schedules side by side without also reading the PSA Crypto API.
"""
from __future__ import annotations

import hashlib
import hmac

HASH_BYTES = hashlib.sha256().digest_size  # 32
MAX_LABEL_TEXT_BYTES = 16  # matches HANDSHAKE_CRYPTO_MAX_LABEL_TEXT_BYTES

_LABEL_PREFIX = b"pqcb "


def hkdf_extract(salt: bytes, ikm: bytes) -> bytes:
    """RFC 5869: PRK = HMAC-Hash(salt, IKM)."""
    return hmac.new(salt, ikm, hashlib.sha256).digest()


def _hkdf_expand(prk: bytes, info: bytes, length: int) -> bytes:
    """RFC 5869: OKM = T(1) || T(2) || ... , T(i) = HMAC-Hash(PRK, T(i-1) || info || i)."""
    output = b""
    block = b""
    counter = 1
    while len(output) < length:
        block = hmac.new(prk, block + info + bytes([counter]), hashlib.sha256).digest()
        output += block
        counter += 1
    return output[:length]


def _build_hkdf_label(label: str, output_length: int, context: bytes) -> bytes:
    """The HkdfLabel struct handshake_crypto.c serializes: u16 output_length,
    then a length-prefixed label (= "pqcb " + text) and a length-prefixed
    context."""
    if len(label) > MAX_LABEL_TEXT_BYTES:
        raise ValueError(f"label too long: {label!r}")
    if len(context) > HASH_BYTES:
        raise ValueError(f"context too long: {len(context)} B")
    full_label = _LABEL_PREFIX + label.encode("ascii")
    return (output_length.to_bytes(2, "big")
            + bytes([len(full_label)]) + full_label
            + bytes([len(context)]) + context)


def hkdf_expand_label(secret: bytes, label: str, context: bytes, length: int) -> bytes:
    """HKDF-Expand-Label(secret, label, context, length) - spec SS4."""
    info = _build_hkdf_label(label, length, context)
    return _hkdf_expand(secret, info, length)


def hmac_sha256(key: bytes, message: bytes) -> bytes:
    """Finished_S / Finished_C (spec SS3/SS4): HMAC-SHA256(finished_key, transcript_hash)."""
    return hmac.new(key, message, hashlib.sha256).digest()


def sha256_of_empty() -> bytes:
    """Transcript-Hash("") - the fixed constant Derive-Secret(..., "derived",
    "") hashes as its context. Computed, not hardcoded, so there is nothing
    to transcribe wrong."""
    return hashlib.sha256(b"").digest()
