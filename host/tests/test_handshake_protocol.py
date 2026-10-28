"""End-to-end proof that pqbench.handshake_server speaks its own spec.

The host-only check, runnable without a board (the board-against-server run
is recorded separately, WBS M7): evidence that the Python server's wire
framing and HKDF-SHA256 key schedule are internally consistent with
docs/wp5-protocol-spec.md. A hand-written client, built
from the same primitives src/handshake.c itself uses conceptually (ML-KEM
encaps/decaps and ML-DSA verify from an INDEPENDENT library, pqcrypto - see
host/requirements.txt), completes a real handshake against the real server
object over a real loopback TCP socket.

This client is deliberately NOT imported from pqbench.handshake_server: it
re-derives the schedule itself (via the shared handshake_crypto/handshake_wire
modules, exactly as the task allows) so a bug the server and this test would
both make the same way is still somewhat less likely than if the test simply
called back into the server's own handler.
"""
from __future__ import annotations

import hashlib
import hmac as hmac_module
import os
import socket
import time

import pytest

from pqbench import handshake_crypto as crypto
from pqbench import handshake_wire as wire
from pqbench.handshake_server import HandshakeServer, load_keys

pqcrypto = pytest.importorskip("pqcrypto", reason="pqcrypto not installed (pip install -r host/requirements.txt)")
from pqcrypto.kem import ml_kem_512, ml_kem_768, ml_kem_1024  # noqa: E402
from pqcrypto.sign import ml_dsa_44, ml_dsa_65, ml_dsa_87  # noqa: E402

_KEM_BY_LEVEL = {0: ml_kem_512, 1: ml_kem_768, 2: ml_kem_1024}
_SIGN_BY_LEVEL = {0: ml_dsa_44, 1: ml_dsa_65, 2: ml_dsa_87}
_PROFILE_BY_LEVEL = {0: "pqc-512", 1: "pqc-768", 2: "pqc-1024"}


def _run_client_handshake(port: int, level: int, pinned_public_key: bytes) -> None:
    """A from-scratch client for one profile, mirroring src/handshake.c's
    Handshake_RunClientFlow() step for step."""
    kem = _KEM_BY_LEVEL[level]
    sign = _SIGN_BY_LEVEL[level]

    client_public_key, client_secret_key = kem.keygen()
    client_random = os.urandom(wire.RANDOM_BYTES)
    client_hello_body = wire.encode_client_hello(level, client_random, client_public_key)

    sock = socket.create_connection(("127.0.0.1", port), timeout=5.0)
    try:
        sock.sendall(wire.encode_header(wire.MSG_CLIENT_HELLO, client_hello_body) + client_hello_body)

        header = _recv_exact(sock, wire.HEADER_BYTES)
        msg_type, body_len = wire.decode_header(header)
        assert msg_type == wire.MSG_SERVER_HELLO, f"expected ServerHello, got msg_type {msg_type}"
        server_hello_body = _recv_exact(sock, body_len)
        server_hello = wire.decode_server_hello(server_hello_body)

        # transcript_hash_1 = SHA256(ClientHello.body || ServerHello.body[:signed_prefix_len])
        transcript_hash_1 = hashlib.sha256(
            client_hello_body + server_hello_body[:server_hello.signed_prefix_len]).digest()

        assert server_hello.dsa_level == level
        assert server_hello.public_key == pinned_public_key, "pin mismatch"
        sign.verify(server_hello.public_key, transcript_hash_1, server_hello.signature)  # raises on failure

        shared_secret = kem.decaps(client_secret_key, server_hello.key_share)

        zero32 = bytes(crypto.HASH_BYTES)
        early_secret = crypto.hkdf_extract(zero32, zero32)
        derived_from_early = crypto.hkdf_expand_label(
            early_secret, "derived", crypto.sha256_of_empty(), crypto.HASH_BYTES)
        handshake_secret = crypto.hkdf_extract(derived_from_early, shared_secret)
        client_hs_traffic_secret = crypto.hkdf_expand_label(
            handshake_secret, "c hs traffic", transcript_hash_1, crypto.HASH_BYTES)
        server_hs_traffic_secret = crypto.hkdf_expand_label(
            handshake_secret, "s hs traffic", transcript_hash_1, crypto.HASH_BYTES)
        finished_key_client = crypto.hkdf_expand_label(
            client_hs_traffic_secret, "finished", b"", crypto.HASH_BYTES)
        finished_key_server = crypto.hkdf_expand_label(
            server_hs_traffic_secret, "finished", b"", crypto.HASH_BYTES)

        expected_finished_s = crypto.hmac_sha256(finished_key_server, transcript_hash_1)
        assert hmac_module.compare_digest(expected_finished_s, server_hello.finished), "Finished_S mismatch"

        # transcript_hash_2: through the whole ServerHello (spec SS4) - NOT
        # including ClientFinished itself.
        transcript_hash_2 = hashlib.sha256(client_hello_body + server_hello_body).digest()
        client_verify_data = crypto.hmac_sha256(finished_key_client, transcript_hash_2)
        finished_body = wire.encode_finished(client_verify_data)
        sock.sendall(wire.encode_header(wire.MSG_FINISHED, finished_body) + finished_body)
    finally:
        sock.close()


def _recv_exact(sock: socket.socket, length: int) -> bytes:
    chunks = []
    received = 0
    while received < length:
        chunk = sock.recv(length - received)
        if not chunk:
            raise ConnectionError("server closed mid-message")
        chunks.append(chunk)
        received += len(chunk)
    return b"".join(chunks)


@pytest.fixture
def running_server():
    server = HandshakeServer(host="127.0.0.1", port=0, keys=load_keys())
    assert server.start()
    try:
        yield server
    finally:
        server.stop()


@pytest.mark.parametrize("level", [0, 1, 2])
def test_handshake_completes_against_the_real_server(running_server, level):
    """One full run of docs/wp5-protocol-spec.md's three flights, per profile,
    over a real loopback socket against the real HandshakeServer - not a
    mock of it."""
    keys = load_keys()
    pinned_public_key = keys[_PROFILE_BY_LEVEL[level]]["public_key"]
    port = running_server.status().port

    _run_client_handshake(port, level, pinned_public_key)

    # Give the server's accept thread a moment to record the outcome -
    # _handle_connection() runs on that thread, not this one.
    deadline = time.time() + 2.0
    while time.time() < deadline:
        status = running_server.status()
        if status.handshakes_completed or status.handshakes_failed:
            break
        time.sleep(0.02)

    status = running_server.status()
    assert status.handshakes_failed == 0, f"server reported a failure: {status.last_error}"
    assert status.handshakes_completed == 1


def test_tampered_signature_is_rejected(running_server):
    """Spec SS9's first negative-test row, exercised against the real server:
    a bit-flipped ServerHello.signature must make the client's verify fail
    closed, never silently accept a tampered authentication."""
    level = 1
    kem = _KEM_BY_LEVEL[level]
    sign = _SIGN_BY_LEVEL[level]
    client_public_key, _client_secret_key = kem.keygen()
    client_random = os.urandom(wire.RANDOM_BYTES)
    client_hello_body = wire.encode_client_hello(level, client_random, client_public_key)

    port = running_server.status().port
    sock = socket.create_connection(("127.0.0.1", port), timeout=5.0)
    try:
        sock.sendall(wire.encode_header(wire.MSG_CLIENT_HELLO, client_hello_body) + client_hello_body)
        header = _recv_exact(sock, wire.HEADER_BYTES)
        _msg_type, body_len = wire.decode_header(header)
        server_hello_body = bytearray(_recv_exact(sock, body_len))
        server_hello = wire.decode_server_hello(bytes(server_hello_body))

        transcript_hash_1 = hashlib.sha256(
            client_hello_body + bytes(server_hello_body)[:server_hello.signed_prefix_len]).digest()
        tampered = bytearray(server_hello.signature)
        tampered[0] ^= 0x01
        with pytest.raises(Exception):
            sign.verify(server_hello.public_key, transcript_hash_1, bytes(tampered))
    finally:
        sock.close()
