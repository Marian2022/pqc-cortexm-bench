/* SPDX-License-Identifier: Apache-2.0
 *
 * Classical baselines (O3): RSA-2048 and ECDSA P-256 via Zephyr's Mbed TLS
 * module, measured through the SAME bench harness as the PQC schemes.
 *
 * Compiled always, but the body is active only for SCHEME=rsa-2048 / ecdsa-p256
 * (SCHEME_KIND_RSA / SCHEME_KIND_ECDSA set globally by pqm4_glue CMake).
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#if defined(SCHEME_KIND_RSA) || defined(SCHEME_KIND_ECDSA)

#include "bench.h"

#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/ecp.h>
#include <mbedtls/sha256.h>

static mbedtls_ctr_drbg_context drbg;
static mbedtls_entropy_context entropy;
static uint8_t digest[32];      /* SHA-256(msg) */
static const uint8_t msg[32] = "compare_pqc_algo baseline msg..";

#if defined(SCHEME_KIND_RSA)
static mbedtls_rsa_context rsa;
static uint8_t rsa_sig[256];    /* 2048-bit */

static int op_rsa_keygen(void *c)
{
	ARG_UNUSED(c);
	mbedtls_rsa_init(&rsa);
	return mbedtls_rsa_gen_key(&rsa, mbedtls_ctr_drbg_random, &drbg, 2048, 65537);
}
static int op_rsa_sign(void *c)
{
	ARG_UNUSED(c);
	return mbedtls_rsa_pkcs1_sign(&rsa, mbedtls_ctr_drbg_random, &drbg,
				      MBEDTLS_MD_SHA256, sizeof(digest), digest, rsa_sig);
}
static int op_rsa_verify(void *c)
{
	ARG_UNUSED(c);
	return mbedtls_rsa_pkcs1_verify(&rsa, MBEDTLS_MD_SHA256, sizeof(digest),
					digest, rsa_sig);
}
#endif /* RSA */

#if defined(SCHEME_KIND_ECDSA)
static mbedtls_ecdsa_context ecdsa;
static uint8_t ec_sig[MBEDTLS_ECDSA_MAX_LEN];
static size_t ec_siglen;

static int op_ecdsa_keygen(void *c)
{
	ARG_UNUSED(c);
	mbedtls_ecdsa_init(&ecdsa);
	return mbedtls_ecdsa_genkey(&ecdsa, MBEDTLS_ECP_DP_SECP256R1,
				    mbedtls_ctr_drbg_random, &drbg);
}
static int op_ecdsa_sign(void *c)
{
	ARG_UNUSED(c);
	return mbedtls_ecdsa_write_signature(&ecdsa, MBEDTLS_MD_SHA256,
					     digest, sizeof(digest),
					     ec_sig, sizeof(ec_sig), &ec_siglen,
					     mbedtls_ctr_drbg_random, &drbg);
}
static int op_ecdsa_verify(void *c)
{
	ARG_UNUSED(c);
	return mbedtls_ecdsa_read_signature(&ecdsa, digest, sizeof(digest),
					    ec_sig, ec_siglen);
}
#endif /* ECDSA */

#define BENCH_ITERS 100

void baseline_classic_run(void)
{
	struct bench_stats s;

	mbedtls_entropy_init(&entropy);
	mbedtls_ctr_drbg_init(&drbg);
	mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, NULL, 0);
	mbedtls_sha256(msg, sizeof(msg), digest, 0);

#if defined(SCHEME_KIND_RSA)
	/* RSA keygen is very slow - measure once, then sign/verify repeatedly. */
	op_rsa_keygen(NULL);
	op_rsa_sign(NULL);
	bench_run("rsa-2048", "keygen", op_rsa_keygen, NULL, 1, &s);
	bench_run("rsa-2048", "sign",   op_rsa_sign,   NULL, BENCH_ITERS, &s);
	bench_run("rsa-2048", "verify", op_rsa_verify, NULL, BENCH_ITERS, &s);
#elif defined(SCHEME_KIND_ECDSA)
	op_ecdsa_keygen(NULL);
	op_ecdsa_sign(NULL);
	bench_run("ecdsa-p256", "keygen", op_ecdsa_keygen, NULL, BENCH_ITERS, &s);
	bench_run("ecdsa-p256", "sign",   op_ecdsa_sign,   NULL, BENCH_ITERS, &s);
	bench_run("ecdsa-p256", "verify", op_ecdsa_verify, NULL, BENCH_ITERS, &s);
#endif
}

#endif /* RSA || ECDSA */
