/* SPDX-License-Identifier: Apache-2.0
 *
 * Benchmark harness: DWT cycle counting + trigger GPIO + CSV output.
 * Shared by PQC (pqm4) and classical (Mbed TLS) ops so numbers are apples-to-apples.
 */

#include "bench.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/drivers/gpio.h>

/* ---- DWT cycle counter (Cortex-M CoreDebug + DWT) ---- */
#define DWT_CTRL   (*(volatile uint32_t *)0xE0001000u)
#define DWT_CYCCNT (*(volatile uint32_t *)0xE0001004u)
#define DEMCR      (*(volatile uint32_t *)0xE000EDFCu)
#define DEMCR_TRCENA     (1u << 24)
#define DWT_CTRL_CYCCNTENA (1u << 0)

static inline uint32_t bench_cyccnt(void)
{
	return DWT_CYCCNT;
}

/* Optional bench-trigger GPIO (see boards/*.overlay). Absent -> no-op. */
#define BENCH_TRIGGER_NODE DT_ALIAS(bench_trigger)
#if DT_NODE_EXISTS(BENCH_TRIGGER_NODE)
static const struct gpio_dt_spec trig =
	GPIO_DT_SPEC_GET(BENCH_TRIGGER_NODE, gpios);
#define HAVE_TRIGGER 1
#else
#define HAVE_TRIGGER 0
#endif

void bench_init(void)
{
	DEMCR |= DEMCR_TRCENA;
	DWT_CYCCNT = 0;
	DWT_CTRL |= DWT_CTRL_CYCCNTENA;

#if HAVE_TRIGGER
	if (gpio_is_ready_dt(&trig)) {
		gpio_pin_configure_dt(&trig, GPIO_OUTPUT_INACTIVE);
	}
#endif
}

static inline void trig_set(int on)
{
#if HAVE_TRIGGER
	gpio_pin_set_dt(&trig, on);
#else
	ARG_UNUSED(on);
#endif
}

/* Insertion-sort median for small N (N up to a few thousand samples). */
static uint64_t median_u64(uint64_t *a, uint32_t n)
{
	for (uint32_t i = 1; i < n; i++) {
		uint64_t k = a[i];
		int32_t j = (int32_t)i - 1;
		while (j >= 0 && a[j] > k) {
			a[j + 1] = a[j];
			j--;
		}
		a[j + 1] = k;
	}
	return (n & 1u) ? a[n / 2] : (a[n / 2 - 1] + a[n / 2]) / 2;
}

/* Bounded on-stack sample buffer; larger runs clamp to this and stream stats. */
#define BENCH_MAX_SAMPLES 1024

void bench_run(const char *scheme, const char *op, bench_op_fn op_fn, void *ctx,
	       uint32_t iters, struct bench_stats *out)
{
	static uint64_t samples[BENCH_MAX_SAMPLES];
	uint32_t n = (iters > BENCH_MAX_SAMPLES) ? BENCH_MAX_SAMPLES : iters;
	uint64_t mn = UINT64_MAX, mx = 0;
	int rc = 0;

	for (uint32_t i = 0; i < n; i++) {
		uint32_t t0, t1;

		trig_set(1);
		t0 = bench_cyccnt();
		rc = op_fn(ctx);
		t1 = bench_cyccnt();
		trig_set(0);

		/* 32-bit unsigned diff handles a single wrap correctly. */
		uint64_t d = (uint32_t)(t1 - t0);
		samples[i] = d;
		if (d < mn) {
			mn = d;
		}
		if (d > mx) {
			mx = d;
		}
		if (rc != 0) {
			break;
		}
	}

	out->scheme = scheme;
	out->op = op;
	out->iterations = n;
	out->cycles_median = median_u64(samples, n);
	out->cycles_min = mn;
	out->cycles_max = mx;
	out->stack_bytes = 0; /* filled by caller via k_thread_stack_space_get if desired */
	out->last_rc = rc;

	printk("%s,%s,%u,%llu,%llu,%llu,%u,%d\n", scheme, op, out->iterations,
	       out->cycles_median, out->cycles_min, out->cycles_max,
	       out->stack_bytes, out->last_rc);
}

void bench_print_header(void)
{
	printk("scheme,op,iters,cyc_median,cyc_min,cyc_max,stack_bytes,rc\n");
}
