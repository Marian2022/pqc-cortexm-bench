/*******************************************************************************
 * File name:   bench.h
 *
 * Description: Public interface of Bench, the shared measurement harness.
 *
 *              Every measured operation in this firmware - pqm4, wolfCrypt,
 *              Mbed TLS PSA and the bare TCP transport - goes through
 *              Bench_RunOperation(), so that a row from one provider is
 *              directly comparable with a row from another.
 *
 *              The CSV schema declared here is a published interface:
 *              host/pqbench/metrics.py and host/analyze.py parse it by column
 *              name. Do not reorder or rename columns without updating both.
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_BENCH_H_
#define COMPARE_PQC_BENCH_H_

/************************ Includes ********************************************/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/************************ Defines *********************************************/

/* Iterations per measured operation. Raise to >= 1000 for publication-grade
 * statistics (see ../Plan_Bench_PQC_3luni.md); 100 keeps a full SCHEME=all run
 * inside a practical bench session. */
#define BENCH_DEFAULT_ITERATION_COUNT 100U

/* Upper bound on retained per-iteration samples. Larger runs are clamped to
 * this: the buffer is statically allocated (no dynamic memory in this project)
 * and percentiles need every sample retained, not just a running total. */
#define BENCH_MAXIMUM_SAMPLE_COUNT 1024U

/* Reported in Bench_Stats_t::coefficient_of_variation_ppm when the variance
 * accumulator saturated, i.e. the spread is so extreme that the statistic
 * cannot be represented. A real measurement never produces this value, so the
 * host sees an obviously bogus 429496.73 % rather than a plausible lie. */
#define BENCH_CV_PPM_INVALID UINT32_MAX

/************************ Types ***********************************************/

/**
 * @brief Result of a Bench API call.
 */
typedef enum {
	BENCH_STATUS_OK = 0,               /**< Operation completed. */
	BENCH_STATUS_INVALID_ARGUMENT = 1, /**< NULL pointer or zero iterations. */
	BENCH_STATUS_TRIGGER_UNAVAILABLE = 2, /**< Trigger GPIO present but not usable. */
	BENCH_STATUS_COUNTER_STALLED = 3,  /**< DWT CYCCNT does not advance. */
	BENCH_STATUS_OPERATION_FAILED = 4  /**< The measured callback reported an error. */
} Bench_Status_t;

/**
 * @brief One measured cryptographic or transport operation.
 *
 * The return type is plain int rather than a Bench_Status_t on purpose: it
 * carries the third-party status code (pqm4, PSA, wolfCrypt, errno) verbatim
 * into the CSV `rc` column, where it is the primary diagnostic when a run
 * fails. Zero means success for every provider used here.
 *
 * @param[in,out] context Caller-supplied state; may be NULL if the callback
 *                        does not need any. Ownership stays with the caller.
 *
 * @return 0 on success, provider-specific nonzero code on failure.
 */
typedef int (*Bench_OperationFunction_t)(void *context);

/**
 * @brief Board and measurement context, sampled once at boot.
 *
 * Recorded so that every CSV row is self-describing: a cycle count is
 * meaningless without the clock and cache state it was measured under.
 */
typedef struct {
	uint32_t cpu_hz;                 /**< sys_clock_hw_cycles_per_sec(). */
	uint16_t device_id;              /**< DBGMCU IDCODE device id, bits [11:0]. */
	uint16_t revision_id;            /**< DBGMCU IDCODE revision id, bits [31:16]. */
	uint8_t flash_wait_states;       /**< FLASH_ACR latency field. */
	bool is_icache_enabled_hw;       /**< SCB->CCR.IC - the authoritative state. */
	bool is_dcache_enabled_hw;       /**< SCB->CCR.DC (Kconfig can disagree, #45739). */
	bool is_icache_enabled_kconfig;  /**< IS_ENABLED(CONFIG_ICACHE). */
	bool is_dcache_enabled_kconfig;  /**< IS_ENABLED(CONFIG_DCACHE). */
} Bench_BoardConfig_t;

/**
 * @brief Aggregate statistics over N iterations of one operation.
 *
 * All cycle fields are CPU cycles as read from DWT CYCCNT, corrected for
 * counter wrap (see Bench_RunOperation).
 *
 * @note scheme_name and operation_name are borrowed pointers. The caller owns
 *       the storage and must keep it alive for as long as this struct is read.
 */
typedef struct {
	const char *scheme_name;         /**< Borrowed, e.g. "ml-kem-768". */
	const char *operation_name;      /**< Borrowed, e.g. "encap". */
	uint32_t iteration_count;        /**< Samples actually collected. */
	uint64_t cycles_minimum;         /**< Perturbation-free lower bound. */
	uint64_t cycles_mean;
	uint64_t cycles_p50;             /**< Median. */
	uint64_t cycles_p95;
	uint64_t cycles_p99;
	uint64_t cycles_maximum;
	uint32_t coefficient_of_variation_ppm; /**< BENCH_CV_PPM_INVALID if saturated. */
	uint64_t cycles_first;           /**< First (cold-cache) iteration, kept separate. */
	uint32_t stack_used_bytes;       /**< Main-thread stack high-water after the run. */
	int last_operation_rc;           /**< Provider status of the last iteration. */
} Bench_Stats_t;

/************************ Public Functions ************************************/

/**
 * @brief Enable the DWT cycle counter and the trigger GPIO, and sample the
 *        board configuration.
 *
 * Must be called once, before any other Bench function.
 *
 * @return BENCH_STATUS_OK on success.
 * @return BENCH_STATUS_TRIGGER_UNAVAILABLE if the board overlay declares a
 *         bench-trigger GPIO that is not ready or cannot be configured. Cycle
 *         measurement still works; only the external energy/scope trigger is
 *         lost, so the caller may continue.
 *
 * @post The cycle counter is running and the cached board configuration is
 *       valid regardless of the returned status.
 */
Bench_Status_t Bench_Initialize(void);

/**
 * @brief Read the live board configuration from hardware.
 *
 * @param[out] board_config Destination, written only on success.
 *
 * @return BENCH_STATUS_OK on success.
 * @return BENCH_STATUS_INVALID_ARGUMENT if board_config is NULL.
 */
Bench_Status_t Bench_ReadBoardConfiguration(Bench_BoardConfig_t *const board_config);

/**
 * @brief Print the cached board configuration as one '#'-prefixed banner line.
 *
 * Host parsers treat '#' lines as commentary (see host/pqbench/device.py
 * split_output). Also emits a warning when CONFIG_DCACHE=y but the cache is
 * actually off in hardware, because that silently invalidates any comparison
 * against cache-on literature.
 *
 * @pre Bench_Initialize() has been called.
 */
void Bench_PrintBoardConfiguration(void);

/**
 * @brief Verify that the DWT cycle counter actually advances.
 *
 * Sanity gate for the all-zero-timing failure mode (Zephyr #30322). A board
 * that fails this cannot produce valid results, so run it before benchmarking.
 *
 * @return BENCH_STATUS_OK if the counter advances.
 * @return BENCH_STATUS_COUNTER_STALLED otherwise; a '#'-prefixed warning is
 *         printed so the failure is visible in the captured log.
 */
Bench_Status_t Bench_VerifyCycleCounter(void);

/**
 * @brief Run one operation `iteration_count` times and report its statistics.
 *
 * Toggles the trigger GPIO around each call (reused for PPK2 energy capture and
 * side-channel work) and prints one self-describing CSV row - see
 * Bench_PrintCsvHeader() for the schema.
 *
 * Interrupts are deliberately NOT locked around the measured call: most PQC
 * operations draw entropy through a driver that may block on an IRQ, so locking
 * risks a deadlock. `cycles_minimum` is therefore the perturbation-free figure
 * and is reported alongside the full distribution.
 *
 * The loop stops early if the operation reports a nonzero status; the partial
 * statistics and that status are still reported.
 *
 * @param[in] scheme_name Borrowed label, e.g. "ml-kem-768". Must outlive `stats`.
 * @param[in] operation_name Borrowed label, e.g. "encap". Must outlive `stats`.
 * @param[in] operation_function Callback to measure.
 * @param[in,out] context Passed through to operation_function; may be NULL.
 * @param[in] iteration_count Requested iterations, clamped to
 *            BENCH_MAXIMUM_SAMPLE_COUNT.
 * @param[out] stats Filled on success.
 *
 * @return BENCH_STATUS_OK if every iteration succeeded.
 * @return BENCH_STATUS_INVALID_ARGUMENT if any pointer is NULL or
 *         iteration_count is zero; nothing is printed and `stats` is untouched.
 * @return BENCH_STATUS_OPERATION_FAILED if an iteration reported nonzero; the
 *         CSV row is still printed with the partial sample set.
 *
 * @pre Bench_Initialize() has been called.
 * @post `stats` is modified only when BENCH_STATUS_INVALID_ARGUMENT is not
 *       returned.
 * @note Not reentrant and not ISR-safe: the sample buffer and the cached board
 *       configuration are module-static. Call from one thread only.
 */
Bench_Status_t Bench_RunOperation(const char *const scheme_name,
				  const char *const operation_name,
				  Bench_OperationFunction_t operation_function,
				  void *context,
				  uint32_t iteration_count,
				  Bench_Stats_t *const stats);

/**
 * @brief Print the CSV column header, once at boot.
 *
 * @note The exact text is parsed by host/pqbench/metrics.py (CSV_COLUMNS) and
 *       host/analyze.py. Keep it in sync with the row printed by
 *       Bench_RunOperation().
 */
void Bench_PrintCsvHeader(void);

#endif /* COMPARE_PQC_BENCH_H_ */
