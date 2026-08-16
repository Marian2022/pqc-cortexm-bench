/* SPDX-License-Identifier: Apache-2.0 */
#ifndef COMPARE_PQC_BENCH_H_
#define COMPARE_PQC_BENCH_H_

#include <stdint.h>
#include <stddef.h>

/* One measured cryptographic operation (e.g. "ml-kem-768 encap"). */
typedef int (*bench_op_fn)(void *ctx);

/*
 * Board/measurement context, read once at boot so every CSV row is
 * self-describing (reproducibility rule: a table cell is meaningless without
 * the clock and cache state it was measured under).
 */
struct bench_config {
	uint32_t cpu_hz;          /* sys_clock_hw_cycles_per_sec() == CPU clock */
	uint8_t  icache_hw;       /* SCB->CCR.IC - the authoritative cache state */
	uint8_t  dcache_hw;       /* SCB->CCR.DC (Kconfig can disagree, see #45739) */
	uint8_t  icache_kconfig;  /* IS_ENABLED(CONFIG_ICACHE) */
	uint8_t  dcache_kconfig;  /* IS_ENABLED(CONFIG_DCACHE) */
	uint8_t  flash_ws;        /* FLASH_ACR latency (wait states) */
	uint16_t dev_id;          /* DBGMCU IDCODE device id */
	uint16_t rev_id;          /* DBGMCU IDCODE revision id */
};

/* Aggregate stats over N iterations of one op (all cycle counts). */
struct bench_stats {
	const char *scheme;   /* e.g. "ml-kem-768" */
	const char *op;       /* e.g. "encap"      */
	uint32_t iterations;
	uint64_t cycles_min;
	uint64_t cycles_mean;
	uint64_t cycles_p50;  /* median */
	uint64_t cycles_p95;
	uint64_t cycles_p99;
	uint64_t cycles_max;
	uint32_t cv_ppm;      /* coefficient of variation, parts per million */
	uint64_t cycles_first;/* first (cold-cache) iteration, reported separately */
	uint32_t stack_bytes; /* main-thread stack high-water after the run */
	int last_rc;
};

/* Enable DWT CYCCNT and the trigger GPIO, and read the board config. */
void bench_init(void);

/* Fill `c` from the live hardware (SCB->CCR, DBGMCU, FLASH_ACR, clock). */
void bench_config_read(struct bench_config *c);

/* Print the stored config as a single '#'-prefixed banner line (host parsers
 * skip '#'). Warns if CONFIG_DCACHE=y but the cache is actually off in HW. */
void bench_config_print(void);

/*
 * Sanity gate run before benching: verifies the DWT cycle counter actually
 * advances (catches the all-zero-timing bug, Zephyr #30322). Returns 0 if the
 * board is fit to produce results, nonzero (and prints a WARNING) otherwise.
 */
int bench_selftest(void);

/*
 * Run `op` `iters` times, toggling the trigger GPIO around each call, and fill
 * `out`. Prints one self-describing CSV row (see bench_print_header). Note:
 * interrupts are NOT locked around the op - most PQC ops draw entropy through a
 * driver that may block on an IRQ, so locking risks a deadlock; `min` is the
 * perturbation-free number and is reported alongside the distribution.
 */
void bench_run(const char *scheme, const char *op, bench_op_fn op_fn, void *ctx,
	       uint32_t iters, struct bench_stats *out);

/* CSV header, printed once at boot. */
void bench_print_header(void);

#endif /* COMPARE_PQC_BENCH_H_ */
