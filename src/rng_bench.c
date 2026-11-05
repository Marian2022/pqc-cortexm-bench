/*******************************************************************************
 * File name:   rng_bench.c
 *
 * Description: RngBench - one 32-byte draw from every entropy path the image
 *              carries, through the shared harness.
 *
 *              32 bytes because it is the unit the lattice schemes consume:
 *              ML-KEM keygen draws 64 B (d || z), encapsulation 32 B (m),
 *              ML-DSA keygen 32 B (seed) and hedged signing 32 B (rnd). The
 *              host multiplies these rows by those counts to report the RNG
 *              share of each operation.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "rng_bench.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/drivers/entropy.h>
#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/printk.h>

#include "bench.h"
#include "image_features.h"

#if PQC_FEATURE_WOLF
#include "wolf_bench.h"
#endif
#if PQC_FEATURE_CLASSIC
#include <psa/crypto.h>
#endif

/************************ Defines *********************************************/

#define RNG_BENCH_PROVIDER_NAME "rng"
#define RNG_BENCH_OP_GEN32      "gen32"
#define RNG_BENCH_DRAW_BYTES    32U

/************************ Types ***********************************************/

typedef struct {
   const char *scheme_name;
   Bench_OperationFunction_t operation_function;
   /* Optional one-off setup outside the window; returns 0 when usable. */
   int (*prepare_function)(void **const context);
} RngBench_Source_t;

/************************ Private Variables ***********************************/

static uint8_t rng_bench_output_buffer[RNG_BENCH_DRAW_BYTES];

#if DT_HAS_CHOSEN(zephyr_entropy)
static const struct device *const rng_bench_entropy_device = DEVICE_DT_GET(DT_CHOSEN(zephyr_entropy));
#endif

/************************ Private Function Declarations ***********************/

static int RngBench_Run(const BenchProvider_Request_t *const request);
static void RngBench_ListCells(BenchProvider_CellVisitor_t visitor, void *user_context);
static int RngBench_CsprngOperation(void *context);
#if DT_HAS_CHOSEN(zephyr_entropy)
static int RngBench_PrepareTrng(void **const context);
static int RngBench_TrngOperation(void *context);
#endif
#if PQC_FEATURE_WOLF
static int RngBench_PrepareWolfcrypt(void **const context);
static int RngBench_WolfcryptOperation(void *context);
#endif
#if PQC_FEATURE_CLASSIC
static int RngBench_PreparePsa(void **const context);
static int RngBench_PsaOperation(void *context);
#endif

/************************ Private Variables (table) ***************************/

static const RngBench_Source_t rng_bench_sources[] = {
      {"zephyr-csprng", RngBench_CsprngOperation, NULL},
#if DT_HAS_CHOSEN(zephyr_entropy)
      {"stm32-trng", RngBench_TrngOperation, RngBench_PrepareTrng},
#endif
#if PQC_FEATURE_WOLF
      {"wolfcrypt-drbg", RngBench_WolfcryptOperation, RngBench_PrepareWolfcrypt},
#endif
#if PQC_FEATURE_CLASSIC
      {"psa-drbg", RngBench_PsaOperation, RngBench_PreparePsa},
#endif
};

/************************ Public Variables ************************************/

const BenchProvider_t RngBench_Provider = {
      .name = RNG_BENCH_PROVIDER_NAME,
      .run = RngBench_Run,
      .list_cells = RngBench_ListCells,
};

/************************ Private Functions ***********************************/

static int RngBench_Run(const BenchProvider_Request_t *const request)
{
   const uint32_t iterations = BenchProvider_ResolveIterations(request, Bench_GetDefaultIterationCount());
   Bench_Stats_t stats;
   int rows = 0;
   size_t index;

   if (!Bench_MatchesFilter(request->operation_filter, RNG_BENCH_OP_GEN32)) {
      return 0;
   }

   Bench_SetProvider(RNG_BENCH_PROVIDER_NAME);

#if defined(CONFIG_ENTROPY_DEVICE_RANDOM_GENERATOR) && defined(CONFIG_HARDWARE_DEVICE_CS_GENERATOR)
   /* Two labels, one source. With these two symbols set, Zephyr implements
	 * sys_csrand_get() by calling the entropy driver directly - there is no
	 * software DRBG in between - so `zephyr-csprng` and `stm32-trng` measure
	 * the SAME code path and their rows are expected to agree to within noise.
	 *
	 * Said out loud because two rows that look independent and are not would
	 * otherwise read as a comparison of entropy sources (thesis objective O5)
	 * when they are one source measured twice. To make them genuinely
	 * different, put a DRBG behind sys_csrand_get - that is also the more
	 * typical IoT arrangement, with the TRNG reseeding a deterministic
	 * generator rather than being drawn from directly. */
   printk("# note: CONFIG_ENTROPY_DEVICE_RANDOM_GENERATOR + "
          "CONFIG_HARDWARE_DEVICE_CS_GENERATOR - zephyr-csprng IS the entropy "
          "device, so it and stm32-trng are one source, not two\n");
#endif

   for (index = 0U; index < ARRAY_SIZE(rng_bench_sources); index++) {
      const RngBench_Source_t *const source = &rng_bench_sources[index];
      void *context = NULL;
      int rc = 0;

      if (!Bench_MatchesFilter(request->scheme_filter, source->scheme_name)) {
         continue;
      }
      if (source->prepare_function != NULL) {
         rc = source->prepare_function(&context);
      }
      /* Gate: one draw must succeed before the source is measured. */
      if (rc == 0) {
         rc = source->operation_function(context);
      }
      printk("SELFTEST %s (%s) rc=%d\n", (rc == 0) ? "PASS" : "FAIL", source->scheme_name, rc);
      if (rc != 0) {
         continue;
      }

      if (Bench_WasRowPrinted(Bench_RunOperation(source->scheme_name, RNG_BENCH_OP_GEN32, source->operation_function,
                                                 context, iterations, &stats))) {
         rows++;
      }
   }

   return rows;
}

static void RngBench_ListCells(BenchProvider_CellVisitor_t visitor, void *user_context)
{
   size_t index;

   for (index = 0U; index < ARRAY_SIZE(rng_bench_sources); index++) {
      visitor(RNG_BENCH_PROVIDER_NAME, rng_bench_sources[index].scheme_name, RNG_BENCH_OP_GEN32, user_context);
   }
}

static int RngBench_CsprngOperation(void *context)
{
   ARG_UNUSED(context);
   return sys_csrand_get(rng_bench_output_buffer, sizeof(rng_bench_output_buffer));
}

#if DT_HAS_CHOSEN(zephyr_entropy)
static int RngBench_PrepareTrng(void **const context)
{
   ARG_UNUSED(context);
   return device_is_ready(rng_bench_entropy_device) ? 0 : -ENODEV;
}

/* Raw hardware entropy. May block while the TRNG refills - which is exactly
 * the behaviour a p99 on the rows that draw from it can inherit. */
static int RngBench_TrngOperation(void *context)
{
   ARG_UNUSED(context);
   return entropy_get_entropy(rng_bench_entropy_device, rng_bench_output_buffer,
                              (uint16_t)sizeof(rng_bench_output_buffer));
}
#endif

#if PQC_FEATURE_WOLF
static int RngBench_PrepareWolfcrypt(void **const context)
{
   WC_RNG *rng = NULL;
   int rc = WolfBench_GetRng(&rng);

   *context = rng;
   return rc;
}

static int RngBench_WolfcryptOperation(void *context)
{
   return wc_RNG_GenerateBlock((WC_RNG *)context, rng_bench_output_buffer, (word32)sizeof(rng_bench_output_buffer));
}
#endif

#if PQC_FEATURE_CLASSIC
static int RngBench_PreparePsa(void **const context)
{
   ARG_UNUSED(context);
   return (int)psa_crypto_init();
}

static int RngBench_PsaOperation(void *context)
{
   ARG_UNUSED(context);
   return (int)psa_generate_random(rng_bench_output_buffer, sizeof(rng_bench_output_buffer));
}
#endif
