/* SPDX-License-Identifier: Apache-2.0 */
#ifndef COMPARE_PQC_BENCH_H_
#define COMPARE_PQC_BENCH_H_

#include <stdint.h>
#include <stddef.h>

/* One measured cryptographic operation (e.g. "ml-kem-768 encap"). */
typedef int (*bench_op_fn)(void *ctx);

/* Aggregate stats over N iterations of one op. */
struct bench_stats {
	const char *scheme;   /* e.g. "ml-kem-768"        */
	const char *op;       /* e.g. "encap"             */
	uint32_t iterations;
	uint64_t cycles_median;
	uint64_t cycles_min;
	uint64_t cycles_max;
	uint32_t stack_bytes; /* high-water for this op   */
	int last_rc;          /* rc of the last call      */
};

/* Enable DWT CYCCNT once at startup. */
void bench_init(void);

/* Raw 32-bit cycle counter (wraps at 2^32 ~= 8.9 s @ 480 MHz). */
static inline uint32_t bench_cyccnt(void);

/*
 * Run `op` `iters` times, toggling the trigger GPIO around each call, and fill
 * `out`. Prints one CSV row: scheme,op,iters,median,min,max,stack,rc.
 */
void bench_run(const char *scheme, const char *op, bench_op_fn op_fn, void *ctx,
	       uint32_t iters, struct bench_stats *out);

/* CSV header, printed once at boot. */
void bench_print_header(void);

#endif /* COMPARE_PQC_BENCH_H_ */
