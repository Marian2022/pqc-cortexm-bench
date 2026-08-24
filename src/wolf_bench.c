/* SPDX-License-Identifier: Apache-2.0
 *
 * wolfCrypt ML-KEM / ML-DSA benchmark (SCHEME=wolf-all).
 *
 * The second crypto provider, measured through the SAME bench_run() harness,
 * on the same board, at the same clock, emitting the same CSV schema as the
 * pqm4 images. That is the point: host/analyze.py can put wolfCrypt and pqm4
 * rows side by side without any special-casing.
 *
 * Expect an asymmetry. wolfSSL ships thumb2-mlkem-asm.S and thumb2-sha3-asm.S
 * (Cortex-M assembly for ML-KEM and Keccak) but has no ML-DSA assembly for
 * this architecture, whereas pqm4 has hand-optimized assembly for both. So
 * wolfCrypt should be competitive on ML-KEM and behind on ML-DSA.
 *
 * Fairness: see src/wolfssl_user_settings.h. Without it this build would use
 * wolfSSL's size-optimized PQC paths and the comparison would be meaningless.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <wolfssl/wolfcrypt/settings.h>
#include <wolfssl/version.h>
#include <wolfssl/wolfcrypt/random.h>
#include <wolfssl/wolfcrypt/sha256.h>
#include <wolfssl/wolfcrypt/wc_mlkem.h>
#include <wolfssl/wolfcrypt/wc_mldsa.h>

#include "bench.h"

#define BENCH_ITERS 100

/* Sized to the largest scheme measured here (ML-KEM-1024 / ML-DSA-87). */
#define WB_MAX_CT  1568
#define WB_MAX_SS    32
#define WB_MAX_SIG 4627

static WC_RNG wb_rng;
static const byte wb_msg[32] = "compare_pqc_algo benchmark msg.";

/* ---- ML-KEM ------------------------------------------------------------- */

static MlKemKey wb_kem;
static byte wb_ct[WB_MAX_CT];
static byte wb_ss[WB_MAX_SS];
static word32 wb_ct_len;

static int op_kem_keygen(void *c) { ARG_UNUSED(c); return wc_MlKemKey_MakeKey(&wb_kem, &wb_rng); }
static int op_kem_encap(void *c)
{
	ARG_UNUSED(c);
	return wc_MlKemKey_Encapsulate(&wb_kem, wb_ct, wb_ss, &wb_rng);
}
static int op_kem_decap(void *c)
{
	ARG_UNUSED(c);
	return wc_MlKemKey_Decapsulate(&wb_kem, wb_ss, wb_ct, wb_ct_len);
}

static void bench_kem(const char *name, int type)
{
	struct bench_stats s;
	byte ss2[WB_MAX_SS];
	int rc;

	rc = wc_MlKemKey_Init(&wb_kem, type, NULL, INVALID_DEVID);
	if (rc != 0) {
		printk("SELFTEST FAIL (%s init) rc=%d\n", name, rc);
		return;
	}

	/* Correctness gate: a scheme that cannot round-trip contributes no
	 * meaningful cycle counts, so prove it before measuring it. */
	rc = wc_MlKemKey_MakeKey(&wb_kem, &wb_rng);
	if (rc == 0) {
		rc = wc_MlKemKey_CipherTextSize(&wb_kem, &wb_ct_len);
	}
	if (rc == 0) {
		rc = wc_MlKemKey_Encapsulate(&wb_kem, wb_ct, wb_ss, &wb_rng);
	}
	if (rc == 0) {
		rc = wc_MlKemKey_Decapsulate(&wb_kem, ss2, wb_ct, wb_ct_len);
	}
	if (rc == 0 && memcmp(wb_ss, ss2, WB_MAX_SS) != 0) {
		rc = -1;   /* shared secrets must agree */
	}
	printk("SELFTEST %s (%s) rc=%d\n", rc == 0 ? "PASS" : "FAIL", name, rc);
	if (rc != 0) {
		wc_MlKemKey_Free(&wb_kem);
		return;
	}

	bench_run(name, "keygen", op_kem_keygen, NULL, BENCH_ITERS, &s);
	/* Re-establish a key: the keygen loop left the last one in place. */
	wc_MlKemKey_MakeKey(&wb_kem, &wb_rng);
	bench_run(name, "encap", op_kem_encap, NULL, BENCH_ITERS, &s);
	bench_run(name, "decap", op_kem_decap, NULL, BENCH_ITERS, &s);

	wc_MlKemKey_Free(&wb_kem);
}

/* ---- ML-DSA ------------------------------------------------------------- */

static wc_MlDsaKey wb_dsa;
static byte wb_sig[WB_MAX_SIG];
static word32 wb_sig_len;

static int op_dsa_keygen(void *c) { ARG_UNUSED(c); return wc_MlDsaKey_MakeKey(&wb_dsa, &wb_rng); }
static int op_dsa_sign(void *c)
{
	word32 len = sizeof(wb_sig);
	ARG_UNUSED(c);
	/* Empty context = a plain FIPS 204 signature, matching what the pqm4
	 * images measure through crypto_sign_signature_ctx(..., NULL, 0, ...). */
	return wc_MlDsaKey_SignCtx(&wb_dsa, NULL, 0, wb_sig, &len,
				   wb_msg, sizeof(wb_msg), &wb_rng);
}
static int op_dsa_verify(void *c)
{
	int res = 0;
	int rc;
	ARG_UNUSED(c);

	rc = wc_MlDsaKey_VerifyCtx(&wb_dsa, wb_sig, wb_sig_len, NULL, 0,
				   wb_msg, sizeof(wb_msg), &res);
	return (rc == 0 && res == 1) ? 0 : (rc != 0 ? rc : -1);
}

static void bench_sign(const char *name, byte level)
{
	struct bench_stats s;
	int rc, res = 0;

	rc = wc_MlDsaKey_Init(&wb_dsa, NULL, INVALID_DEVID);
	if (rc == 0) {
		rc = wc_MlDsaKey_SetParams(&wb_dsa, level);
	}
	if (rc != 0) {
		printk("SELFTEST FAIL (%s init) rc=%d\n", name, rc);
		return;
	}

	wb_sig_len = sizeof(wb_sig);
	rc = wc_MlDsaKey_MakeKey(&wb_dsa, &wb_rng);
	if (rc == 0) {
		rc = wc_MlDsaKey_SignCtx(&wb_dsa, NULL, 0, wb_sig, &wb_sig_len,
					 wb_msg, sizeof(wb_msg), &wb_rng);
	}
	if (rc == 0) {
		rc = wc_MlDsaKey_VerifyCtx(&wb_dsa, wb_sig, wb_sig_len, NULL, 0,
					   wb_msg, sizeof(wb_msg), &res);
		if (rc == 0 && res != 1) {
			rc = -1;                  /* must accept a valid signature */
		}
	}
	if (rc == 0) {
		wb_sig[0] ^= 0x01;            /* tamper */
		wc_MlDsaKey_VerifyCtx(&wb_dsa, wb_sig, wb_sig_len, NULL, 0,
				      wb_msg, sizeof(wb_msg), &res);
		if (res == 1) {
			rc = -2;              /* must reject a tampered one */
		}
		wb_sig[0] ^= 0x01;            /* restore for the verify bench */
	}
	printk("SELFTEST %s (%s) rc=%d\n", rc == 0 ? "PASS" : "FAIL", name, rc);
	if (rc != 0) {
		wc_MlDsaKey_Free(&wb_dsa);
		return;
	}

	bench_run(name, "keygen", op_dsa_keygen, NULL, BENCH_ITERS, &s);
	/* Fresh key + signature so verify measures a valid pair. */
	wc_MlDsaKey_MakeKey(&wb_dsa, &wb_rng);
	wb_sig_len = sizeof(wb_sig);
	wc_MlDsaKey_SignCtx(&wb_dsa, NULL, 0, wb_sig, &wb_sig_len,
			    wb_msg, sizeof(wb_msg), &wb_rng);
	bench_run(name, "sign", op_dsa_sign, NULL, BENCH_ITERS, &s);
	bench_run(name, "verify", op_dsa_verify, NULL, BENCH_ITERS, &s);

	wc_MlDsaKey_Free(&wb_dsa);
}

/* ---- entry point -------------------------------------------------------- */

void wolf_bench_run(void)
{
	int rc;

	printk("# provider: wolfSSL %s (crypto-only)\n", LIBWOLFSSL_VERSION_STRING);
#if defined(WOLFSSL_MLKEM_SMALL) || defined(WOLFSSL_MLDSA_SMALL)
	printk("# WARNING: size-optimized PQC paths are active - these numbers "
	       "are NOT comparable with pqm4's speed-optimized builds\n");
#else
	printk("# PQC configured for speed (see src/wolfssl_user_settings.h)\n");
#endif

	rc = wc_InitRng(&wb_rng);
	if (rc != 0) {
		printk("SELFTEST FAIL (wc_InitRng) rc=%d - no entropy, cannot "
		       "benchmark\n", rc);
		return;
	}

	bench_kem("ml-kem-512", WC_ML_KEM_512);
	bench_kem("ml-kem-768", WC_ML_KEM_768);
	bench_kem("ml-kem-1024", WC_ML_KEM_1024);

	bench_sign("ml-dsa-44", WC_ML_DSA_44);
	bench_sign("ml-dsa-65", WC_ML_DSA_65);
	bench_sign("ml-dsa-87", WC_ML_DSA_87);

	wc_FreeRng(&wb_rng);
}
