/*******************************************************************************
 * File name:   bench_provider.h
 *
 * Description: BenchProvider - the contract every measured implementation
 *              (pqm4, wolfCrypt, Mbed TLS PSA, RNG, TCP transport) exposes, so
 *              the autorun sequence and the UART command loop drive them all
 *              the same way.
 *
 *              A provider owns its correctness gates and its setup; the
 *              caller only chooses which cells (scheme x operation) to measure
 *              and how many iterations each gets.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_BENCH_PROVIDER_H_
#define COMPARE_PQC_BENCH_PROVIDER_H_

/************************ Includes ********************************************/

#include <stdint.h>

/************************ Types ***********************************************/

typedef struct {
   /* NULL, "" or "*" = every scheme / operation of the provider. */
   const char *scheme_filter;
   const char *operation_filter;
   /* 0 = each operation's own default (e.g. one RSA-2048 keygen sample);
	 * anything else is used for every selected operation. */
   uint32_t iteration_count;
} BenchProvider_Request_t;

typedef void (*BenchProvider_CellVisitor_t)(const char *provider_name, const char *scheme_name,
                                            const char *operation_name, void *user_context);

typedef struct {
   const char *name;
   /* Gate and measure every selected cell, printing one CSV row per
	 * cell. Returns the number of rows printed, or a negative value if the
	 * provider could not start at all (no entropy, no link, ...). A scheme
	 * that fails its gate is skipped and reported, not counted as an error. */
   int (*run)(const BenchProvider_Request_t *const request);
   /* Visit every (scheme, operation) cell this provider can measure. */
   void (*list_cells)(BenchProvider_CellVisitor_t visitor, void *user_context);
} BenchProvider_t;

/************************ Public Functions ************************************/

/* The iteration count to use for one operation. */
static inline uint32_t BenchProvider_ResolveIterations(const BenchProvider_Request_t *const request,
                                                       uint32_t default_count)
{
   return (request->iteration_count != 0U) ? request->iteration_count : default_count;
}

#endif /* COMPARE_PQC_BENCH_PROVIDER_H_ */
