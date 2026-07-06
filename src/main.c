/* SPDX-License-Identifier: Apache-2.0
 *
 * Bench runner. One firmware image = one scheme (selected via -DSCHEME at build
 * time; see modules/pqm4_glue/CMakeLists.txt). Dispatches to the PQC glue API for
 * ML-KEM/ML-DSA, or to the Mbed TLS baseline for RSA-2048 / ECDSA P-256.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "bench.h"
#include "pqc_api.h"   /* provided by the pqm4_glue module include path */

/* Iterations per op - bump to >=1000 for publication-grade stats (see plan). */
#define BENCH_ITERS 100

/* ---- PQC (pqm4) benches ---------------------------------------------------- */

static uint8_t pk[PQC_MAX_PUBLICKEYBYTES];
static uint8_t sk[PQC_MAX_SECRETKEYBYTES];
static uint8_t ct[PQC_MAX_CIPHERTEXTBYTES];
static uint8_t ss[PQC_MAX_SHAREDSECRETBYTES];
static uint8_t sig[PQC_MAX_SIGNATUREBYTES];
static const uint8_t msg[32] = "compare_pqc_algo benchmark msg.";

static int op_kem_keypair(void *c) { ARG_UNUSED(c); return pqc_kem_keypair(pk, sk); }
static int op_kem_enc(void *c)     { ARG_UNUSED(c); return pqc_kem_enc(ct, ss, pk); }
static int op_kem_dec(void *c)     { ARG_UNUSED(c); return pqc_kem_dec(ss, ct, sk); }

static int op_sign_keypair(void *c) { ARG_UNUSED(c); return pqc_sign_keypair(pk, sk); }
static int op_sign_sign(void *c)
{
	size_t siglen;
	ARG_UNUSED(c);
	return pqc_sign_sign(sig, &siglen, msg, sizeof(msg), sk);
}
static int op_sign_verify(void *c)
{
	ARG_UNUSED(c);
	return pqc_sign_verify(sig, pqc_signature_bytes, msg, sizeof(msg), pk);
}

static void run_kem(void)
{
	struct bench_stats s;

	/* Prep valid keypair + ciphertext so enc/dec measure real work. */
	pqc_kem_keypair(pk, sk);
	pqc_kem_enc(ct, ss, pk);

	bench_run(pqc_scheme_name, "keygen", op_kem_keypair, NULL, BENCH_ITERS, &s);
	bench_run(pqc_scheme_name, "encap",  op_kem_enc,     NULL, BENCH_ITERS, &s);
	bench_run(pqc_scheme_name, "decap",  op_kem_dec,     NULL, BENCH_ITERS, &s);
}

static void run_sign(void)
{
	struct bench_stats s;
	size_t siglen;

	pqc_sign_keypair(pk, sk);
	pqc_sign_sign(sig, &siglen, msg, sizeof(msg), sk);

	bench_run(pqc_scheme_name, "keygen", op_sign_keypair, NULL, BENCH_ITERS, &s);
	bench_run(pqc_scheme_name, "sign",   op_sign_sign,    NULL, BENCH_ITERS, &s);
	bench_run(pqc_scheme_name, "verify", op_sign_verify,  NULL, BENCH_ITERS, &s);
}

/* ---- Classical baseline (Mbed TLS) - implemented in src/baseline_classic.c -- */
#if defined(SCHEME_KIND_RSA) || defined(SCHEME_KIND_ECDSA)
void baseline_classic_run(void);   /* forward decl */
#endif

int main(void)
{
	printk("\n=== pqc-cortexm-bench | scheme=%s ===\n", pqc_scheme_name);
	bench_init();
	bench_print_header();

	switch (pqc_scheme_kind) {
	case PQC_KIND_KEM:
		if (pqc_kat_selftest() != 0) {
			printk("KAT FAIL for %s\n", pqc_scheme_name);
		}
		run_kem();
		break;
	case PQC_KIND_SIGN:
		if (pqc_kat_selftest() != 0) {
			printk("KAT FAIL for %s\n", pqc_scheme_name);
		}
		run_sign();
		break;
#if defined(SCHEME_KIND_RSA) || defined(SCHEME_KIND_ECDSA)
	case PQC_KIND_RSA:
	case PQC_KIND_ECDSA:
		baseline_classic_run();
		break;
#endif
	default:
		printk("unknown scheme kind %d\n", pqc_scheme_kind);
		break;
	}

	printk("=== done ===\n");
	return 0;
}
