/*******************************************************************************
 * File name:   main.c
 *
 * Description: App - the bench runner entry point.
 *
 *              One code path for every image. images.json decides which
 *              providers an image carries (-DIMAGE=<name>); every scheme inside
 *              a provider is chosen at run time, by the autorun sequence or by
 *              the host over the UART command loop (src/command.h). There is
 *              no per-scheme build.
 *
 *              The KAT image is the exception in behaviour, not in structure:
 *              its randombytes() is scripted, so it runs known-answer tests and
 *              never benchmarks.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "bench.h"
#include "bench_provider.h"
#include "command.h"
#include "image_features.h"
#include "rng_bench.h"

#if PQC_FEATURE_PQM4
#include "pqm4_bench.h"
#endif
#if PQC_FEATURE_WOLF
#include "wolf_bench.h"
#endif
#if PQC_FEATURE_CLASSIC
#include "baseline_classic.h"
#endif
#if PQC_FEATURE_NET
#include "net_bench.h"
#endif
#if PQC_FEATURE_HANDSHAKE
#include "handshake.h"
#endif
#if PQC_FEATURE_LEDS
#include "led_play.h"
#endif
#if PQC_FEATURE_KAT
#include "kat_classic.h"
#if defined(CONFIG_PQM4_GLUE_RNG_SURF)
#include "surfkat.h"
#else
#include "nistkat.h"
#endif
#endif

/************************ Private Variables ***********************************/

/* Autorun order is fixed so two captures from different days line up row for
 * row: pqm4 first (the reference implementation), wolfCrypt against it, the
 * classical baselines that quantify the cost of transition, the RNG rows that
 * let the share of each of those be computed, then the transport - after the
 * crypto rows because it depends on a reachable peer and must not delay them
 * if there is none - and finally the handshake, which builds on both the
 * crypto and the transport and so must run after both. The KAT image
 * measures nothing, so it has no providers. */
static const BenchProvider_t *const app_providers[] = {
#if !PQC_FEATURE_KAT
#if PQC_FEATURE_PQM4
      &Pqm4Bench_Provider,
#endif
#if PQC_FEATURE_WOLF
      &WolfBench_Provider,
#endif
#if PQC_FEATURE_CLASSIC
      &BaselineClassic_Provider,
#endif
#if PQC_FEATURE_ANY_CRYPTO
      &RngBench_Provider,
#endif
#if PQC_FEATURE_NET
      &NetBench_Provider,
#endif
#if PQC_FEATURE_HANDSHAKE
      &HandshakeBench_Provider,
#endif
#endif     /* !PQC_FEATURE_KAT */
      NULL /* keeps the array non-empty; never counted */
};

/************************ Private Function Declarations ***********************/

static void App_RunAll(uint32_t iteration_count);

#if PQC_FEATURE_KAT
static int App_RunKnownAnswerTests(void);
#endif

/************************ Public Functions ************************************/

int main(void)
{
   const Command_Config_t command_config = {
         .providers = app_providers,
         .provider_count = ARRAY_SIZE(app_providers) - 1U,
         .autorun = App_RunAll,
#if PQC_FEATURE_KAT
         .known_answer_tests = App_RunKnownAnswerTests,
#else
         .known_answer_tests = NULL,
#endif
   };

   /* Parsed by host/pqbench/device.py (BANNER_RE) to confirm the board is
	 * running the image that was requested. */
   printk("\n=== pqc-cortexm-bench | image=%s ===\n", PQC_IMAGE_NAME);

   /* A missing trigger GPIO only costs external energy capture. */
   (void)Bench_Initialize();
   Bench_PrintBoardConfiguration();

   /* A stalled counter zeroes every row; keep going so the warning is
	 * visible in the capture. */
   (void)Bench_VerifyCycleCounter();

#if PQC_FEATURE_NET
   /* Before any crypto row: keep the network stack idle until the
	 * transport rows run. */
   NetBench_Prepare();
#endif

#if PQC_FEATURE_LEDS
   LedPlay_Run(); /* board smoke test; loops until reset */
#endif

   Bench_PrintCsvHeader();

   /* Serves the boot window, the autorun and then commands forever; prints
	 * the "=== done ===" sentinel after every autorun and every BYE. */
   Command_Run(&command_config);
   return 0;
}

/************************ Private Functions ***********************************/

/* The full sequence: every provider, every cell. iteration_count 0 keeps each
 * operation's own default. */
static void App_RunAll(uint32_t iteration_count)
{
   const BenchProvider_Request_t request = {
         .scheme_filter = NULL,
         .operation_filter = NULL,
         .iteration_count = iteration_count,
   };
   size_t index;

#if PQC_FEATURE_KAT
   ARG_UNUSED(request);
   ARG_UNUSED(index);
   (void)App_RunKnownAnswerTests();
#else
   printk("# image: %s - %u provider(s)\n", PQC_IMAGE_NAME, (unsigned int)(ARRAY_SIZE(app_providers) - 1U));
   for (index = 0U; index < (ARRAY_SIZE(app_providers) - 1U); index++) {
      /* Each provider prints its own rows and diagnostics; a provider
		 * that cannot start (no link, no entropy) must not stop the rest. */
      (void)app_providers[index]->run(&request);
   }
#endif
}

#if PQC_FEATURE_KAT
/* Correctness only. The scripted RNG must be the ONLY consumer of randombytes()
 * while these run, which is why this image registers no benchmark provider.
 * Returns 0 when every vector matched. */
static int App_RunKnownAnswerTests(void)
{
   int pqc_rc;
   int classic_rc;

#if defined(CONFIG_PQM4_GLUE_RNG_SURF)
   pqc_rc = SurfKat_Run();
#else
   pqc_rc = NistKat_Run();
#endif
   classic_rc = KatClassic_Run();

   printk("KAT SUMMARY %s (pqc rc=%d, classic rc=%d)\n", ((pqc_rc == 0) && (classic_rc == 0)) ? "PASS" : "FAIL", pqc_rc,
          classic_rc);
   return ((pqc_rc == 0) && (classic_rc == 0)) ? 0 : -1;
}
#endif
