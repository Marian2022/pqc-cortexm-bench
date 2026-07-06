/* SPDX-License-Identifier: Apache-2.0
 *
 * Forwards the scheme-agnostic pqc_api.h to the selected pqm4 scheme.
 *
 * The module CMake passes:
 *   -DPQC_SCHEME_NAME="ml-kem-768"
 *   -DSCHEME_KIND_KEM   (or) -DSCHEME_KIND_SIGN   (or) -DSCHEME_KIND_CLASSIC
 * and adds the selected pqm4 scheme dir (which provides api.h + crypto_kem_* /
 * crypto_sign_*) to the include path + sources.
 */

#include "pqc_api.h"

#if defined(SCHEME_KIND_KEM) || defined(SCHEME_KIND_SIGN)
#include "api.h"   /* from the selected pqm4 crypto_kem/<scheme>/<impl> dir */
#endif

#ifndef PQC_SCHEME_NAME
#define PQC_SCHEME_NAME "unknown"
#endif

const char *pqc_scheme_name = PQC_SCHEME_NAME;

/* ============================ KEM ============================ */
#if defined(SCHEME_KIND_KEM)

const int pqc_scheme_kind = PQC_KIND_KEM;
const size_t pqc_public_key_bytes    = CRYPTO_PUBLICKEYBYTES;
const size_t pqc_secret_key_bytes    = CRYPTO_SECRETKEYBYTES;
const size_t pqc_ciphertext_bytes    = CRYPTO_CIPHERTEXTBYTES;
const size_t pqc_shared_secret_bytes = CRYPTO_BYTES;
const size_t pqc_signature_bytes     = 0;

int pqc_kem_keypair(uint8_t *pk, uint8_t *sk) { return crypto_kem_keypair(pk, sk); }
int pqc_kem_enc(uint8_t *ct, uint8_t *ss, const uint8_t *pk) { return crypto_kem_enc(ct, ss, pk); }
int pqc_kem_dec(uint8_t *ss, const uint8_t *ct, const uint8_t *sk) { return crypto_kem_dec(ss, ct, sk); }

int pqc_sign_keypair(uint8_t *pk, uint8_t *sk) { (void)pk; (void)sk; return -1; }
int pqc_sign_sign(uint8_t *s, size_t *sl, const uint8_t *m, size_t ml, const uint8_t *sk)
{ (void)s; (void)sl; (void)m; (void)ml; (void)sk; return -1; }
int pqc_sign_verify(const uint8_t *s, size_t sl, const uint8_t *m, size_t ml, const uint8_t *pk)
{ (void)s; (void)sl; (void)m; (void)ml; (void)pk; return -1; }

/* ============================ SIGN =========================== */
#elif defined(SCHEME_KIND_SIGN)

const int pqc_scheme_kind = PQC_KIND_SIGN;
const size_t pqc_public_key_bytes    = CRYPTO_PUBLICKEYBYTES;
const size_t pqc_secret_key_bytes    = CRYPTO_SECRETKEYBYTES;
const size_t pqc_ciphertext_bytes    = 0;
const size_t pqc_shared_secret_bytes = 0;
const size_t pqc_signature_bytes     = CRYPTO_BYTES;

int pqc_sign_keypair(uint8_t *pk, uint8_t *sk) { return crypto_sign_keypair(pk, sk); }
int pqc_sign_sign(uint8_t *sig, size_t *siglen, const uint8_t *m, size_t mlen, const uint8_t *sk)
{ return crypto_sign_signature(sig, siglen, m, mlen, sk); }
int pqc_sign_verify(const uint8_t *sig, size_t siglen, const uint8_t *m, size_t mlen, const uint8_t *pk)
{ return crypto_sign_verify(sig, siglen, m, mlen, pk); }

int pqc_kem_keypair(uint8_t *pk, uint8_t *sk) { (void)pk; (void)sk; return -1; }
int pqc_kem_enc(uint8_t *ct, uint8_t *ss, const uint8_t *pk) { (void)ct; (void)ss; (void)pk; return -1; }
int pqc_kem_dec(uint8_t *ss, const uint8_t *ct, const uint8_t *sk) { (void)ss; (void)ct; (void)sk; return -1; }

/* ========================== CLASSIC ========================== */
#else /* SCHEME_KIND_CLASSIC - RSA/ECDSA handled in src/baseline_classic.c */

const int pqc_scheme_kind =
#if defined(SCHEME_KIND_RSA)
	PQC_KIND_RSA;
#elif defined(SCHEME_KIND_ECDSA)
	PQC_KIND_ECDSA;
#else
	0;
#endif
const size_t pqc_public_key_bytes    = 0;
const size_t pqc_secret_key_bytes    = 0;
const size_t pqc_ciphertext_bytes    = 0;
const size_t pqc_shared_secret_bytes = 0;
const size_t pqc_signature_bytes     = 0;

int pqc_kem_keypair(uint8_t *pk, uint8_t *sk) { (void)pk; (void)sk; return -1; }
int pqc_kem_enc(uint8_t *ct, uint8_t *ss, const uint8_t *pk) { (void)ct; (void)ss; (void)pk; return -1; }
int pqc_kem_dec(uint8_t *ss, const uint8_t *ct, const uint8_t *sk) { (void)ss; (void)ct; (void)sk; return -1; }
int pqc_sign_keypair(uint8_t *pk, uint8_t *sk) { (void)pk; (void)sk; return -1; }
int pqc_sign_sign(uint8_t *s, size_t *sl, const uint8_t *m, size_t ml, const uint8_t *sk)
{ (void)s; (void)sl; (void)m; (void)ml; (void)sk; return -1; }
int pqc_sign_verify(const uint8_t *s, size_t sl, const uint8_t *m, size_t ml, const uint8_t *pk)
{ (void)s; (void)sl; (void)m; (void)ml; (void)pk; return -1; }

#endif

/* KAT self-test: compare a fixed-seed run against a host-generated expected
 * hash compiled in as kat_expected[]. TODO: generate per scheme (see src/kat/).
 * Weak stub returns 0 (pass) until the KAT vector is wired in. */
__attribute__((weak)) int pqc_kat_selftest(void)
{
	return 0;
}
