# WP5 protocol specification - the PQC secure channel

Settles Decision D4 in writing (WBS T5.2.1-T5.2.7) before any handshake code is
written. This is the contract T5.3 (device) and T5.4 (host server) both
implement; a wire-format or key-schedule change belongs here first.

Status: handshake (SS2-SS5) implemented on both ends and run on hardware
2026-10-28 (WBS M7): board client `src/handshake.c` with `src/handshake_wire.c`
and `src/handshake_crypto.c`; host server `host/pqbench/handshake_server.py`
with `handshake_wire.py` / `handshake_crypto.py`. NOT implemented yet: the
record layer (SS6, T5.3.3), the classical profile (SS7, T5.3.7) and most of
the SS9 negative tests (T5.4.5).

## 1. Scope and non-goals (D4)

Decision D4 (option C, WBS "Open decisions"): a minimal handshake whose SHAPE
mirrors TLS 1.3 - the same flights, a growing transcript hash, an HKDF key
schedule, an AEAD record layer - without claiming standards compliance or
interoperability with a real TLS stack. This keeps pqm4 as the crypto core
(a full PQC-enabled TLS library would displace the optimized Cortex-M
assembly O1-O3 rest on) while producing numbers that read as "what TLS 1.3
with ML-KEM/ML-DSA costs on this class of device".

Explicitly out of scope: 0-RTT/PSK resumption, session renegotiation,
certificate chains (D6: raw public keys, see SS5), cipher/version negotiation
beyond the one static profile a build selects, and any claim of a security
proof. SS8 states the caveats a reader must see before trusting a number.

Transport is TCP (D5): it removes datagram fragmentation from the variables
while the protocol is being debugged. UDP/DTLS is extrapolation (WBS T5.6.5),
not part of this spec.

## 2. Roles and static parameters

Matches the existing transport bench (`src/net_bench.c`, `host/pqbench/server.py`):
the board is always the TCP client and the handshake initiator; the PC is
the server. One handshake run is parameterized by a fixed, build/config-time
profile - there is no runtime cipher negotiation, only an informational
echo the peer can use to detect a mismatched build (SS8 notes this is not a
security mechanism):

| Parameter | PQC profile | Classical profile (SS6) |
|---|---|---|
| KEM | ML-KEM-512 / 768 / 1024 (pick one per run) | ECDH P-256 |
| Signature | ML-DSA-44 / 65 / 87 (matched security level) | ECDSA P-256 |
| Transcript hash | SHA-256 | SHA-256 |
| HKDF hash | SHA-256 | SHA-256 |
| AEAD | AES-256-GCM | AES-256-GCM |
| Server static key | pre-provisioned raw ML-DSA public key (D6) | pre-provisioned raw ECDSA P-256 public key |

The server's signing key is long-term and pre-provisioned out of band (a
build-time constant on the host, matched by a pinned public key compiled
into the board image) - there is no certificate, no CA and no revocation.
Authentication is one-directional: the server authenticates to the board,
mirroring plain server-authenticated TLS. Client authentication is not part
of this spec; it would be a separate, explicitly measured increment.

## 3. Message flights and wire format (T5.2.2)

Three flights, carried as whole TCP messages (handled like any other
multi-segment payload - WBS T5.3.5 - since a flight can exceed one MTU):

```
Board (client)                           Host (server)
---------------                          --------------
ClientHello -------------------------->
                                          (generate ephemeral KEM keypair
                                           is NOT needed server-side: the
                                           CLIENT's ek arrived in ClientHello)
                                          Encap(ek_C) -> (ct, ss)
                             <-------------------------- ServerHello
Decap(dk_C, ct) -> ss
verify sig_S, check Finished_S
ClientFinished ------------------------>
                                          check Finished_C
[ application data, both directions, under the record layer (SS6) ]
```

Every handshake message shares one header, patterned on TLS's own
length-prefixed records so a partial read always knows how much more to
wait for:

| Field | Size | Meaning |
|---|---|---|
| `msg_type` | 1 B | 1=ClientHello, 2=ServerHello, 3=Finished (direction implied by who sends) |
| `length` | 3 B, big-endian | byte length of `body` that follows (u24, TLS-style) |
| `body` | `length` B | message-specific, below |

### ClientHello body

| Field | Size | Meaning |
|---|---|---|
| `protocol_version` | 2 B | spec version, `0x0001` for this document |
| `client_random` | 32 B | fresh CSPRNG nonce, feeds the transcript and rules out a replayed transcript hash |
| `kem_level` | 1 B | 0=ML-KEM-512, 1=ML-KEM-768, 2=ML-KEM-1024 |
| `ek_len` | 2 B | length of `ek` |
| `ek` | `ek_len` B | the board's freshly generated ML-KEM encapsulation key (fresh per connection: this is what gives the board forward secrecy) |

### ServerHello body

| Field | Size | Meaning |
|---|---|---|
| `server_random` | 32 B | fresh CSPRNG nonce |
| `ct_len` | 2 B | length of `ct` |
| `ct` | `ct_len` B | `Encap(ek_C)` ciphertext |
| `dsa_level` | 1 B | 0=ML-DSA-44, 1=ML-DSA-65, 2=ML-DSA-87 (must match the security level implied by `kem_level`, SS8) |
| `pk_len` | 2 B | length of `pk_S` |
| `pk_S` | `pk_len` B | the server's raw ML-DSA public key (D6) - sent so the board can check it against its pinned copy, not trusted on its own |
| `sig_len` | 2 B | length of `sig_S` |
| `sig_S` | `sig_len` B | `ML-DSA.Sign(sk_S, transcript_hash_1)`, SS4 |
| `finished_S` | 32 B | `HMAC-SHA256(finished_key_S, transcript_hash_1)`, SS4 |

`transcript_hash_1` = `SHA-256(ClientHello.body || ServerHello.body_up_to_and_including_pk_S)`
- i.e. everything in ServerHello up to but not including `sig_S` and
`finished_S` themselves, matching TLS 1.3's own transcript convention.

### Finished body (both directions, `msg_type=3`)

| Field | Size | Meaning |
|---|---|---|
| `verify_data` | 32 B | `HMAC-SHA256(finished_key_X, transcript_hash_at_that_point)` |

The board's `ClientFinished.verify_data` is checked by the server against
its own computation; a mismatch aborts the connection (SS7).

## 4. Key schedule (T5.2.3)

HKDF-SHA256, same shape as TLS 1.3's key schedule (RFC 8446 SS7.1), with the
PSK/0-RTT branch removed since there is no resumption:

```
shared_secret           = ss from SS3 (KEM Encap/Decap agree on this)
early_secret             = HKDF-Extract(salt=0x00..00, ikm=0x00..00)
handshake_secret         = HKDF-Extract(salt=Derive-Secret(early_secret, "derived", ""),
                                         ikm=shared_secret)
client_hs_traffic_secret = Derive-Secret(handshake_secret, "c hs traffic", transcript_hash_1)
server_hs_traffic_secret = Derive-Secret(handshake_secret, "s hs traffic", transcript_hash_1)
finished_key_X           = HKDF-Expand-Label(X_hs_traffic_secret, "finished", "", 32)

master_secret             = HKDF-Extract(salt=Derive-Secret(handshake_secret, "derived", ""),
                                          ikm=0x00..00)
client_ap_traffic_secret  = Derive-Secret(master_secret, "c ap traffic", transcript_hash_2)
server_ap_traffic_secret  = Derive-Secret(master_secret, "s ap traffic", transcript_hash_2)

record_key_X = HKDF-Expand-Label(X_ap_traffic_secret, "key", "", 32)   # AES-256-GCM key
record_iv_X  = HKDF-Expand-Label(X_ap_traffic_secret, "iv",  "", 12)   # GCM static IV
```

`transcript_hash_2` extends `transcript_hash_1` with `ServerHello.sig_S` and
`ServerHello.finished_S` only - NOT `ClientFinished.verify_data`, which would
be circular (`ClientFinished.verify_data` is itself computed over
`transcript_hash_2`, using `finished_key_C`; `finished_S` and `verify_data`
are the two Finished MACs over the SAME transcript point, one per direction,
exactly as in RFC 8446). `Derive-Secret` and `HKDF-Expand-Label` are RFC
8446's own definitions (an HKDF-Expand over a length-prefixed, ASCII-labeled
info string); re-used verbatim rather than reinvented, since the point of
mirroring TLS 1.3's shape is that the resulting numbers mean the same thing a
real implementation's would. Concretely, `HkdfLabel` is the same
length-prefixed struct RFC 8446 SS7.1 defines (`u16 output_length || opaque
label<7..255> || opaque context<0..255>`), with one deliberate byte-level
difference: the label is prefixed `"pqcb "` instead of `"tls13 "`, so a
captured transcript can never be mistaken for a real TLS 1.3 one even though
the derivation mechanics are identical.

## 5. Authentication (T5.2.4)

The server proves possession of the long-term ML-DSA signing key by signing
`transcript_hash_1` (SS3) and sending the signature in `ServerHello.sig_S`.
The board:

1. Compares the received `pk_S` byte-for-byte against its pinned copy
   (compiled into the image). A mismatch aborts before `verify` is even
   called - pinning, not certificate validation, is the trust anchor (D6).
2. Verifies `sig_S` over `transcript_hash_1` with `pk_S`. A failed
   verification aborts the connection (negative test, SS7/T5.4.5).
3. Only after both pass does it compute and check `finished_S`, then send
   `ClientFinished`.

This binds the KEM exchange to the signature: `transcript_hash_1` already
contains `ek_C` and `ct`, so a signature over it authenticates the specific
key exchange that produced `shared_secret`, not just "the server said
hello" - the same binding TLS 1.3's CertificateVerify provides.

## 6. Record layer (T5.2.5)

AES-256-GCM, one independent key/IV pair per direction (SS4), a TLS
1.3-style per-record header and a strictly monotonic 64-bit sequence number
per direction that is never sent on the wire (both ends derive it from
message order):

| Field | Size | Meaning |
|---|---|---|
| `content_type` | 1 B | 23=application_data (the only type after the handshake) |
| `length` | 2 B, big-endian | length of the ciphertext that follows, tag included |
| `ciphertext` | `length` B | AES-256-GCM(`record_key_X`, nonce, plaintext), 16-byte tag appended |

Nonce construction (RFC 8446 SS5.3): `nonce = record_iv_X XOR
left_pad_8B(sequence_number)`. The sequence number starts at 0 for the first
application record in each direction and increments by one per record; it is
never reset, so key+nonce is never reused within a connection (SS8 - a new
connection gets fresh randoms and therefore a fresh `shared_secret`, so reuse
across connections is not a concern either). A record whose AEAD tag fails
to verify is dropped and the connection is aborted, not retried (SS7).
`STM32 CRYP` hardware AES-GCM is the intended accelerator (WBS T5.3.3); the
spec itself does not depend on it - a software fallback produces the same
bytes on the wire.

## 7. Classical counterpart (T5.2.6)

Same three flights, same header format, same key schedule and record layer -
only SS3's `kem_level`/`ek`/`ct` and SS5's `dsa_level`/`sig_S` fields change
meaning, so the wire format is shared and a byte-for-byte flight-size
comparison (WBS T5.5.2) is a comparison of payload sizes alone, not of two
different protocols:

| Field | PQC meaning | Classical meaning |
|---|---|---|
| `ClientHello.ek` | ML-KEM encapsulation key | board's ephemeral P-256 public point |
| `ServerHello.ct` | ML-KEM ciphertext | server's ephemeral P-256 public point |
| shared_secret | `Decap(dk_C, ct)` | ECDH(board_priv, server_pub) x-coordinate |
| `ServerHello.pk_S` / `sig_S` | raw ML-DSA public key / signature | raw ECDSA P-256 public key / signature (or RSA-2048, WBS T5.3.7) |

`kem_level`/`dsa_level` still select among the three security levels for the
PQC profile; for the classical profile they are fixed (P-256 has one level)
and present only so both profiles parse with the same code path.

## 8. Security caveats (T5.2.7)

State these plainly wherever a number from this channel is reported - they
are what keeps the measurement honest about what it is a measurement of:

- **No negotiation, only an echo.** `kem_level`/`dsa_level` select a profile
  the build already fixed; nothing here resists a MITM that forces a weaker
  level, because there is no cryptographic binding of the choice beyond
  what SS5's signature already covers after the fact. This is a benchmark
  knob, not a downgrade defense.
- **No resumption.** Every connection runs the full handshake; there is no
  0-RTT/PSK mode and therefore nothing to say about its cost.
- **No forward secrecy for the server's identity key** - compromising the
  long-term ML-DSA/ECDSA key lets an attacker impersonate the server in
  future handshakes (standard property of signature-authenticated TLS, not
  a defect specific to this spec), though past `shared_secret`s stay safe
  because the board's KEM keypair is fresh every connection (SS3).
- **Raw public keys, not certificates (D6).** Trust is pinning, with no
  chain, no expiry and no revocation. Certificate handling is explicitly
  deferred as a separate, measured increment.
- **Not interoperable** with any real TLS implementation and **not
  formally analyzed** (no Tamarin/ProVerif model, no third-party review).
  It is a research instrument sized to measure protocol-level PQC cost on
  this class of device, not a specification anyone should deploy.
- **Replay is connection-scoped.** Record sequence numbers prevent replay
  within a connection (SS6); nothing prevents a captured ClientHello from
  being replayed at a server that has not kept state across connections,
  but since the server never commits to anything before Encap, a replayed
  ClientHello only yields the attacker a connection to themselves, not the
  board's traffic.

## 9. Negative tests this spec implies (feeds WBS T5.4.5)

Each row is something the server or board must reject, and MUST fail
closed (connection aborted, no partial application data processed):

| Tampered field | Where it is caught | Expected behaviour |
|---|---|---|
| `ServerHello.sig_S` (flip a bit) | board, SS5 step 2 | signature verify fails, abort before `ClientFinished` |
| `ServerHello.pk_S` (not the pinned key) | board, SS5 step 1 | pin mismatch, abort before verify is even called |
| `ServerHello.ct` (flip a bit) | board, implicitly | `Decap` still returns *some* key (ML-KEM's implicit rejection never errors) with the wrong value; `finished_S` then fails to match - abort |
| `ClientFinished.verify_data` (flip a bit) | server | HMAC mismatch, abort, no application traffic key installed |
| Truncated flight (connection closed mid-message) | both, SS3 framing | `length` bytes never fully arrive; reassembly times out or the socket closes - abort, not a wait forever |
| Replayed application record (resend a previous ciphertext) | both, SS6 | sequence number/nonce reuse is detected by the AEAD position, or the record simply decrypts under the wrong expected nonce and the tag fails - abort |

## 10. Implementation choices and open items

Settled by the implementation:

- Buffer sizing for the largest flight (`ServerHello` with an ML-KEM-1024
  `ct` and ML-DSA-87 `pk_S`/`sig_S`, 8858 B of body) comes from the pqm4
  registry's `PQC_REG_MAX_*` constants (T5.3.4); multi-segment flights are
  read with a header-then-body exact-receive loop (T5.3.5).
- The host server's independent PQC implementation is `pqcrypto`
  (Rust-backed FIPS 203/204), not liboqs; it speaks this wire format
  unchanged (T5.4.2).

Still open:

- Deterministic RNG mode for reproducible transcripts (T5.4.3), reusing the
  scripted-RNG approach already proven in the `kat` image.
- The record layer (SS6), the classical profile (SS7) and the remaining SS9
  negative tests.
