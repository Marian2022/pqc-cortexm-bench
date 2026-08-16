/* SPDX-License-Identifier: Apache-2.0
 *
 * On-device OFFICIAL NIST KAT for ML-KEM-768 (FIPS 203), built entirely by
 * Zephyr - no host toolchain, no edits to pqm4.
 *
 * It doubles as a teaching aid: with CONFIG_PQM4_GLUE_NISTKAT the UART prints
 * an annotated walkthrough of KeyGen / Encaps / Decaps - the inputs, outputs,
 * their standardized byte layout and sizes, the shared-secret agreement, and
 * ML-KEM's implicit-rejection behaviour - while byte-comparing every output
 * against NIST's expected answers (nistkat_mlkem768.h, from usnistgov/ACVP-Server).
 *
 * How the fixed inputs get in: ML-KEM's keypair() draws exactly d||z (64 B) and
 * enc() draws exactly m (32 B) via randombytes(); randombytes_nistkat.c feeds
 * the ACVP seeds, so pqm4's crypto_kem_* reproduces NIST's ek/dk/c/K.
 */

#include <string.h>

#include <zephyr/sys/printk.h>

#include "pqc_api.h"
#include "api.h"                /* CRYPTO_* sizes + crypto_kem_* (scheme dir) */
#include "nistkat_mlkem768.h"   /* generated ACVP known-answer vectors */

void nistkat_feed_set(const uint8_t *buf, size_t len); /* randombytes_nistkat.c */

/* Only the first SHOW bytes of big buffers are dumped (a 2400 B dk as hex would
 * flood the console); 32-byte values are shown in full. */
#define SHOW 32

static uint8_t pk[CRYPTO_PUBLICKEYBYTES];
static uint8_t sk[CRYPTO_SECRETKEYBYTES];
static uint8_t ct[CRYPTO_CIPHERTEXTBYTES];
static uint8_t ss[CRYPTO_BYTES];
static uint8_t dz[64];

/* Print up to SHOW bytes of `buf` as hex, plus the total length. */
static void dump(const char *label, const uint8_t *buf, size_t len)
{
	static const char lut[] = "0123456789abcdef";
	char hex[2 * SHOW + 1];
	size_t n = (len < SHOW) ? len : SHOW;

	for (size_t i = 0; i < n; i++) {
		hex[2 * i]     = lut[buf[i] >> 4];
		hex[2 * i + 1] = lut[buf[i] & 0x0f];
	}
	hex[2 * n] = '\0';
	printk("    %-24s = %s%s (%u bytes)\n", label, hex,
	       (len > SHOW) ? "..." : "", (unsigned)len);
}

/* Byte-compare against the NIST answer and print the verdict. */
static int match(const uint8_t *got, const uint8_t *want, size_t n)
{
	int ok = (memcmp(got, want, n) == 0);

	printk("    vs NIST expected        : %s\n", ok ? "OK" : "MISMATCH");
	return ok ? 0 : 1;
}

int pqc_nistkat_selftest(void)
{
	int fails = 0;

	printk("\n===== ML-KEM-768 (FIPS 203) walkthrough via NIST known-answer test =====\n");
	printk("ML-KEM is a key-encapsulation mechanism: two parties end up sharing the\n");
	printk("same 32-byte secret K. Bob publishes ek; Alice encapsulates to (c, K);\n");
	printk("Bob decapsulates c with dk to recover K. All inputs below are FIXED\n");
	printk("NIST ACVP vectors, so every output is checked against the standard.\n");
	printk("Params: k=3, n=256, q=3329 | sizes: ek=%u dk=%u ct=%u ss=%u (bytes)\n",
	       (unsigned)CRYPTO_PUBLICKEYBYTES, (unsigned)CRYPTO_SECRETKEYBYTES,
	       (unsigned)CRYPTO_CIPHERTEXTBYTES, (unsigned)CRYPTO_BYTES);

	/* ---------------- [1] KeyGen(d, z) -> (ek, dk) ---------------- */
	printk("\n[1] KeyGen(d,z) -> (ek,dk)   [Bob; randomness fed as d||z]\n");
	memcpy(dz, KAT_KG_D, sizeof(KAT_KG_D));
	memcpy(dz + sizeof(KAT_KG_D), KAT_KG_Z, sizeof(KAT_KG_Z));
	nistkat_feed_set(dz, sizeof(dz));
	if (crypto_kem_keypair(pk, sk) != 0) {
		printk("    crypto_kem_keypair FAILED\n");
		return -1;
	}
	dump("d  (KeyGen seed)", KAT_KG_D, sizeof(KAT_KG_D));
	dump("z  (implicit-reject secret)", KAT_KG_Z, sizeof(KAT_KG_Z));
	printk("  -> ek = t_hat(1152) || rho(32)   [the public 'encapsulation key']\n");
	dump("ek (public key)", pk, CRYPTO_PUBLICKEYBYTES);
	fails += match(pk, KAT_KG_EK, CRYPTO_PUBLICKEYBYTES);
	printk("  -> dk = dkPKE(1152) || ek(1184) || H(ek)(32) || z(32)   [secret]\n");
	dump("dk (secret key)", sk, CRYPTO_SECRETKEYBYTES);
	fails += match(sk, KAT_KG_DK, CRYPTO_SECRETKEYBYTES);

	/* ---------------- [2] Encaps(ek, m) -> (c, K) ---------------- */
	printk("\n[2] Encaps(ek,m) -> (c,K)   [Alice, using Bob's ek; randomness = m]\n");
	nistkat_feed_set(KAT_EN_M, sizeof(KAT_EN_M));
	if (crypto_kem_enc(ct, ss, KAT_EN_EK) != 0) {
		printk("    crypto_kem_enc FAILED\n");
		return -2;
	}
	dump("m  (message / coins)", KAT_EN_M, sizeof(KAT_EN_M));
	printk("  -> c : the ciphertext Alice sends to Bob (encrypts m under ek)\n");
	dump("c  (ciphertext)", ct, CRYPTO_CIPHERTEXTBYTES);
	fails += match(ct, KAT_EN_C, CRYPTO_CIPHERTEXTBYTES);
	printk("  -> K : Alice's shared secret, derived from m and c\n");
	dump("K  (shared secret, Alice)", ss, CRYPTO_BYTES);
	fails += match(ss, KAT_EN_K, CRYPTO_BYTES);

	/* ---------------- [3] Decaps(dk, c) -> K' ---------------- */
	printk("\n[3] Decaps(dk,c) -> K'   [Bob recovers the secret from c using dk]\n");
	if (crypto_kem_dec(ss, KAT_EN_C, KAT_EN_DK) != 0) {
		printk("    crypto_kem_dec FAILED\n");
		return -3;
	}
	dump("K' (shared secret, Bob)", ss, CRYPTO_BYTES);
	printk("    K' == K (Alice)?        : %s\n",
	       (memcmp(ss, KAT_EN_K, CRYPTO_BYTES) == 0) ?
	       "YES - both sides now share the same 32-byte secret" : "NO");
	fails += match(ss, KAT_EN_K, CRYPTO_BYTES);

	/* -------- [4] Implicit rejection (why ML-KEM is CCA-secure) -------- */
	printk("\n[4] Implicit rejection: flip one bit of c, then decapsulate again\n");
	{
		static uint8_t bad_c[CRYPTO_CIPHERTEXTBYTES];
		static uint8_t bad_k[CRYPTO_BYTES];

		memcpy(bad_c, KAT_EN_C, CRYPTO_CIPHERTEXTBYTES);
		bad_c[0] ^= 0x01;
		crypto_kem_dec(bad_k, bad_c, KAT_EN_DK);
		dump("K_reject (from tampered c)", bad_k, CRYPTO_BYTES);
		printk("    differs from valid K?   : %s\n",
		       (memcmp(bad_k, KAT_EN_K, CRYPTO_BYTES) != 0) ? "YES" : "NO");
		printk("    Note: Decaps never errors - a bad c yields a pseudo-random\n");
		printk("    secret (derived from z), so an attacker learns nothing.\n");
	}

	printk("\n===== NISTKAT %s (ml-kem-768): %d field(s) mismatched =====\n",
	       (fails == 0) ? "PASS" : "FAIL", fails);
	return fails;
}
