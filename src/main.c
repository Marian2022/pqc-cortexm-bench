/*******************************************************************************
 * File name:   main.c
 *
 * Description: App - the bench runner entry point.
 *
 *              One firmware image measures one scheme, selected with -DSCHEME
 *              at build time (see modules/pqm4_glue/CMakeLists.txt). This
 *              module dispatches to the PQC glue API for ML-KEM / ML-DSA, to
 *              the Mbed TLS PSA baseline for RSA-2048 and ECDSA P-256, or to
 *              one of the non-crypto bring-up modes.
 *
 *              SCHEME=all is the exception: modules/pqc_core namespaces every
 *              scheme's symbols, so all six link into one image and are
 *              selected at run time through the generated dispatch tables. One
 *              flash then produces the whole matrix under identical boot
 *              conditions, which also removes reflash-to-reflash variation
 *              from the comparison.
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/__assert.h>
#include <zephyr/sys/printk.h>

#include "bench.h"
#include "pqc_api.h"   /* provided by the pqm4_glue module include path */

#if defined(SCHEME_KIND_ALL)
#include "pqc_registry.h"   /* generated dispatch tables (SCHEME=all) */
#endif

#if defined(SCHEME_KIND_RSA) || defined(SCHEME_KIND_ECDSA)
#include "baseline_classic.h"
#endif
#if defined(SCHEME_KIND_LEDS)
#include "led_play.h"
#endif
#if defined(SCHEME_KIND_WOLF)
#include "wolf_bench.h"
#endif
#if defined(SCHEME_KIND_NET)
#include "net_bench.h"
#endif

/************************ Defines *********************************************/

/* Fixed message benchmarked by every signature scheme. The length includes the
 * terminating NUL, matching what the KAT and the wolfCrypt image sign, so the
 * signed input is byte-identical across providers. */
#define APP_MESSAGE_LENGTH_BYTES 32U

/* Round-trip gate result codes, printed in the SELFTEST log line. Each names
 * the exact step that failed, so the serial log alone distinguishes a broken
 * import from a broken key.
 *
 * The KEM and signature codes are two separate numbering spaces that reuse the
 * same small integers, matching the values this firmware has always printed.
 * Read a code together with the scheme name on the same line. */
#define APP_GATE_OK 0

#define APP_GATE_KEM_KEYPAIR_FAILED     1
#define APP_GATE_KEM_ENCAPSULATE_FAILED 2
#define APP_GATE_KEM_DECAPSULATE_FAILED 3
#define APP_GATE_KEM_SECRET_MISMATCH    4

#define APP_GATE_SIGN_KEYPAIR_FAILED        1
#define APP_GATE_SIGN_SIGN_FAILED           2
#define APP_GATE_SIGN_LENGTH_INVALID        3
#define APP_GATE_SIGN_REJECTED_VALID        4
#define APP_GATE_SIGN_ACCEPTED_TAMPERED     5

/************************ Private Variables ***********************************/

/* Statically sized to the largest supported primitive (see pqc_api.h). Static
 * rather than automatic because an ML-DSA-87 key pair alone is 7.5 KiB, and
 * because the stack figure this bench reports must describe the algorithm, not
 * the caller's frame.
 *
 * Secret material (app_secret_key_buffer, app_shared_secret_buffer) is
 * deliberately NOT zeroised between operations: this is a benchmark image with
 * no attacker model and no data at rest, and adding a wipe would either sit
 * inside the measured window or add a second cost that is not part of the
 * primitive being measured. Do not copy this pattern into product code. */
static uint8_t app_public_key_buffer[PQC_MAX_PUBLICKEYBYTES];
static uint8_t app_secret_key_buffer[PQC_MAX_SECRETKEYBYTES];
static uint8_t app_ciphertext_buffer[PQC_MAX_CIPHERTEXTBYTES];
static uint8_t app_shared_secret_buffer[PQC_MAX_SHAREDSECRETBYTES];
static uint8_t app_signature_buffer[PQC_MAX_SIGNATUREBYTES];

/* Length produced by the most recent signing operation; the verify benchmark
 * must present exactly this many bytes. */
static size_t app_signature_length_bytes;

/* Initialiser is 31 characters plus NUL. The compiler rejects the file if it
 * ever grows past APP_MESSAGE_LENGTH_BYTES, so the size cannot drift silently. */
static const uint8_t app_message_buffer[APP_MESSAGE_LENGTH_BYTES] =
	"compare_pqc_algo benchmark msg.";

/************************ Private Function Declarations ***********************/

static int App_KemKeypairOperation(void *context);
static int App_KemEncapsulateOperation(void *context);
static int App_KemDecapsulateOperation(void *context);
static int App_SignKeypairOperation(void *context);
static int App_SignOperation(void *context);
static int App_VerifyOperation(void *context);
static void App_RunKemBenchmarks(void);
static void App_RunSignatureBenchmarks(void);
static int App_ValidateSelectedScheme(void);
static bool App_IsBenchmarkingEnabled(void);

#if defined(SCHEME_KIND_ALL)
static int App_RegistryKemKeypairOperation(void *context);
static int App_RegistryKemEncapsulateOperation(void *context);
static int App_RegistryKemDecapsulateOperation(void *context);
static int App_RegistrySignKeypairOperation(void *context);
static int App_RegistrySignOperation(void *context);
static int App_RegistryVerifyOperation(void *context);
static int App_GateKemImplementation(const struct pqc_kem_impl *const kem);
static int App_GateSignImplementation(const struct pqc_sign_impl *const sign);
static void App_RunAllRegisteredSchemes(void);
#endif

/************************ Public Functions ************************************/

int main(void)
{
	/* Banner text is parsed by host/pqbench/device.py (BANNER_RE) to verify
	 * that the image on the board is the one that was requested. */
	printk("\n=== pqc-cortexm-bench | scheme=%s ===\n", pqc_scheme_name);

	/* A missing trigger GPIO costs only the external energy capture, so the
	 * run continues; Bench_Initialize() has already printed the warning. */
	(void)Bench_Initialize();
	Bench_PrintBoardConfiguration();

	/* A stalled cycle counter makes every row zero. Keep going so the
	 * failure is visible in the capture, but the warning printed by
	 * Bench_VerifyCycleCounter() marks the whole run as unusable. */
	(void)Bench_VerifyCycleCounter();

	Bench_PrintCsvHeader();

	switch (pqc_scheme_kind) {
	case PQC_KIND_KEM:
		if (App_ValidateSelectedScheme() == 0) {
			if (App_IsBenchmarkingEnabled()) {
				App_RunKemBenchmarks();
			}
		}
		break;

	case PQC_KIND_SIGN:
		if (App_ValidateSelectedScheme() == 0) {
			if (App_IsBenchmarkingEnabled()) {
				App_RunSignatureBenchmarks();
			}
		}
		break;

#if defined(SCHEME_KIND_RSA) || defined(SCHEME_KIND_ECDSA)
	case PQC_KIND_RSA:
	case PQC_KIND_ECDSA:
		BaselineClassic_RunBenchmarks();
		break;
#endif

#if defined(SCHEME_KIND_LEDS)
	case PQC_KIND_LEDS:
		LedPlay_Run();   /* board smoke test; loops until reset */
		break;
#endif

#if defined(SCHEME_KIND_ALL)
	case PQC_KIND_ALL:
		App_RunAllRegisteredSchemes();
		break;
#endif

#if defined(SCHEME_KIND_WOLF)
	case PQC_KIND_WOLF:
		WolfBench_Run();
		break;
#endif

#if defined(SCHEME_KIND_NET)
	case PQC_KIND_NET:
		NetBench_Run();
		break;
#endif

	default:
		printk("unknown scheme kind %d\n", pqc_scheme_kind);
		break;
	}

	/* Sentinel the host waits for before closing the serial capture
	 * (host/pqbench/device.py DONE_SENTINEL). */
	printk("=== done ===\n");
	return 0;
}

/************************ Private Functions ***********************************/

/* The operation callbacks below run inside the measured window, so they contain
 * nothing but the call under test. Buffer validity is a precondition
 * established by the caller before Bench_RunOperation() is invoked. */

static int App_KemKeypairOperation(void *context)
{
	ARG_UNUSED(context);
	return pqc_kem_keypair(app_public_key_buffer, app_secret_key_buffer);
}

static int App_KemEncapsulateOperation(void *context)
{
	ARG_UNUSED(context);
	return pqc_kem_enc(app_ciphertext_buffer, app_shared_secret_buffer,
			   app_public_key_buffer);
}

static int App_KemDecapsulateOperation(void *context)
{
	ARG_UNUSED(context);
	return pqc_kem_dec(app_shared_secret_buffer, app_ciphertext_buffer,
			   app_secret_key_buffer);
}

static int App_SignKeypairOperation(void *context)
{
	ARG_UNUSED(context);
	return pqc_sign_keypair(app_public_key_buffer, app_secret_key_buffer);
}

static int App_SignOperation(void *context)
{
	ARG_UNUSED(context);
	return pqc_sign_sign(app_signature_buffer, &app_signature_length_bytes,
			     app_message_buffer, sizeof(app_message_buffer),
			     app_secret_key_buffer);
}

static int App_VerifyOperation(void *context)
{
	ARG_UNUSED(context);
	/* Verify exactly the bytes the signer produced. ML-DSA signatures are
	 * fixed length, so this equals pqc_signature_bytes today, but taking the
	 * length from the signer keeps the pairing correct if a variable-length
	 * scheme is ever added. */
	return pqc_sign_verify(app_signature_buffer, app_signature_length_bytes,
			       app_message_buffer, sizeof(app_message_buffer),
			       app_public_key_buffer);
}

/* Bench_RunOperation() prints its own CSV row and its own diagnostics, and the
 * captured log is the deliverable here, so its status is explicitly discarded
 * at these call sites rather than duplicated into another message. */
static void App_RunKemBenchmarks(void)
{
	Bench_Stats_t stats = { 0 };
	int rc;

	/* Establish a valid key pair and ciphertext so that the encapsulate and
	 * decapsulate benchmarks measure real work on valid inputs. */
	rc = pqc_kem_keypair(app_public_key_buffer, app_secret_key_buffer);
	if (rc != 0) {
		printk("SETUP FAIL (%s keypair) rc=%d\n", pqc_scheme_name, rc);
		return;
	}
	rc = pqc_kem_enc(app_ciphertext_buffer, app_shared_secret_buffer,
			 app_public_key_buffer);
	if (rc != 0) {
		printk("SETUP FAIL (%s encap) rc=%d\n", pqc_scheme_name, rc);
		return;
	}

	(void)Bench_RunOperation(pqc_scheme_name, "keygen", App_KemKeypairOperation,
				 NULL, BENCH_DEFAULT_ITERATION_COUNT, &stats);
	(void)Bench_RunOperation(pqc_scheme_name, "encap", App_KemEncapsulateOperation,
				 NULL, BENCH_DEFAULT_ITERATION_COUNT, &stats);
	(void)Bench_RunOperation(pqc_scheme_name, "decap", App_KemDecapsulateOperation,
				 NULL, BENCH_DEFAULT_ITERATION_COUNT, &stats);
}

static void App_RunSignatureBenchmarks(void)
{
	Bench_Stats_t stats = { 0 };
	int rc;

	rc = pqc_sign_keypair(app_public_key_buffer, app_secret_key_buffer);
	if (rc != 0) {
		printk("SETUP FAIL (%s keypair) rc=%d\n", pqc_scheme_name, rc);
		return;
	}
	rc = pqc_sign_sign(app_signature_buffer, &app_signature_length_bytes,
			   app_message_buffer, sizeof(app_message_buffer),
			   app_secret_key_buffer);
	if (rc != 0) {
		printk("SETUP FAIL (%s sign) rc=%d\n", pqc_scheme_name, rc);
		return;
	}

	(void)Bench_RunOperation(pqc_scheme_name, "keygen", App_SignKeypairOperation,
				 NULL, BENCH_DEFAULT_ITERATION_COUNT, &stats);
	(void)Bench_RunOperation(pqc_scheme_name, "sign", App_SignOperation,
				 NULL, BENCH_DEFAULT_ITERATION_COUNT, &stats);
	/* The keygen loop above replaced the key pair, and the sign loop
	 * replaced the signature with one made under the new key, so the pair
	 * verify measures is consistent. */
	(void)Bench_RunOperation(pqc_scheme_name, "verify", App_VerifyOperation,
				 NULL, BENCH_DEFAULT_ITERATION_COUNT, &stats);
}

/* Correctness gate run before benchmarking: numbers from a broken import are
 * meaningless, so measure only a scheme that validates.
 *
 * KAT builds use the deterministic PRNG. The KAT run must be the FIRST and ONLY
 * consumer of that RNG to stay aligned with testvectors-host, so those images
 * run the KAT alone and skip both the round-trip self-test and the benchmark
 * (see App_IsBenchmarkingEnabled).
 *
 * Returns the provider status verbatim: 0 on pass, scheme-specific code
 * otherwise. */
static int App_ValidateSelectedScheme(void)
{
	int rc;

	if (IS_ENABLED(CONFIG_PQM4_GLUE_NISTKAT)) {
		/* Official NIST KAT: the glue prints per-field OK/MISMATCH and
		 * an overall PASS/FAIL, so no line is printed here. */
		rc = pqc_nistkat_selftest();
	} else if (IS_ENABLED(CONFIG_PQM4_GLUE_KAT)) {
		rc = pqc_kat_selftest();
		printk("KAT %s (%s) rc=%d\n", (rc == 0) ? "PASS" : "FAIL",
		       pqc_scheme_name, rc);
	} else {
		rc = pqc_selftest();
		printk("SELFTEST %s (%s) rc=%d\n", (rc == 0) ? "PASS" : "FAIL",
		       pqc_scheme_name, rc);
	}

	return rc;
}

/* KAT images validate only: cycle counts taken under a deterministic RNG are
 * not representative of the real entropy path. */
static bool App_IsBenchmarkingEnabled(void)
{
	return !IS_ENABLED(CONFIG_PQM4_GLUE_KAT) &&
	       !IS_ENABLED(CONFIG_PQM4_GLUE_NISTKAT);
}

#if defined(SCHEME_KIND_ALL)

/* The registry callbacks receive the selected implementation through the
 * Bench harness context pointer rather than through a module-static "current
 * scheme" variable, so the scheme under measurement is visible at the call site
 * and cannot be left stale. The assertion compiles out in release builds, so it
 * costs nothing inside the measured window. */

static int App_RegistryKemKeypairOperation(void *context)
{
	const struct pqc_kem_impl *const kem = (const struct pqc_kem_impl *)context;

	__ASSERT_NO_MSG(kem != NULL);
	return kem->keypair(app_public_key_buffer, app_secret_key_buffer);
}

static int App_RegistryKemEncapsulateOperation(void *context)
{
	const struct pqc_kem_impl *const kem = (const struct pqc_kem_impl *)context;

	__ASSERT_NO_MSG(kem != NULL);
	return kem->enc(app_ciphertext_buffer, app_shared_secret_buffer,
			app_public_key_buffer);
}

static int App_RegistryKemDecapsulateOperation(void *context)
{
	const struct pqc_kem_impl *const kem = (const struct pqc_kem_impl *)context;

	__ASSERT_NO_MSG(kem != NULL);
	return kem->dec(app_shared_secret_buffer, app_ciphertext_buffer,
			app_secret_key_buffer);
}

static int App_RegistrySignKeypairOperation(void *context)
{
	const struct pqc_sign_impl *const sign = (const struct pqc_sign_impl *)context;

	__ASSERT_NO_MSG(sign != NULL);
	return sign->keypair(app_public_key_buffer, app_secret_key_buffer);
}

static int App_RegistrySignOperation(void *context)
{
	const struct pqc_sign_impl *const sign = (const struct pqc_sign_impl *)context;

	__ASSERT_NO_MSG(sign != NULL);
	return sign->sign(app_signature_buffer, &app_signature_length_bytes,
			  app_message_buffer, sizeof(app_message_buffer),
			  app_secret_key_buffer);
}

static int App_RegistryVerifyOperation(void *context)
{
	const struct pqc_sign_impl *const sign = (const struct pqc_sign_impl *)context;

	__ASSERT_NO_MSG(sign != NULL);
	return sign->verify(app_signature_buffer, app_signature_length_bytes,
			    app_message_buffer, sizeof(app_message_buffer),
			    app_public_key_buffer);
}

/**
 * @brief Prove one KEM implementation round-trips before it is measured.
 *
 * @param[in] kem Registry entry to exercise.
 *
 * @return APP_GATE_OK, or the APP_GATE_* code of the step that failed.
 */
static int App_GateKemImplementation(const struct pqc_kem_impl *const kem)
{
	/* Second shared-secret buffer: decapsulation must be compared against
	 * the encapsulated secret, so both have to exist at once. */
	static uint8_t decapsulated_secret_buffer[PQC_MAX_SHAREDSECRETBYTES];

	if (kem == NULL) {
		return APP_GATE_KEM_KEYPAIR_FAILED;
	}
	if (kem->ss_bytes > sizeof(decapsulated_secret_buffer)) {
		/* Registry declares a secret larger than the static buffers can
		 * hold; refuse rather than overflow. */
		return APP_GATE_KEM_SECRET_MISMATCH;
	}
	if (kem->keypair(app_public_key_buffer, app_secret_key_buffer) != 0) {
		return APP_GATE_KEM_KEYPAIR_FAILED;
	}
	if (kem->enc(app_ciphertext_buffer, app_shared_secret_buffer,
		     app_public_key_buffer) != 0) {
		return APP_GATE_KEM_ENCAPSULATE_FAILED;
	}
	if (kem->dec(decapsulated_secret_buffer, app_ciphertext_buffer,
		     app_secret_key_buffer) != 0) {
		return APP_GATE_KEM_DECAPSULATE_FAILED;
	}
	/* Plain memcmp is adequate here: both secrets are locally generated
	 * test data, so there is no timing signal an attacker could observe. */
	if (memcmp(app_shared_secret_buffer, decapsulated_secret_buffer,
		   kem->ss_bytes) != 0) {
		return APP_GATE_KEM_SECRET_MISMATCH;
	}

	return APP_GATE_OK;
}

/**
 * @brief Prove one signature implementation accepts a valid signature and
 *        rejects a tampered one before it is measured.
 *
 * @param[in] sign Registry entry to exercise.
 *
 * @return APP_GATE_OK, or the APP_GATE_* code of the step that failed.
 *
 * @post app_signature_buffer holds a valid signature over app_message_buffer
 *       and app_signature_length_bytes is its length, on APP_GATE_OK.
 */
static int App_GateSignImplementation(const struct pqc_sign_impl *const sign)
{
	size_t signature_length_bytes = 0U;

	if (sign == NULL) {
		return APP_GATE_SIGN_KEYPAIR_FAILED;
	}
	if (sign->sig_bytes > sizeof(app_signature_buffer)) {
		return APP_GATE_SIGN_LENGTH_INVALID;
	}
	if (sign->keypair(app_public_key_buffer, app_secret_key_buffer) != 0) {
		return APP_GATE_SIGN_KEYPAIR_FAILED;
	}
	if (sign->sign(app_signature_buffer, &signature_length_bytes,
		       app_message_buffer, sizeof(app_message_buffer),
		       app_secret_key_buffer) != 0) {
		return APP_GATE_SIGN_SIGN_FAILED;
	}
	if ((signature_length_bytes == 0U) ||
	    (signature_length_bytes > sign->sig_bytes)) {
		return APP_GATE_SIGN_LENGTH_INVALID;
	}
	if (sign->verify(app_signature_buffer, signature_length_bytes,
			 app_message_buffer, sizeof(app_message_buffer),
			 app_public_key_buffer) != 0) {
		return APP_GATE_SIGN_REJECTED_VALID;
	}

	/* Flipping one bit must make verification fail. Without this a stubbed
	 * or short-circuiting verify would pass the gate and then be reported
	 * as an implausibly fast "verify". */
	app_signature_buffer[0] ^= 0x01U;
	if (sign->verify(app_signature_buffer, signature_length_bytes,
			 app_message_buffer, sizeof(app_message_buffer),
			 app_public_key_buffer) == 0) {
		app_signature_buffer[0] ^= 0x01U;
		return APP_GATE_SIGN_ACCEPTED_TAMPERED;
	}
	app_signature_buffer[0] ^= 0x01U;   /* restore the valid signature */

	app_signature_length_bytes = signature_length_bytes;
	return APP_GATE_OK;
}

static void App_RunAllRegisteredSchemes(void)
{
	Bench_Stats_t stats = { 0 };
	size_t index;

	printk("# registry: %u KEM + %u SIGN scheme(s) in this image\n",
	       (unsigned int)pqc_kem_impl_count, (unsigned int)pqc_sign_impl_count);

	for (index = 0U; index < pqc_kem_impl_count; index++) {
		/* Cast away const only for the harness context parameter, which
		 * is void * by contract; the callbacks restore const before any
		 * access and never write through it. */
		const struct pqc_kem_impl *const kem = &pqc_kem_impls[index];
		void *const context = (void *)(uintptr_t)kem;
		int gate_rc = App_GateKemImplementation(kem);

		printk("SELFTEST %s (%s) rc=%d\n", (gate_rc == 0) ? "PASS" : "FAIL",
		       kem->name, gate_rc);
		if (gate_rc != APP_GATE_OK) {
			continue;
		}

		(void)Bench_RunOperation(kem->name, "keygen",
					 App_RegistryKemKeypairOperation, context,
					 BENCH_DEFAULT_ITERATION_COUNT, &stats);
		(void)Bench_RunOperation(kem->name, "encap",
					 App_RegistryKemEncapsulateOperation, context,
					 BENCH_DEFAULT_ITERATION_COUNT, &stats);
		(void)Bench_RunOperation(kem->name, "decap",
					 App_RegistryKemDecapsulateOperation, context,
					 BENCH_DEFAULT_ITERATION_COUNT, &stats);
	}

	for (index = 0U; index < pqc_sign_impl_count; index++) {
		const struct pqc_sign_impl *const sign = &pqc_sign_impls[index];
		void *const context = (void *)(uintptr_t)sign;
		int gate_rc = App_GateSignImplementation(sign);
		int rc;

		printk("SELFTEST %s (%s) rc=%d\n", (gate_rc == 0) ? "PASS" : "FAIL",
		       sign->name, gate_rc);
		if (gate_rc != APP_GATE_OK) {
			continue;
		}

		(void)Bench_RunOperation(sign->name, "keygen",
					 App_RegistrySignKeypairOperation, context,
					 BENCH_DEFAULT_ITERATION_COUNT, &stats);
		(void)Bench_RunOperation(sign->name, "sign",
					 App_RegistrySignOperation, context,
					 BENCH_DEFAULT_ITERATION_COUNT, &stats);

		/* The keygen loop left a key pair that does not match the
		 * signature the sign loop produced under the previous one, so
		 * re-pair them before measuring verification. */
		rc = sign->keypair(app_public_key_buffer, app_secret_key_buffer);
		if (rc == 0) {
			rc = sign->sign(app_signature_buffer,
					&app_signature_length_bytes,
					app_message_buffer, sizeof(app_message_buffer),
					app_secret_key_buffer);
		}
		if (rc != 0) {
			printk("SETUP FAIL (%s re-sign) rc=%d\n", sign->name, rc);
			continue;
		}

		(void)Bench_RunOperation(sign->name, "verify",
					 App_RegistryVerifyOperation, context,
					 BENCH_DEFAULT_ITERATION_COUNT, &stats);
	}
}

#endif /* SCHEME_KIND_ALL */
