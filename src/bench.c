/* SPDX-License-Identifier: Apache-2.0
 *
 * Benchmark harness: DWT cycle counting + trigger GPIO + self-describing CSV.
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

/* ---- Config sources (STM32H7 / Cortex-M7) ---- */
#define SCB_CCR       (*(volatile uint32_t *)0xE000ED14u)
#define SCB_CCR_IC    (1u << 17)
#define SCB_CCR_DC    (1u << 16)
/* STM32H7 DBGMCU is at 0x5C001000 (RM0433); 0xE0042000 is the F1/F4 address
 * and reads 0 here. dev_id in bits[11:0] (0x450 = H742/743/750/753), rev in
 * bits[31:16]. */
#define DBGMCU_IDCODE (*(volatile uint32_t *)0x5C001000u)
#define FLASH_ACR     (*(volatile uint32_t *)0x52002000u)

static struct bench_config g_cfg;

static inline uint32_t bench_cyccnt(void)
{
	return DWT_CYCCNT;
}

/* Optional bench-trigger GPIO (see the board overlay). Absent -> no-op. */
#define BENCH_TRIGGER_NODE DT_ALIAS(bench_trigger)
#if DT_NODE_EXISTS(BENCH_TRIGGER_NODE)
static const struct gpio_dt_spec trig =
	GPIO_DT_SPEC_GET(BENCH_TRIGGER_NODE, gpios);
#define HAVE_TRIGGER 1
#else
#define HAVE_TRIGGER 0
#endif

void bench_config_read(struct bench_config *c)
{
	uint32_t id = DBGMCU_IDCODE;

	c->cpu_hz         = (uint32_t)sys_clock_hw_cycles_per_sec();
	c->icache_hw      = (SCB_CCR & SCB_CCR_IC) ? 1u : 0u;
	c->dcache_hw      = (SCB_CCR & SCB_CCR_DC) ? 1u : 0u;
	c->icache_kconfig = IS_ENABLED(CONFIG_ICACHE) ? 1u : 0u;
	c->dcache_kconfig = IS_ENABLED(CONFIG_DCACHE) ? 1u : 0u;
	c->flash_ws       = (uint8_t)(FLASH_ACR & 0xFu);
	c->dev_id         = (uint16_t)(id & 0xFFFu);
	c->rev_id         = (uint16_t)((id >> 16) & 0xFFFFu);
}

void bench_config_print(void)
{
	printk("# board: cpu=%u Hz icache=%u(cfg %u) dcache=%u(cfg %u) "
	       "flash_ws=%u dev=0x%03x rev=0x%04x\n",
	       g_cfg.cpu_hz, g_cfg.icache_hw, g_cfg.icache_kconfig,
	       g_cfg.dcache_hw, g_cfg.dcache_kconfig, g_cfg.flash_ws,
	       g_cfg.dev_id, g_cfg.rev_id);
	if (g_cfg.dcache_kconfig && !g_cfg.dcache_hw) {
		printk("# WARNING: CONFIG_DCACHE=y but SCB.CCR.DC=0 "
		       "(Zephyr #45739) - D-cache is OFF in hardware\n");
	}
}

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
	bench_config_read(&g_cfg);
}

int bench_selftest(void)
{
	uint32_t a = bench_cyccnt();

	for (volatile int i = 0; i < 1000; i++) {
		/* burn cycles */
	}
	uint32_t b = bench_cyccnt();

	if (b == a) {
		printk("# WARNING: DWT CYCCNT not advancing (Zephyr #30322) "
		       "- timing results from this build are invalid\n");
		return 1;
	}
	return 0;
}

static inline void trig_set(int on)
{
#if HAVE_TRIGGER
	gpio_pin_set_dt(&trig, on);
#else
	ARG_UNUSED(on);
#endif
}

/* In-place insertion sort for small N (up to BENCH_MAX_SAMPLES). */
static void sort_u64(uint64_t *a, uint32_t n)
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
}

/* Integer sqrt (avoids pulling in float just for the CV). */
static uint64_t isqrt_u64(uint64_t x)
{
	uint64_t r = 0;
	uint64_t b = 1ULL << 62;

	while (b > x) {
		b >>= 2;
	}
	while (b) {
		if (x >= r + b) {
			x -= r + b;
			r = (r >> 1) + b;
		} else {
			r >>= 1;
		}
		b >>= 2;
	}
	return r;
}

/* Main-thread stack high-water (needs CONFIG_INIT_STACKS + THREAD_STACK_INFO). */
static uint32_t stack_used_bytes(void)
{
	size_t unused = 0;

	if (k_thread_stack_space_get(k_current_get(), &unused) == 0) {
		if (CONFIG_MAIN_STACK_SIZE > unused) {
			return (uint32_t)(CONFIG_MAIN_STACK_SIZE - unused);
		}
	}
	return 0;
}

/* Bounded on-stack sample buffer; larger runs clamp to this. */
#define BENCH_MAX_SAMPLES 1024

void bench_run(const char *scheme, const char *op, bench_op_fn op_fn, void *ctx,
	       uint32_t iters, struct bench_stats *out)
{
	static uint64_t samples[BENCH_MAX_SAMPLES];
	uint32_t n = (iters > BENCH_MAX_SAMPLES) ? BENCH_MAX_SAMPLES : iters;
	uint64_t sum = 0, mn = UINT64_MAX, mx = 0, first = 0;
	int rc = 0;
	uint32_t got = 0;

	for (uint32_t i = 0; i < n; i++) {
		uint32_t t0, t1;

		trig_set(1);
		t0 = bench_cyccnt();
		rc = op_fn(ctx);
		t1 = bench_cyccnt();
		trig_set(0);

		/* 32-bit unsigned diff handles a single wrap correctly. */
		uint64_t d = (uint32_t)(t1 - t0);

		samples[got++] = d;
		if (i == 0) {
			first = d;
		}
		sum += d;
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

	uint64_t mean = (got > 0) ? (sum / got) : 0;

	/* Variance -> CV in ppm (computed before the sort; order-independent). */
	uint64_t var_acc = 0;

	for (uint32_t i = 0; i < got; i++) {
		int64_t diff = (int64_t)samples[i] - (int64_t)mean;

		var_acc += (uint64_t)(diff * diff);
	}
	uint64_t variance = (got > 0) ? (var_acc / got) : 0;
	uint32_t cv_ppm = (mean > 0) ?
		(uint32_t)((isqrt_u64(variance) * 1000000ULL) / mean) : 0;

	sort_u64(samples, got);
	uint32_t i95 = (got * 95u) / 100u;
	uint32_t i99 = (got * 99u) / 100u;

	if (i95 >= got) {
		i95 = got - 1;
	}
	if (i99 >= got) {
		i99 = got - 1;
	}

	out->scheme = scheme;
	out->op = op;
	out->iterations = got;
	out->cycles_min = mn;
	out->cycles_mean = mean;
	out->cycles_p50 = (got > 0) ? samples[got / 2] : 0;
	out->cycles_p95 = (got > 0) ? samples[i95] : 0;
	out->cycles_p99 = (got > 0) ? samples[i99] : 0;
	out->cycles_max = mx;
	out->cv_ppm = cv_ppm;
	out->cycles_first = first;
	out->stack_bytes = stack_used_bytes();
	out->last_rc = rc;

	/* Self-describing CSV row (see bench_print_header for the schema). */
	printk("OP,%s,%s,%u,%u,%u,%u,%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%u,%llu,%u,%d\n",
	       scheme, op, g_cfg.cpu_hz, g_cfg.icache_hw, g_cfg.dcache_hw,
	       g_cfg.flash_ws, g_cfg.rev_id, out->iterations,
	       out->cycles_min, out->cycles_mean, out->cycles_p50,
	       out->cycles_p95, out->cycles_p99, out->cycles_max,
	       out->cv_ppm, out->cycles_first, out->stack_bytes, out->last_rc);
}

void bench_print_header(void)
{
	printk("kind,scheme,op,cpu_hz,icache,dcache,flash_ws,rev,iters,"
	       "min,mean,p50,p95,p99,max,cv_ppm,first,stack,rc\n");
}
