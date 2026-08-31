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

#include <string.h>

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
#elif defined(SCHEME_KIND_LEDS)
	PQC_KIND_LEDS;
#elif defined(SCHEME_KIND_ALL)
	PQC_KIND_ALL;
#elif defined(SCHEME_KIND_WOLF)
	PQC_KIND_WOLF;
#elif defined(SCHEME_KIND_NET)
	PQC_KIND_NET;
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

/* ===================== functional round-trip self-test ===================== */
/* Phase A: proves the imported pqm4 scheme actually works, using the real
 * CSPRNG (no determinism needed). Buffers are static (.bss) to keep the big
 * ML-DSA keys off the stack. Returns 0 on pass, nonzero = failing step. */
int pqc_selftest(void)
{
#if defined(SCHEME_KIND_KEM)
	static uint8_t pk[CRYPTO_PUBLICKEYBYTES];
	static uint8_t sk[CRYPTO_SECRETKEYBYTES];
	static uint8_t ct[CRYPTO_CIPHERTEXTBYTES];
	static uint8_t ss_a[CRYPTO_BYTES];
	static uint8_t ss_b[CRYPTO_BYTES];

	if (crypto_kem_keypair(pk, sk) != 0) return 1;
	if (crypto_kem_enc(ct, ss_a, pk) != 0) return 2;
	if (crypto_kem_dec(ss_b, ct, sk) != 0) return 3;
	if (memcmp(ss_a, ss_b, CRYPTO_BYTES) != 0) return 4;  /* secrets must agree */
	return 0;

#elif defined(SCHEME_KIND_SIGN)
	static uint8_t pk[CRYPTO_PUBLICKEYBYTES];
	static uint8_t sk[CRYPTO_SECRETKEYBYTES];
	static uint8_t sig[CRYPTO_BYTES];
	static const uint8_t m[] = "pqm4_glue round-trip self-test";
	size_t siglen = 0;

	if (crypto_sign_keypair(pk, sk) != 0) return 1;
	if (crypto_sign_signature(sig, &siglen, m, sizeof(m), sk) != 0) return 2;
	if (siglen == 0 || siglen > CRYPTO_BYTES) return 3;
	if (crypto_sign_verify(sig, siglen, m, sizeof(m), pk) != 0) return 4;  /* accept */
	sig[0] ^= 0x01;                                                        /* tamper */
	if (crypto_sign_verify(sig, siglen, m, sizeof(m), pk) == 0) return 5;  /* reject */
	return 0;

#else
	return 0;   /* classic (RSA/ECDSA) validated in src/baseline_classic.c */
#endif
}

/* ============================ KAT self-test =============================== */
/* Phase B: with CONFIG_PQM4_GLUE_KAT the deterministic PRNG (randombytes_kat.c,
 * a verbatim copy of pqm4 testvectors' 'surf' generator) makes a fixed-seed run
 * reproducible. We replay pqm4's OWN testvectors sequence, hash the exact byte
 * stream it emits with SHAKE256, and print a 32-byte digest. That digest must
 * equal the one derived from `testvectors-host` on the PC (see src/kat/README.md).
 * Runs as the FIRST and ONLY RNG consumer in a KAT image (main.c skips the
 * round-trip and benching) so the PRNG stream stays aligned with the host. */
#if defined(CONFIG_PQM4_GLUE_KAT) && (defined(SCHEME_KIND_KEM) || defined(SCHEME_KIND_SIGN))

#include <zephyr/sys/printk.h>
#include "fips202.h"   /* shake256 incremental API - from pqm4/mupq/common */

int randombytes(uint8_t *x, size_t xlen);   /* provided by randombytes_kat.c */

static void kat_emit_digest(const uint8_t digest[32])
{
	char hex[65];
	static const char lut[] = "0123456789abcdef";

	for (int i = 0; i < 32; i++) {
		hex[2 * i]     = lut[digest[i] >> 4];
		hex[2 * i + 1] = lut[digest[i] & 0x0f];
	}
	hex[64] = '\0';
	printk("KAT digest %s = %s\n", pqc_scheme_name, hex);
	printk("KAT: compare this against testvectors-host (see src/kat/README.md)\n");
}

#if defined(SCHEME_KIND_KEM)
/* Mirrors mupq/crypto_kem/testvectors.c: NTESTS=2 iterations, absorbing
 * pk || sk || ct || key_b || key_a per iteration, in that order. */
#define KAT_KEM_NTESTS 2
static int kat_run(uint8_t digest[32])
{
	static uint8_t pk[CRYPTO_PUBLICKEYBYTES];
	static uint8_t sk[CRYPTO_SECRETKEYBYTES];
	static uint8_t ct[CRYPTO_CIPHERTEXTBYTES];
	static uint8_t key_b[CRYPTO_BYTES];
	static uint8_t key_a[CRYPTO_BYTES];
	shake256incctx h;

	shake256_inc_init(&h);
	for (int i = 0; i < KAT_KEM_NTESTS; i++) {
		if (crypto_kem_keypair(pk, sk) != 0) return -1;
		shake256_inc_absorb(&h, pk, CRYPTO_PUBLICKEYBYTES);
		shake256_inc_absorb(&h, sk, CRYPTO_SECRETKEYBYTES);
		if (crypto_kem_enc(ct, key_b, pk) != 0) return -2;
		shake256_inc_absorb(&h, ct, CRYPTO_CIPHERTEXTBYTES);
		shake256_inc_absorb(&h, key_b, CRYPTO_BYTES);
		if (crypto_kem_dec(key_a, ct, sk) != 0) return -3;
		shake256_inc_absorb(&h, key_a, CRYPTO_BYTES);
		if (memcmp(key_a, key_b, CRYPTO_BYTES) != 0) return -4;
	}
	shake256_inc_finalize(&h);
	shake256_inc_squeeze(digest, 32, &h);
	return 0;
}

#else /* SCHEME_KIND_SIGN */
/* Mirrors mupq/crypto_sign/testvectors.c: message length i doubles 0,1,2,...,1024
 * (< MAXMLEN), attached crypto_sign/crypto_sign_open, absorbing pk || sk || sm.
 * randombytes(mi, i) BEFORE keypair each iter keeps the PRNG stream aligned. */
#define KAT_SIGN_MAXMLEN 2048
static int kat_run(uint8_t digest[32])
{
	static uint8_t pk[CRYPTO_PUBLICKEYBYTES];
	static uint8_t sk[CRYPTO_SECRETKEYBYTES];
	static uint8_t sm[CRYPTO_BYTES + KAT_SIGN_MAXMLEN];
	static uint8_t mi[KAT_SIGN_MAXMLEN];
	size_t smlen = 0, mlen = 0;
	shake256incctx h;

	shake256_inc_init(&h);
	for (size_t i = 0; i < KAT_SIGN_MAXMLEN; i = (i == 0) ? 1 : (i << 1)) {
		randombytes(mi, i);
		if (crypto_sign_keypair(pk, sk) != 0) return -1;
		shake256_inc_absorb(&h, pk, CRYPTO_PUBLICKEYBYTES);
		shake256_inc_absorb(&h, sk, CRYPTO_SECRETKEYBYTES);
		if (crypto_sign(sm, &smlen, mi, i, sk) != 0) return -2;
		shake256_inc_absorb(&h, sm, smlen);
		if (crypto_sign_open(sm, &mlen, sm, smlen, pk) != 0) return -3;  /* verify */
	}
	shake256_inc_finalize(&h);
	shake256_inc_squeeze(digest, 32, &h);
	return 0;
}
#endif

int pqc_kat_selftest(void)
{
	uint8_t digest[32];
	int rc = kat_run(digest);

	if (rc != 0) {
		printk("KAT run error rc=%d (%s)\n", rc, pqc_scheme_name);
		return rc;
	}
	kat_emit_digest(digest);
	return 0;   /* capture mode: correctness is confirmed by matching the host digest */
}

#else /* not a KAT build, or a classic scheme */
__attribute__((weak)) int pqc_kat_selftest(void)
{
	return 0;
}
#endif

/* Strong pqc_nistkat_selftest() lives in nistkat.c (CONFIG_PQM4_GLUE_NISTKAT,
 * ml-kem-768 only). This weak fallback keeps every other image linking. */
__attribute__((weak)) int pqc_nistkat_selftest(void)
{
	return 0;
}
