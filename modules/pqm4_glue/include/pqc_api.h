/* SPDX-License-Identifier: Apache-2.0
 *
 * Stable, scheme-agnostic API that the app (src/main.c) benches against.
 * pqc_glue.c forwards these to the selected pqm4 scheme's crypto_kem_* /
 * crypto_sign_* symbols. One scheme is compiled per firmware image.
 */
#ifndef COMPARE_PQC_PQC_API_H_
#define COMPARE_PQC_PQC_API_H_

#include <stddef.h>
#include <stdint.h>

/* Scheme kind - matches PQC_KIND_* used in switch dispatch. */
#define PQC_KIND_KEM   1
#define PQC_KIND_SIGN  2
#define PQC_KIND_RSA   3
#define PQC_KIND_ECDSA 4
#define PQC_KIND_LEDS  5   /* board bring-up: LED light play, no crypto */
#define PQC_KIND_ALL   6   /* every PQC scheme in one image (SCHEME=all),
                            * selected at run time through pqc_registry.h */
#define PQC_KIND_WOLF  7   /* wolfSSL/wolfCrypt image (SCHEME=wolf-*): the
                            * second crypto provider, for the production-stack
                            * comparison and the TLS work. No pqm4 sources. */
#define PQC_KIND_NET   8   /* transport bring-up (SCHEME=net-test): Ethernet
                            * and bare TCP round-trip cost, no crypto. */

/*
 * Upper bounds for statically-sized app buffers, so main.c doesn't need the
 * per-scheme api.h. Sized to the largest selected primitive (ML-DSA-87 /
 * ML-KEM-1024). Adjust if you add larger schemes.
 */
#define PQC_MAX_PUBLICKEYBYTES    2592   /* ml-dsa-87 pk */
#define PQC_MAX_SECRETKEYBYTES    4896   /* ml-dsa-87 sk */
#define PQC_MAX_CIPHERTEXTBYTES   1568   /* ml-kem-1024 ct */
#define PQC_MAX_SHAREDSECRETBYTES 32
#define PQC_MAX_SIGNATUREBYTES    4627   /* ml-dsa-87 sig */

/* Selected-scheme metadata (defined in pqc_glue.c). */
extern const char *pqc_scheme_name;   /* e.g. "ml-kem-768" */
extern const int pqc_scheme_kind;     /* PQC_KIND_*         */

/* Actual byte lengths of the selected primitive. */
extern const size_t pqc_public_key_bytes;
extern const size_t pqc_secret_key_bytes;
extern const size_t pqc_ciphertext_bytes;    /* KEM  */
extern const size_t pqc_shared_secret_bytes; /* KEM  */
extern const size_t pqc_signature_bytes;     /* SIGN */

/* KEM ops (no-op stubs when a SIGN scheme is compiled). */
int pqc_kem_keypair(uint8_t *pk, uint8_t *sk);
int pqc_kem_enc(uint8_t *ct, uint8_t *ss, const uint8_t *pk);
int pqc_kem_dec(uint8_t *ss, const uint8_t *ct, const uint8_t *sk);

/* SIGN ops (no-op stubs when a KEM scheme is compiled). */
int pqc_sign_keypair(uint8_t *pk, uint8_t *sk);
int pqc_sign_sign(uint8_t *sig, size_t *siglen, const uint8_t *m, size_t mlen,
		  const uint8_t *sk);
int pqc_sign_verify(const uint8_t *sig, size_t siglen, const uint8_t *m,
		    size_t mlen, const uint8_t *pk);

/* Functional round-trip self-test (Phase A), no deterministic RNG required.
 * KEM: keypair -> enc -> dec, shared secrets must match.
 * SIGN: keypair -> sign -> verify(accept), then tamper -> verify(reject).
 * Returns 0 on pass, or a nonzero code identifying the failing step. */
int pqc_selftest(void);

/* On-device KAT self-test vs the host-generated expected vector (Phase B,
 * requires CONFIG_PQM4_GLUE_KAT). 0 = pass. Weak stub returns 0 until wired. */
int pqc_kat_selftest(void);

/* On-device OFFICIAL NIST KAT: feeds the ACVP d||z / m seeds through our
 * randombytes and byte-compares crypto_kem_* output against NIST's expected
 * ek/dk/c/K (requires CONFIG_PQM4_GLUE_NISTKAT, ml-kem-768). Returns the number
 * of mismatched fields (0 = PASS); negative on a call failure. Weak stub -> 0. */
int pqc_nistkat_selftest(void);

#endif /* COMPARE_PQC_PQC_API_H_ */
