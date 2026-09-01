/*******************************************************************************
 * File name:   bench.c
 *
 * Description: Implementation of Bench - DWT cycle counting, trigger GPIO and
 *              self-describing CSV output.
 *
 *              Shared by the PQC (pqm4, wolfCrypt), classical (Mbed TLS PSA)
 *              and transport benchmarks, so that every number this firmware
 *              reports was produced by the same measurement path and is
 *              apples-to-apples across providers.
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "bench.h"

#include <inttypes.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/drivers/gpio.h>

/************************ Defines *********************************************/

/* Cortex-M CoreDebug + DWT. Addressed numerically rather than through CMSIS so
 * that this file does not depend on the SoC HAL headers being on the include
 * path for every SCHEME. Addresses are architectural (ARMv7-M), not vendor
 * specific. */
#define DWT_CTRL_ADDRESS   0xE0001000UL
#define DWT_CYCCNT_ADDRESS 0xE0001004UL
#define DEMCR_ADDRESS      0xE000EDFCUL

#define DEMCR_TRCENA_MASK       (1UL << 24) /* Enables the whole DWT unit. */
#define DWT_CTRL_CYCCNTENA_MASK (1UL << 0)

/* STM32H7 configuration sources.
 *
 * DBGMCU on STM32H7 is at 0x5C001000 (RM0433); the 0xE0042000 used on F1/F4
 * reads back 0 here, which is exactly the kind of silent wrong-board reading
 * this banner exists to prevent. */
#define SCB_CCR_ADDRESS       0xE000ED14UL
#define SCB_CCR_IC_MASK       (1UL << 17) /* I-cache enable. */
#define SCB_CCR_DC_MASK       (1UL << 16) /* D-cache enable. */
#define DBGMCU_IDCODE_ADDRESS 0x5C001000UL
#define FLASH_ACR_ADDRESS     0x52002000UL

#define DBGMCU_DEVICE_ID_MASK    0x00000FFFUL
#define DBGMCU_REVISION_ID_SHIFT 16U
#define DBGMCU_REVISION_ID_MASK  0x0000FFFFUL
#define FLASH_ACR_LATENCY_MASK   0x0000000FUL

/* DWT CYCCNT is 32 bit; it wraps every 2^32 cycles (about 8.95 s at 480 MHz).
 * RSA-2048 key generation in software can plausibly exceed that, so the wrap is
 * detected and corrected rather than assumed away. */
#define CYCLE_COUNTER_WRAP_SPAN 0x100000000ULL

/* Largest deviation whose square still fits in uint64_t: (2^32-1)^2 < 2^64. */
#define MAXIMUM_SQUARABLE_DEVIATION 0xFFFFFFFFULL

#define PARTS_PER_MILLION 1000000ULL
#define MILLISECONDS_PER_SECOND 1000U

/* Iterations of the busy loop used to prove the cycle counter advances. Large
 * enough that the elapsed count cannot be mistaken for zero, small enough to
 * add no perceptible boot delay. */
#define CYCLE_COUNTER_PROBE_ITERATIONS 1000

#define PERCENTILE_95 95U
#define PERCENTILE_99 99U
#define PERCENT_SCALE 100U

/************************ Private Macros **************************************/

/* Read/write of a memory-mapped 32-bit register.
 *
 * MISRA deviation (integer-to-pointer cast, likely Rule 11.4/11.6): unavoidable
 * for fixed-address peripheral registers. Confined to these two macros so the
 * deviation is reviewable in one place; the volatile qualifier prevents the
 * compiler from caching or reordering the accesses. Written as macros rather
 * than inline functions only because the address must stay a compile-time
 * constant expression. */
#define REGISTER_READ(address)         (*(volatile uint32_t *)(address))
#define REGISTER_WRITE(address, value) (*(volatile uint32_t *)(address) = (value))

/************************ Private Variables ***********************************/

static Bench_BoardConfig_t bench_board_config;

/* Sample buffer. Static, not automatic: 1024 * 8 B would be 8 KiB of stack, and
 * the stack high-water figure this harness reports must measure the operation
 * under test, not the harness itself. */
static uint64_t bench_sample_cycles[BENCH_MAXIMUM_SAMPLE_COUNT];

/* Optional bench-trigger GPIO, declared by the board overlay. Absent -> the
 * toggle compiles to nothing. */
#define BENCH_TRIGGER_NODE DT_ALIAS(bench_trigger)
#if DT_NODE_EXISTS(BENCH_TRIGGER_NODE)
#define BENCH_HAS_TRIGGER 1
static const struct gpio_dt_spec bench_trigger_gpio =
	GPIO_DT_SPEC_GET(BENCH_TRIGGER_NODE, gpios);
static bool bench_is_trigger_ready;
#else
#define BENCH_HAS_TRIGGER 0
#endif

/************************ Private Function Declarations ***********************/

static inline uint32_t Bench_ReadCycleCounter(void);
static void Bench_SetTrigger(bool is_active);
static void Bench_SortAscending(uint64_t *const values, uint32_t value_count);
static uint64_t Bench_IntegerSquareRoot(uint64_t value);
static uint32_t Bench_GetStackUsedBytes(void);
static uint64_t Bench_ReconstructCycleDelta(uint32_t raw_delta_cycles,
					    int64_t elapsed_ms);
static uint32_t Bench_CalculateCvPpm(const uint64_t *const samples,
				     uint32_t sample_count,
				     uint64_t mean_cycles);

/************************ Public Functions ************************************/

Bench_Status_t Bench_ReadBoardConfiguration(Bench_BoardConfig_t *const board_config)
{
	uint32_t idcode;

	if (board_config == NULL) {
		return BENCH_STATUS_INVALID_ARGUMENT;
	}

	idcode = REGISTER_READ(DBGMCU_IDCODE_ADDRESS);

	board_config->cpu_hz = (uint32_t)sys_clock_hw_cycles_per_sec();
	board_config->is_icache_enabled_hw =
		(REGISTER_READ(SCB_CCR_ADDRESS) & SCB_CCR_IC_MASK) != 0UL;
	board_config->is_dcache_enabled_hw =
		(REGISTER_READ(SCB_CCR_ADDRESS) & SCB_CCR_DC_MASK) != 0UL;
	board_config->is_icache_enabled_kconfig = IS_ENABLED(CONFIG_ICACHE);
	board_config->is_dcache_enabled_kconfig = IS_ENABLED(CONFIG_DCACHE);
	/* Masked to 4 bits and 12/16 bits respectively, so every narrowing cast
	 * below is provably in range for its destination type. */
	board_config->flash_wait_states =
		(uint8_t)(REGISTER_READ(FLASH_ACR_ADDRESS) & FLASH_ACR_LATENCY_MASK);
	board_config->device_id = (uint16_t)(idcode & DBGMCU_DEVICE_ID_MASK);
	board_config->revision_id =
		(uint16_t)((idcode >> DBGMCU_REVISION_ID_SHIFT) & DBGMCU_REVISION_ID_MASK);

	return BENCH_STATUS_OK;
}

void Bench_PrintBoardConfiguration(void)
{
	printk("# board: cpu=%u Hz icache=%u(cfg %u) dcache=%u(cfg %u) "
	       "flash_ws=%u dev=0x%03x rev=0x%04x\n",
	       bench_board_config.cpu_hz,
	       (unsigned int)bench_board_config.is_icache_enabled_hw,
	       (unsigned int)bench_board_config.is_icache_enabled_kconfig,
	       (unsigned int)bench_board_config.is_dcache_enabled_hw,
	       (unsigned int)bench_board_config.is_dcache_enabled_kconfig,
	       (unsigned int)bench_board_config.flash_wait_states,
	       (unsigned int)bench_board_config.device_id,
	       (unsigned int)bench_board_config.revision_id);

	if (bench_board_config.is_dcache_enabled_kconfig &&
	    !bench_board_config.is_dcache_enabled_hw) {
		printk("# WARNING: CONFIG_DCACHE=y but SCB.CCR.DC=0 "
		       "(Zephyr #45739) - D-cache is OFF in hardware\n");
	}
}

Bench_Status_t Bench_Initialize(void)
{
	Bench_Status_t status = BENCH_STATUS_OK;

	/* TRCENA must be set before DWT registers respond; CYCCNT is zeroed
	 * first so the counter starts from a known point. */
	REGISTER_WRITE(DEMCR_ADDRESS, REGISTER_READ(DEMCR_ADDRESS) | DEMCR_TRCENA_MASK);
	REGISTER_WRITE(DWT_CYCCNT_ADDRESS, 0UL);
	REGISTER_WRITE(DWT_CTRL_ADDRESS,
		       REGISTER_READ(DWT_CTRL_ADDRESS) | DWT_CTRL_CYCCNTENA_MASK);

#if BENCH_HAS_TRIGGER
	bench_is_trigger_ready = false;
	if (gpio_is_ready_dt(&bench_trigger_gpio)) {
		if (gpio_pin_configure_dt(&bench_trigger_gpio,
					  GPIO_OUTPUT_INACTIVE) == 0) {
			bench_is_trigger_ready = true;
		}
	}
	if (!bench_is_trigger_ready) {
		printk("# WARNING: bench-trigger GPIO not usable - energy and "
		       "side-channel captures will have no trigger edge\n");
		status = BENCH_STATUS_TRIGGER_UNAVAILABLE;
	}
#endif

	/* Cannot fail: the destination is a valid module-static object. */
	(void)Bench_ReadBoardConfiguration(&bench_board_config);

	return status;
}

Bench_Status_t Bench_VerifyCycleCounter(void)
{
	uint32_t counter_before = Bench_ReadCycleCounter();
	uint32_t counter_after;
	/* volatile so the compiler cannot delete the loop that is the point of
	 * the probe. */
	volatile int32_t burn_index;

	for (burn_index = 0; burn_index < CYCLE_COUNTER_PROBE_ITERATIONS; burn_index++) {
		/* Intentionally empty: burning cycles is the whole purpose. */
	}

	counter_after = Bench_ReadCycleCounter();

	if (counter_after == counter_before) {
		printk("# WARNING: DWT CYCCNT not advancing (Zephyr #30322) "
		       "- timing results from this build are invalid\n");
		return BENCH_STATUS_COUNTER_STALLED;
	}

	return BENCH_STATUS_OK;
}

Bench_Status_t Bench_RunOperation(const char *const scheme_name,
				  const char *const operation_name,
				  Bench_OperationFunction_t operation_function,
				  void *context,
				  uint32_t iteration_count,
				  Bench_Stats_t *const stats)
{
	uint32_t requested_count;
	uint32_t collected_count = 0U;
	uint64_t cycles_sum = 0U;
	uint64_t cycles_minimum = UINT64_MAX;
	uint64_t cycles_maximum = 0U;
	uint64_t cycles_mean;
	uint32_t index_p95;
	uint32_t index_p99;
	int operation_rc = 0;

	if ((scheme_name == NULL) || (operation_name == NULL) ||
	    (operation_function == NULL) || (stats == NULL) ||
	    (iteration_count == 0U)) {
		return BENCH_STATUS_INVALID_ARGUMENT;
	}

	requested_count = (iteration_count > BENCH_MAXIMUM_SAMPLE_COUNT) ?
			  BENCH_MAXIMUM_SAMPLE_COUNT : iteration_count;

	while (collected_count < requested_count) {
		uint32_t cycles_start;
		uint32_t cycles_end;
		int64_t uptime_start_ms;
		int64_t uptime_end_ms;

		/* The uptime reads sit OUTSIDE the CYCCNT bracket, so they add
		 * nothing to the measured window. They exist only to count how
		 * many times CYCCNT wrapped during the call. */
		uptime_start_ms = k_uptime_get();
		Bench_SetTrigger(true);
		cycles_start = Bench_ReadCycleCounter();
		operation_rc = operation_function(context);
		cycles_end = Bench_ReadCycleCounter();
		Bench_SetTrigger(false);
		uptime_end_ms = k_uptime_get();

		/* Unsigned 32-bit subtraction is exact modulo 2^32; the helper
		 * adds back whole wraps that the modulo arithmetic discarded. */
		bench_sample_cycles[collected_count] = Bench_ReconstructCycleDelta(
			cycles_end - cycles_start, uptime_end_ms - uptime_start_ms);

		cycles_sum += bench_sample_cycles[collected_count];
		if (bench_sample_cycles[collected_count] < cycles_minimum) {
			cycles_minimum = bench_sample_cycles[collected_count];
		}
		if (bench_sample_cycles[collected_count] > cycles_maximum) {
			cycles_maximum = bench_sample_cycles[collected_count];
		}
		collected_count++;

		if (operation_rc != 0) {
			/* A failing operation does no comparable work; stop
			 * rather than average in meaningless iterations. */
			break;
		}
	}

	/* collected_count >= 1 here: requested_count was validated nonzero and
	 * the loop always completes at least one pass. */
	cycles_mean = cycles_sum / collected_count;

	stats->coefficient_of_variation_ppm =
		Bench_CalculateCvPpm(bench_sample_cycles, collected_count, cycles_mean);

	/* cycles_first must be captured before the sort reorders the buffer. */
	stats->cycles_first = bench_sample_cycles[0];

	Bench_SortAscending(bench_sample_cycles, collected_count);

	index_p95 = (collected_count * PERCENTILE_95) / PERCENT_SCALE;
	index_p99 = (collected_count * PERCENTILE_99) / PERCENT_SCALE;
	if (index_p95 >= collected_count) {
		index_p95 = collected_count - 1U;
	}
	if (index_p99 >= collected_count) {
		index_p99 = collected_count - 1U;
	}

	stats->scheme_name = scheme_name;
	stats->operation_name = operation_name;
	stats->iteration_count = collected_count;
	stats->cycles_minimum = cycles_minimum;
	stats->cycles_mean = cycles_mean;
	stats->cycles_p50 = bench_sample_cycles[collected_count / 2U];
	stats->cycles_p95 = bench_sample_cycles[index_p95];
	stats->cycles_p99 = bench_sample_cycles[index_p99];
	stats->cycles_maximum = cycles_maximum;
	stats->stack_used_bytes = Bench_GetStackUsedBytes();
	stats->last_operation_rc = operation_rc;

	/* Self-describing CSV row. Column order is fixed by the header printed
	 * in Bench_PrintCsvHeader() and parsed by host/pqbench/metrics.py. */
	printk("OP,%s,%s,%u,%u,%u,%u,%u,%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64
	       ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u,%" PRIu64 ",%u,%d\n",
	       stats->scheme_name, stats->operation_name,
	       bench_board_config.cpu_hz,
	       (unsigned int)bench_board_config.is_icache_enabled_hw,
	       (unsigned int)bench_board_config.is_dcache_enabled_hw,
	       (unsigned int)bench_board_config.flash_wait_states,
	       (unsigned int)bench_board_config.revision_id,
	       stats->iteration_count,
	       stats->cycles_minimum, stats->cycles_mean, stats->cycles_p50,
	       stats->cycles_p95, stats->cycles_p99, stats->cycles_maximum,
	       stats->coefficient_of_variation_ppm, stats->cycles_first,
	       stats->stack_used_bytes, stats->last_operation_rc);

	return (operation_rc == 0) ? BENCH_STATUS_OK : BENCH_STATUS_OPERATION_FAILED;
}

void Bench_PrintCsvHeader(void)
{
	printk("kind,scheme,op,cpu_hz,icache,dcache,flash_ws,rev,iters,"
	       "min,mean,p50,p95,p99,max,cv_ppm,first,stack,rc\n");
}

/************************ Private Functions ***********************************/

static inline uint32_t Bench_ReadCycleCounter(void)
{
	return REGISTER_READ(DWT_CYCCNT_ADDRESS);
}

/* Called inside the measured window, so it does exactly one thing.
 *
 * MISRA deviation (likely Rule 17.7, unused return value): gpio_pin_set_dt()'s
 * status is deliberately discarded here. Checking it would add a branch to
 * every measured iteration, and the pin was already validated once in
 * Bench_Initialize() - a failure now would be a driver fault that the trigger
 * capture itself would reveal. */
static void Bench_SetTrigger(bool is_active)
{
#if BENCH_HAS_TRIGGER
	if (bench_is_trigger_ready) {
		(void)gpio_pin_set_dt(&bench_trigger_gpio, is_active ? 1 : 0);
	}
#else
	ARG_UNUSED(is_active);
#endif
}

/* Insertion sort: value_count is bounded by BENCH_MAXIMUM_SAMPLE_COUNT (1024),
 * where an O(n^2) sort costs well under a millisecond and needs no scratch
 * buffer or recursion. Runs outside the measured window. */
static void Bench_SortAscending(uint64_t *const values, uint32_t value_count)
{
	uint32_t sorted_count;

	for (sorted_count = 1U; sorted_count < value_count; sorted_count++) {
		uint64_t key = values[sorted_count];
		uint32_t insert_index = sorted_count;

		/* Counts down to 0 without ever forming index -1, so no signed
		 * index and no wraparound on the unsigned loop variable. */
		while ((insert_index > 0U) && (values[insert_index - 1U] > key)) {
			values[insert_index] = values[insert_index - 1U];
			insert_index--;
		}
		values[insert_index] = key;
	}
}

/* Integer square root (restoring, base-4). Avoids linking the soft-float or
 * libm code that a sqrt() would pull in just to report one statistic. */
static uint64_t Bench_IntegerSquareRoot(uint64_t value)
{
	uint64_t remainder = value;
	uint64_t result = 0U;
	uint64_t bit = 1ULL << 62;

	while (bit > remainder) {
		bit >>= 2;
	}
	while (bit != 0U) {
		if (remainder >= (result + bit)) {
			remainder -= result + bit;
			result = (result >> 1) + bit;
		} else {
			result >>= 1;
		}
		bit >>= 2;
	}

	return result;
}

/* Population standard deviation over the mean, in parts per million.
 *
 * Computed in the unsigned domain on purpose: the signed formulation
 * (int64_t)sample - (int64_t)mean can produce a product that overflows a signed
 * 64-bit type, which is undefined behaviour, whereas an absolute deviation and
 * a saturating accumulator are fully defined. */
static uint32_t Bench_CalculateCvPpm(const uint64_t *const samples,
				     uint32_t sample_count,
				     uint64_t mean_cycles)
{
	uint64_t squared_deviation_sum = 0U;
	uint32_t index;

	if ((sample_count == 0U) || (mean_cycles == 0U)) {
		return 0U;
	}

	for (index = 0U; index < sample_count; index++) {
		uint64_t deviation = (samples[index] > mean_cycles) ?
				     (samples[index] - mean_cycles) :
				     (mean_cycles - samples[index]);
		uint64_t squared_deviation;

		if (deviation > MAXIMUM_SQUARABLE_DEVIATION) {
			return BENCH_CV_PPM_INVALID;
		}
		squared_deviation = deviation * deviation;
		if (squared_deviation_sum > (UINT64_MAX - squared_deviation)) {
			return BENCH_CV_PPM_INVALID;
		}
		squared_deviation_sum += squared_deviation;
	}

	/* sqrt(variance) <= 2^32-1, so the scaling below cannot overflow. */
	return (uint32_t)((Bench_IntegerSquareRoot(squared_deviation_sum / sample_count) *
			   PARTS_PER_MILLION) / mean_cycles);
}

/* Main-thread stack high-water mark. Requires CONFIG_INIT_STACKS and
 * CONFIG_THREAD_STACK_INFO; returns 0 when either is absent, which the host
 * renders as "not measured" rather than "no stack used". */
static uint32_t Bench_GetStackUsedBytes(void)
{
	size_t unused_bytes = 0U;
	size_t used_bytes;

	if (k_thread_stack_space_get(k_current_get(), &unused_bytes) != 0) {
		return 0U;
	}
	if (unused_bytes >= (size_t)CONFIG_MAIN_STACK_SIZE) {
		return 0U;
	}

	used_bytes = (size_t)CONFIG_MAIN_STACK_SIZE - unused_bytes;

	/* Provably in range: CONFIG_MAIN_STACK_SIZE is a small compile-time
	 * constant, far below UINT32_MAX. */
	return (uint32_t)used_bytes;
}

/* Recover the true cycle count from a 32-bit delta that may have wrapped.
 *
 * The wall-clock elapsed time gives an independent, coarse estimate of the same
 * interval. One wrap span is about 8.95 s at 480 MHz, while k_uptime_get() is
 * accurate to a millisecond or two, so rounding the estimate to the nearest
 * whole number of wraps is unambiguous by four orders of magnitude. */
static uint64_t Bench_ReconstructCycleDelta(uint32_t raw_delta_cycles,
					    int64_t elapsed_ms)
{
	uint64_t estimated_cycles;
	uint64_t wrap_count;

	if ((elapsed_ms <= 0) ||
	    (bench_board_config.cpu_hz < MILLISECONDS_PER_SECOND)) {
		return (uint64_t)raw_delta_cycles;
	}

	estimated_cycles = (uint64_t)elapsed_ms *
			   ((uint64_t)bench_board_config.cpu_hz / MILLISECONDS_PER_SECOND);
	if (estimated_cycles <= (uint64_t)raw_delta_cycles) {
		return (uint64_t)raw_delta_cycles;
	}

	wrap_count = ((estimated_cycles - (uint64_t)raw_delta_cycles) +
		      (CYCLE_COUNTER_WRAP_SPAN / 2ULL)) / CYCLE_COUNTER_WRAP_SPAN;

	return (wrap_count * CYCLE_COUNTER_WRAP_SPAN) + (uint64_t)raw_delta_cycles;
}
