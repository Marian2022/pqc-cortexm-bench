/*******************************************************************************
 * File name:   pqm4_bench.c
 *
 * Description: Pqm4Bench - pqm4 ML-KEM / ML-DSA measurements, all six schemes
 *              from one image through the generated registry.
 *
 *              pqc_core namespaces every scheme's symbols at compile time, so
 *              the dispatch tables in pqc_registry.h reach each scheme's
 *              unmodified pqm4 code through function pointers. The scheme under
 *              measurement travels through the Bench context pointer rather
 *              than a module-static "current scheme", so it is visible at the
 *              call site and cannot be left stale.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "pqm4_bench.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/__assert.h>
#include <zephyr/sys/printk.h>

#include "bench.h"
#include "bench_message.h"
#include "pqc_registry.h" /* generated dispatch tables */

/************************ Defines *********************************************/

#define PQM4_BENCH_PROVIDER_NAME "pqm4"

#define PQM4_BENCH_OP_KEYGEN        "keygen"
#define PQM4_BENCH_OP_ENCAP         "encap"
#define PQM4_BENCH_OP_DECAP         "decap"
#define PQM4_BENCH_OP_DECAP_REJECT  "decap-reject"
#define PQM4_BENCH_OP_SIGN          "sign"
#define PQM4_BENCH_OP_VERIFY        "verify"
#define PQM4_BENCH_OP_VERIFY_REJECT "verify-reject"

/* Gate result codes printed in the SELFTEST line, naming the step that failed.
 * KEM and signature are separate numbering spaces reusing the same integers -
 * read a code together with the scheme name on the same line. */
#define PQM4_BENCH_GATE_OK 0

#define PQM4_BENCH_GATE_KEM_KEYPAIR_FAILED      1
#define PQM4_BENCH_GATE_KEM_ENCAPSULATE_FAILED  2
#define PQM4_BENCH_GATE_KEM_DECAPSULATE_FAILED  3
#define PQM4_BENCH_GATE_KEM_SECRET_MISMATCH     4
#define PQM4_BENCH_GATE_KEM_REJECT_NOT_IMPLICIT 5

#define PQM4_BENCH_GATE_SIGN_KEYPAIR_FAILED    1
#define PQM4_BENCH_GATE_SIGN_SIGN_FAILED       2
#define PQM4_BENCH_GATE_SIGN_LENGTH_INVALID    3
#define PQM4_BENCH_GATE_SIGN_REJECTED_VALID    4
#define PQM4_BENCH_GATE_SIGN_ACCEPTED_TAMPERED 5

/* rc of the verify-reject operation when a tampered signature was ACCEPTED.
 * Negative so it cannot collide with a pqm4 status. */
#define PQM4_BENCH_ERROR_TAMPER_ACCEPTED (-100)

/* One flipped bit is enough to invalidate a ciphertext or signature. */
#define PQM4_BENCH_TAMPER_MASK 0x01U

/************************ Private Variables ***********************************/

/* Sized to the largest registered primitive. Static, not automatic: an
 * ML-DSA-87 key pair is 7.5 KiB, and the reported stack figure must describe
 * the algorithm rather than this module's frames.
 *
 * Secrets are deliberately NOT zeroised between operations - a wipe would land
 * inside the measured window. Benchmark image only; do not copy into product
 * code. */
static uint8_t pqm4_bench_public_key_buffer[PQC_REG_MAX_PK];
static uint8_t pqm4_bench_secret_key_buffer[PQC_REG_MAX_SK];
static uint8_t pqm4_bench_ciphertext_buffer[PQC_REG_MAX_CT];
static uint8_t pqm4_bench_tampered_ciphertext_buffer[PQC_REG_MAX_CT];
static uint8_t pqm4_bench_shared_secret_buffer[PQC_REG_MAX_SS];
static uint8_t pqm4_bench_signature_buffer[PQC_REG_MAX_SIG];
static uint8_t pqm4_bench_tampered_signature_buffer[PQC_REG_MAX_SIG];

/* Length produced by the most recent signing operation; verification must
 * present exactly this many bytes. */
static size_t pqm4_bench_signature_length_bytes;

static const char *const pqm4_bench_kem_operations[] = {
      PQM4_BENCH_OP_KEYGEN,
      PQM4_BENCH_OP_ENCAP,
      PQM4_BENCH_OP_DECAP,
      PQM4_BENCH_OP_DECAP_REJECT,
};

static const char *const pqm4_bench_sign_operations[] = {
      PQM4_BENCH_OP_KEYGEN,
      PQM4_BENCH_OP_SIGN,
      PQM4_BENCH_OP_VERIFY,
      PQM4_BENCH_OP_VERIFY_REJECT,
};

/************************ Private Function Declarations ***********************/

static int Pqm4Bench_Run(const BenchProvider_Request_t *const request);
static void Pqm4Bench_ListCells(BenchProvider_CellVisitor_t visitor, void *user_context);
static bool Pqm4Bench_IsAnyOperationSelected(const char *const operation_filter, const char *const *const operations,
                                             size_t operation_count);
static int Pqm4Bench_MeasureKem(const struct pqc_kem_impl *const kem, const BenchProvider_Request_t *const request);
static int Pqm4Bench_MeasureSign(const struct pqc_sign_impl *const sign, const BenchProvider_Request_t *const request);
static int Pqm4Bench_GateKem(const struct pqc_kem_impl *const kem);
static int Pqm4Bench_GateSign(const struct pqc_sign_impl *const sign);
static int Pqm4Bench_KemKeypairOperation(void *context);
static int Pqm4Bench_KemEncapsulateOperation(void *context);
static int Pqm4Bench_KemDecapsulateOperation(void *context);
static int Pqm4Bench_KemDecapsulateRejectOperation(void *context);
static int Pqm4Bench_SignKeypairOperation(void *context);
static int Pqm4Bench_SignOperation(void *context);
static int Pqm4Bench_VerifyOperation(void *context);
static int Pqm4Bench_VerifyRejectOperation(void *context);

/************************ Public Variables ************************************/

const BenchProvider_t Pqm4Bench_Provider = {
      .name = PQM4_BENCH_PROVIDER_NAME,
      .run = Pqm4Bench_Run,
      .list_cells = Pqm4Bench_ListCells,
};

/************************ Private Functions ***********************************/

static int Pqm4Bench_Run(const BenchProvider_Request_t *const request)
{
   int rows = 0;
   size_t index;

   Bench_SetProvider(PQM4_BENCH_PROVIDER_NAME);
   printk("# registry: %u KEM + %u SIGN scheme(s) in this image\n", (unsigned int)pqc_kem_impl_count,
          (unsigned int)pqc_sign_impl_count);

   for (index = 0U; index < pqc_kem_impl_count; index++) {
      if (Bench_IsAborted()) {
         break; /* a host asked for command mode */
      }

      const struct pqc_kem_impl *const kem = &pqc_kem_impls[index];

      if (Bench_MatchesFilter(request->scheme_filter, kem->name) &&
          Pqm4Bench_IsAnyOperationSelected(request->operation_filter, pqm4_bench_kem_operations,
                                           ARRAY_SIZE(pqm4_bench_kem_operations))) {
         rows += Pqm4Bench_MeasureKem(kem, request);
      }
   }

   for (index = 0U; index < pqc_sign_impl_count; index++) {
      if (Bench_IsAborted()) {
         break; /* a host asked for command mode */
      }

      const struct pqc_sign_impl *const sign = &pqc_sign_impls[index];

      if (Bench_MatchesFilter(request->scheme_filter, sign->name) &&
          Pqm4Bench_IsAnyOperationSelected(request->operation_filter, pqm4_bench_sign_operations,
                                           ARRAY_SIZE(pqm4_bench_sign_operations))) {
         rows += Pqm4Bench_MeasureSign(sign, request);
      }
   }

   return rows;
}

static void Pqm4Bench_ListCells(BenchProvider_CellVisitor_t visitor, void *user_context)
{
   size_t scheme_index;
   size_t operation_index;

   for (scheme_index = 0U; scheme_index < pqc_kem_impl_count; scheme_index++) {
      for (operation_index = 0U; operation_index < ARRAY_SIZE(pqm4_bench_kem_operations); operation_index++) {
         visitor(PQM4_BENCH_PROVIDER_NAME, pqc_kem_impls[scheme_index].name, pqm4_bench_kem_operations[operation_index],
                 user_context);
      }
   }
   for (scheme_index = 0U; scheme_index < pqc_sign_impl_count; scheme_index++) {
      for (operation_index = 0U; operation_index < ARRAY_SIZE(pqm4_bench_sign_operations); operation_index++) {
         visitor(PQM4_BENCH_PROVIDER_NAME, pqc_sign_impls[scheme_index].name,
                 pqm4_bench_sign_operations[operation_index], user_context);
      }
   }
}

/* A scheme with no selected operation is skipped entirely, gate included, so a
 * filtered RUN does not spend seconds proving schemes it will not measure. */
static bool Pqm4Bench_IsAnyOperationSelected(const char *const operation_filter, const char *const *const operations,
                                             size_t operation_count)
{
   size_t index;

   for (index = 0U; index < operation_count; index++) {
      if (Bench_MatchesFilter(operation_filter, operations[index])) {
         return true;
      }
   }
   return false;
}

/**
 * @brief Gate and measure one KEM scheme.
 *
 * @return Number of rows printed (0 if the gate or the setup failed).
 */
static int Pqm4Bench_MeasureKem(const struct pqc_kem_impl *const kem, const BenchProvider_Request_t *const request)
{
   /* Cast away const only for the harness context parameter, which is
	 * void * by contract; the callbacks restore const before any access. */
   void *const context = (void *)(uintptr_t)kem;
   const uint32_t iterations = BenchProvider_ResolveIterations(request, Bench_GetDefaultIterationCount());
   Bench_Stats_t stats;
   int rows = 0;
   int gate_rc;
   int rc;

   gate_rc = Pqm4Bench_GateKem(kem);
   printk("SELFTEST %s (%s) rc=%d\n", (gate_rc == PQM4_BENCH_GATE_OK) ? "PASS" : "FAIL", kem->name, gate_rc);
   if (gate_rc != PQM4_BENCH_GATE_OK) {
      return 0;
   }

   if (Bench_MatchesFilter(request->operation_filter, PQM4_BENCH_OP_KEYGEN)) {
      (void)Bench_RunOperation(kem->name, PQM4_BENCH_OP_KEYGEN, Pqm4Bench_KemKeypairOperation, context, iterations,
                               &stats);
      rows++;
   }

   /* The keygen loop replaced the key pair, so establish a matching pair
	 * and ciphertext before encap/decap, plus a one-bit-tampered copy of the
	 * ciphertext for the implicit-rejection row. The encap loop keeps using
	 * this public key, so the ciphertext it leaves stays valid for sk. */
   rc = kem->keypair(pqm4_bench_public_key_buffer, pqm4_bench_secret_key_buffer);
   if (rc == 0) {
      rc = kem->enc(pqm4_bench_ciphertext_buffer, pqm4_bench_shared_secret_buffer, pqm4_bench_public_key_buffer);
   }
   if (rc != 0) {
      printk("SETUP FAIL (%s re-key) rc=%d\n", kem->name, rc);
      return rows;
   }
   (void)memcpy(pqm4_bench_tampered_ciphertext_buffer, pqm4_bench_ciphertext_buffer, kem->ct_bytes);
   pqm4_bench_tampered_ciphertext_buffer[0] ^= PQM4_BENCH_TAMPER_MASK;

   if (Bench_MatchesFilter(request->operation_filter, PQM4_BENCH_OP_ENCAP)) {
      (void)Bench_RunOperation(kem->name, PQM4_BENCH_OP_ENCAP, Pqm4Bench_KemEncapsulateOperation, context, iterations,
                               &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, PQM4_BENCH_OP_DECAP)) {
      (void)Bench_RunOperation(kem->name, PQM4_BENCH_OP_DECAP, Pqm4Bench_KemDecapsulateOperation, context, iterations,
                               &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, PQM4_BENCH_OP_DECAP_REJECT)) {
      (void)Bench_RunOperation(kem->name, PQM4_BENCH_OP_DECAP_REJECT, Pqm4Bench_KemDecapsulateRejectOperation, context,
                               iterations, &stats);
      rows++;
   }

   return rows;
}

/**
 * @brief Gate and measure one signature scheme.
 *
 * @return Number of rows printed (0 if the gate or the setup failed).
 */
static int Pqm4Bench_MeasureSign(const struct pqc_sign_impl *const sign, const BenchProvider_Request_t *const request)
{
   void *const context = (void *)(uintptr_t)sign;
   const uint32_t iterations = BenchProvider_ResolveIterations(request, Bench_GetDefaultIterationCount());
   Bench_Stats_t stats;
   int rows = 0;
   int gate_rc;
   int rc;

   gate_rc = Pqm4Bench_GateSign(sign);
   printk("SELFTEST %s (%s) rc=%d\n", (gate_rc == PQM4_BENCH_GATE_OK) ? "PASS" : "FAIL", sign->name, gate_rc);
   if (gate_rc != PQM4_BENCH_GATE_OK) {
      return 0;
   }

   if (Bench_MatchesFilter(request->operation_filter, PQM4_BENCH_OP_KEYGEN)) {
      (void)Bench_RunOperation(sign->name, PQM4_BENCH_OP_KEYGEN, Pqm4Bench_SignKeypairOperation, context, iterations,
                               &stats);
      rows++;
   }

   /* The keygen loop replaced the key pair: sign once under the current key
	 * so verify measures a valid pair, and keep a tampered copy for the
	 * rejection row. The sign loop re-signs under this same key, so the
	 * signature it leaves behind stays valid too. */
   rc = sign->keypair(pqm4_bench_public_key_buffer, pqm4_bench_secret_key_buffer);
   if (rc == 0) {
      rc = sign->sign(pqm4_bench_signature_buffer, &pqm4_bench_signature_length_bytes, bench_message_buffer,
                      sizeof(bench_message_buffer), pqm4_bench_secret_key_buffer);
   }
   if (rc != 0) {
      printk("SETUP FAIL (%s re-sign) rc=%d\n", sign->name, rc);
      return rows;
   }
   (void)memcpy(pqm4_bench_tampered_signature_buffer, pqm4_bench_signature_buffer, pqm4_bench_signature_length_bytes);
   pqm4_bench_tampered_signature_buffer[0] ^= PQM4_BENCH_TAMPER_MASK;

   if (Bench_MatchesFilter(request->operation_filter, PQM4_BENCH_OP_SIGN)) {
      (void)Bench_RunOperation(sign->name, PQM4_BENCH_OP_SIGN, Pqm4Bench_SignOperation, context, iterations, &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, PQM4_BENCH_OP_VERIFY)) {
      (void)Bench_RunOperation(sign->name, PQM4_BENCH_OP_VERIFY, Pqm4Bench_VerifyOperation, context, iterations,
                               &stats);
      rows++;
   }
   if (Bench_MatchesFilter(request->operation_filter, PQM4_BENCH_OP_VERIFY_REJECT)) {
      (void)Bench_RunOperation(sign->name, PQM4_BENCH_OP_VERIFY_REJECT, Pqm4Bench_VerifyRejectOperation, context,
                               iterations, &stats);
      rows++;
   }

   return rows;
}

/**
 * @brief Prove one KEM implementation round-trips, and that a tampered
 *        ciphertext decapsulates to a DIFFERENT secret (implicit rejection),
 *        before it is measured.
 *
 * @return PQM4_BENCH_GATE_OK, or the code of the step that failed.
 */
static int Pqm4Bench_GateKem(const struct pqc_kem_impl *const kem)
{
   /* Second and third secrets: both comparisons need their own copy. */
   static uint8_t decapsulated_secret_buffer[PQC_REG_MAX_SS];
   static uint8_t rejected_secret_buffer[PQC_REG_MAX_SS];

   if ((kem == NULL) || (kem->ss_bytes > sizeof(decapsulated_secret_buffer)) ||
       (kem->ct_bytes > sizeof(pqm4_bench_ciphertext_buffer))) {
      /* Registry declares objects larger than the static buffers can
		 * hold; refuse rather than overflow. */
      return PQM4_BENCH_GATE_KEM_SECRET_MISMATCH;
   }
   if (kem->keypair(pqm4_bench_public_key_buffer, pqm4_bench_secret_key_buffer) != 0) {
      return PQM4_BENCH_GATE_KEM_KEYPAIR_FAILED;
   }
   if (kem->enc(pqm4_bench_ciphertext_buffer, pqm4_bench_shared_secret_buffer, pqm4_bench_public_key_buffer) != 0) {
      return PQM4_BENCH_GATE_KEM_ENCAPSULATE_FAILED;
   }
   if (kem->dec(decapsulated_secret_buffer, pqm4_bench_ciphertext_buffer, pqm4_bench_secret_key_buffer) != 0) {
      return PQM4_BENCH_GATE_KEM_DECAPSULATE_FAILED;
   }
   /* Plain memcmp is adequate: both secrets are locally generated test data,
	 * so there is no timing signal an attacker could observe. */
   if (memcmp(pqm4_bench_shared_secret_buffer, decapsulated_secret_buffer, kem->ss_bytes) != 0) {
      return PQM4_BENCH_GATE_KEM_SECRET_MISMATCH;
   }

   (void)memcpy(pqm4_bench_tampered_ciphertext_buffer, pqm4_bench_ciphertext_buffer, kem->ct_bytes);
   pqm4_bench_tampered_ciphertext_buffer[0] ^= PQM4_BENCH_TAMPER_MASK;
   if ((kem->dec(rejected_secret_buffer, pqm4_bench_tampered_ciphertext_buffer, pqm4_bench_secret_key_buffer) != 0) ||
       (memcmp(rejected_secret_buffer, decapsulated_secret_buffer, kem->ss_bytes) == 0)) {
      /* ML-KEM never errors on a bad ciphertext: it must return 0 and
		 * a pseudo-random secret. Anything else means the decap-reject
		 * row would not measure the rejection path. */
      return PQM4_BENCH_GATE_KEM_REJECT_NOT_IMPLICIT;
   }

   return PQM4_BENCH_GATE_OK;
}

/**
 * @brief Prove one signature implementation accepts a valid signature and
 *        rejects a tampered one before it is measured.
 *
 * @return PQM4_BENCH_GATE_OK, or the code of the step that failed.
 */
static int Pqm4Bench_GateSign(const struct pqc_sign_impl *const sign)
{
   size_t signature_length_bytes = 0U;

   if ((sign == NULL) || (sign->sig_bytes > sizeof(pqm4_bench_signature_buffer))) {
      return PQM4_BENCH_GATE_SIGN_LENGTH_INVALID;
   }
   if (sign->keypair(pqm4_bench_public_key_buffer, pqm4_bench_secret_key_buffer) != 0) {
      return PQM4_BENCH_GATE_SIGN_KEYPAIR_FAILED;
   }
   if (sign->sign(pqm4_bench_signature_buffer, &signature_length_bytes, bench_message_buffer,
                  sizeof(bench_message_buffer), pqm4_bench_secret_key_buffer) != 0) {
      return PQM4_BENCH_GATE_SIGN_SIGN_FAILED;
   }
   if ((signature_length_bytes == 0U) || (signature_length_bytes > sign->sig_bytes)) {
      return PQM4_BENCH_GATE_SIGN_LENGTH_INVALID;
   }
   if (sign->verify(pqm4_bench_signature_buffer, signature_length_bytes, bench_message_buffer,
                    sizeof(bench_message_buffer), pqm4_bench_public_key_buffer) != 0) {
      return PQM4_BENCH_GATE_SIGN_REJECTED_VALID;
   }

   /* Flipping one bit must make verification fail. Without this a stubbed
	 * or short-circuiting verify would pass the gate and then be reported as
	 * an implausibly fast "verify". */
   pqm4_bench_signature_buffer[0] ^= PQM4_BENCH_TAMPER_MASK;
   if (sign->verify(pqm4_bench_signature_buffer, signature_length_bytes, bench_message_buffer,
                    sizeof(bench_message_buffer), pqm4_bench_public_key_buffer) == 0) {
      pqm4_bench_signature_buffer[0] ^= PQM4_BENCH_TAMPER_MASK;
      return PQM4_BENCH_GATE_SIGN_ACCEPTED_TAMPERED;
   }
   pqm4_bench_signature_buffer[0] ^= PQM4_BENCH_TAMPER_MASK;

   pqm4_bench_signature_length_bytes = signature_length_bytes;
   return PQM4_BENCH_GATE_OK;
}

/* The operation callbacks below run inside the measured window, so they contain
 * nothing but the call under test. The assertions compile out unless
 * CONFIG_ASSERT (conf/debug.conf), so they cost nothing in a measured build. */

static int Pqm4Bench_KemKeypairOperation(void *context)
{
   const struct pqc_kem_impl *const kem = (const struct pqc_kem_impl *)context;

   __ASSERT_NO_MSG(kem != NULL);
   return kem->keypair(pqm4_bench_public_key_buffer, pqm4_bench_secret_key_buffer);
}

static int Pqm4Bench_KemEncapsulateOperation(void *context)
{
   const struct pqc_kem_impl *const kem = (const struct pqc_kem_impl *)context;

   __ASSERT_NO_MSG(kem != NULL);
   return kem->enc(pqm4_bench_ciphertext_buffer, pqm4_bench_shared_secret_buffer, pqm4_bench_public_key_buffer);
}

static int Pqm4Bench_KemDecapsulateOperation(void *context)
{
   const struct pqc_kem_impl *const kem = (const struct pqc_kem_impl *)context;

   __ASSERT_NO_MSG(kem != NULL);
   return kem->dec(pqm4_bench_shared_secret_buffer, pqm4_bench_ciphertext_buffer, pqm4_bench_secret_key_buffer);
}

/* Implicit rejection: ML-KEM's decapsulation of a tampered ciphertext returns 0
 * with a pseudo-random secret, after re-encrypting and comparing - the gate
 * already proved the secret differs. */
static int Pqm4Bench_KemDecapsulateRejectOperation(void *context)
{
   const struct pqc_kem_impl *const kem = (const struct pqc_kem_impl *)context;

   __ASSERT_NO_MSG(kem != NULL);
   return kem->dec(pqm4_bench_shared_secret_buffer, pqm4_bench_tampered_ciphertext_buffer,
                   pqm4_bench_secret_key_buffer);
}

static int Pqm4Bench_SignKeypairOperation(void *context)
{
   const struct pqc_sign_impl *const sign = (const struct pqc_sign_impl *)context;

   __ASSERT_NO_MSG(sign != NULL);
   return sign->keypair(pqm4_bench_public_key_buffer, pqm4_bench_secret_key_buffer);
}

static int Pqm4Bench_SignOperation(void *context)
{
   const struct pqc_sign_impl *const sign = (const struct pqc_sign_impl *)context;

   __ASSERT_NO_MSG(sign != NULL);
   return sign->sign(pqm4_bench_signature_buffer, &pqm4_bench_signature_length_bytes, bench_message_buffer,
                     sizeof(bench_message_buffer), pqm4_bench_secret_key_buffer);
}

static int Pqm4Bench_VerifyOperation(void *context)
{
   const struct pqc_sign_impl *const sign = (const struct pqc_sign_impl *)context;

   __ASSERT_NO_MSG(sign != NULL);
   return sign->verify(pqm4_bench_signature_buffer, pqm4_bench_signature_length_bytes, bench_message_buffer,
                       sizeof(bench_message_buffer), pqm4_bench_public_key_buffer);
}

/* Returns 0 only when the tampered signature is correctly REJECTED, so a
 * failing row always means a real problem. The inverted comparison is one
 * branch inside the window, negligible beside a verification. */
static int Pqm4Bench_VerifyRejectOperation(void *context)
{
   const struct pqc_sign_impl *const sign = (const struct pqc_sign_impl *)context;
   int rc;

   __ASSERT_NO_MSG(sign != NULL);
   rc = sign->verify(pqm4_bench_tampered_signature_buffer, pqm4_bench_signature_length_bytes, bench_message_buffer,
                     sizeof(bench_message_buffer), pqm4_bench_public_key_buffer);
   return (rc != 0) ? 0 : PQM4_BENCH_ERROR_TAMPER_ACCEPTED;
}
