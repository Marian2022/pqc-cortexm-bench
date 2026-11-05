/*******************************************************************************
 * File name:   bench.h
 *
 * Description: Bench - the shared measurement harness. Every measured
 *              operation (pqm4, wolfCrypt, Mbed TLS PSA, RNG, TCP transport)
 *              goes through Bench_MeasureOperation(), so rows from different
 *              providers are directly comparable.
 *
 *              Measuring and reporting are separate calls: Bench_Measure...()
 *              fills a self-contained Bench_Stats_t and prints nothing;
 *              Bench_PrintRow() turns it into one CSV row. Bench_RunOperation()
 *              is the convenience wrapper that does both.
 *
 *              The CSV schema is a published interface, defined ONCE by the
 *              column table in bench.c. host/pqbench/metrics.py parses it by
 *              column name and host/tests checks the two lists agree.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_BENCH_H_
#define COMPARE_PQC_BENCH_H_

/************************ Includes ********************************************/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bench_stats.h"

/************************ Defines *********************************************/

/* Stack or heap figure that could not be measured in this build. Printed as an
 * empty CSV field, never as 0 - "used nothing" and "unknown" must not look
 * alike. */
#define BENCH_NOT_MEASURED UINT32_MAX

/* Fixed-size name fields: a Bench_Stats_t owns its strings, so it stays valid
 * after the caller's label buffer is reused (the transport rows reuse one). */
#define BENCH_PROVIDER_NAME_BYTES  16U
#define BENCH_SCHEME_NAME_BYTES    32U
#define BENCH_OPERATION_NAME_BYTES 16U

/* Wildcard accepted by every filter. */
#define BENCH_FILTER_ANY "*"

/************************ Types ***********************************************/

typedef enum {
   BENCH_STATUS_OK = 0,
   BENCH_STATUS_INVALID_ARGUMENT = 1,    /* NULL pointer or zero iterations */
   BENCH_STATUS_TRIGGER_UNAVAILABLE = 2, /* trigger GPIO present, unusable  */
   BENCH_STATUS_COUNTER_STALLED = 3,     /* DWT CYCCNT does not advance     */
   BENCH_STATUS_OPERATION_FAILED = 4,    /* the measured callback failed    */
   BENCH_STATUS_NAME_TRUNCATED = 5,      /* a label did not fit its field   */
   BENCH_STATUS_ABORTED = 6              /* a host asked for command mode   */
} Bench_Status_t;

/* One measured operation. Returns the provider's own status code (pqm4, PSA,
 * wolfCrypt, errno) verbatim into the CSV `rc` column - the primary diagnostic
 * when a run fails. Zero means success for every provider used here. */
typedef int (*Bench_OperationFunction_t)(void *context);

/* What to measure. cleanup_function is optional: it runs after EVERY iteration
 * (the last one included), outside the measured window - for bookkeeping that
 * must not be billed to the operation, such as releasing the key a keygen just
 * created. A nonzero cleanup status stops the row like a failed operation. */
typedef struct {
   const char *scheme_name;
   const char *operation_name;
   Bench_OperationFunction_t operation_function;
   Bench_OperationFunction_t cleanup_function;
   void *context;
} Bench_Operation_t;

/* Sampled once at boot and attached to every row: a cycle count is meaningless
 * without the clock and cache state it was measured under. */
typedef struct {
   uint32_t cpu_hz;
   uint16_t device_id;   /* DBGMCU IDCODE bits [11:0]  */
   uint16_t revision_id; /* DBGMCU IDCODE bits [31:16] */
   uint8_t flash_wait_states;
   bool is_icache_enabled_hw; /* SCB->CCR.IC - authoritative      */
   bool is_dcache_enabled_hw; /* SCB->CCR.DC - Kconfig can lie    */
   bool is_icache_enabled_kconfig;
   bool is_dcache_enabled_kconfig;
} Bench_BoardConfig_t;

/* One row, self-contained: owns its names and carries the board configuration
 * it was measured under. Cycle counts are wrap-corrected DWT CYCCNT values. */
typedef struct {
   char provider_name[BENCH_PROVIDER_NAME_BYTES];   /* "pqm4", "wolfcrypt" */
   char scheme_name[BENCH_SCHEME_NAME_BYTES];       /* "ml-kem-768"        */
   char operation_name[BENCH_OPERATION_NAME_BYTES]; /* "encap"             */
   uint32_t cpu_hz;
   bool is_icache_enabled_hw;
   bool is_dcache_enabled_hw;
   uint8_t flash_wait_states;
   uint16_t revision_id;
   uint32_t iteration_count;           /* samples actually collected   */
   uint32_t iteration_count_requested; /* before clamping / early stop */
   uint32_t warmup_count;
   uint64_t cycles_minimum; /* perturbation-free lower bound */
   uint64_t cycles_mean;
   uint64_t cycles_p50; /* nearest-rank percentiles     */
   uint64_t cycles_p95;
   uint64_t cycles_p99;
   uint64_t cycles_maximum;
   bool are_percentiles_valid;            /* false below 20 samples       */
   uint32_t coefficient_of_variation_ppm; /* BENCH_STATS_CV_PPM_INVALID if saturated */
   uint64_t cycles_first;                 /* very first call, cold cache  */
   uint64_t wrap_count_maximum;           /* CYCCNT wraps corrected in one call */
   uint32_t stack_used_bytes;             /* this row only; BENCH_NOT_MEASURED */
   uint32_t heap_used_bytes;              /* peak above start; BENCH_NOT_MEASURED */
   int last_operation_rc;
} Bench_Stats_t;

/* An optional heap whose peak usage can be attributed to one row. begin()
 * snapshots current usage and resets the peak; end() returns false if the
 * figure is unavailable, else the peak bytes above the snapshot. */
typedef struct {
   const char *name;
   void (*begin)(void);
   bool (*end)(size_t *const peak_bytes);
} Bench_HeapProbe_t;

/************************ Public Functions ************************************/

/* Tag the `provider` column of subsequent rows. Needed because the scheme name
 * alone is not unique: pqm4 and wolfCrypt both measure "ml-kem-768". Copied on
 * use, so the pointer only has to live until the next Bench_Measure call.
 * NULL is ignored. */
void Bench_SetProvider(const char *const provider_name);

/*
 * Register a poll the harness calls between rows AND, rate-limited, between
 * the iterations of a long row - never inside a measured window. Returning
 * true means a host has asked for command mode: the harness latches that as an
 * abort, measures nothing further, and every provider loop unwinds so the
 * command loop can take over.
 *
 * This is what makes the boot window unimportant - a host can interrupt a
 * running autorun instead of waiting minutes for it to finish. Polling inside
 * a row as well matters because the UART has no receive buffer: bytes arriving
 * while a timed call runs are lost, so a row that takes tens of seconds would
 * otherwise leave the board deaf for that whole time. A row interrupted
 * part-way is abandoned, not printed. NULL disables it.
 */
void Bench_SetInterruptPoll(bool (*poll_function)(void));

/* True once the poll above has asked for command mode. Provider run loops check
 * it between schemes so a long gate is not started after an abort. */
bool Bench_IsAborted(void);

/* Clear the abort latch; the command loop calls this once it has taken over. */
void Bench_ClearAbort(void);

/* Start the cycle counter and trigger GPIO, sample the board configuration and
 * register the kernel heap probe. Call once before anything else here. Returns
 * BENCH_STATUS_TRIGGER_UNAVAILABLE if the overlay declares a trigger GPIO that
 * will not configure - only the external energy/scope trigger is lost, so the
 * caller may continue. */
Bench_Status_t Bench_Initialize(void);

/* Written only on success; BENCH_STATUS_INVALID_ARGUMENT if NULL. */
Bench_Status_t Bench_ReadBoardConfiguration(Bench_BoardConfig_t *const board_config);

/* '#'-prefixed banner lines (hosts treat '#' as commentary): board state, the
 * measurement protocol this build runs, and the entropy sources. Warns when
 * CONFIG_DCACHE=y but the cache is off in hardware, and when interrupt locking
 * is enabled. */
void Bench_PrintBoardConfiguration(void);

/* Sanity gate for the all-zero-timing failure mode (Zephyr #30322). Returns
 * BENCH_STATUS_COUNTER_STALLED and prints a warning if the counter is dead. */
Bench_Status_t Bench_VerifyCycleCounter(void);

/* Default iteration count (CONFIG_PQC_BENCH_ITERATIONS). */
uint32_t Bench_GetDefaultIterationCount(void);

/* Register an extra heap (e.g. the Mbed TLS allocator). Up to 4 probes; the
 * row's heap figure is the sum over probes that report. Returns
 * BENCH_STATUS_INVALID_ARGUMENT for NULL or when the table is full. */
Bench_Status_t Bench_RegisterHeapProbe(const Bench_HeapProbe_t *const probe);

/*
 * Measure one operation `iteration_count` times into `stats`. Prints nothing
 * except '#' warnings (clamping, counter wrap, truncated names). Toggles the
 * trigger GPIO: a double pulse before the row, and high around every call.
 *
 * Stops early on a nonzero operation or cleanup status, still filling the
 * partial statistics. iteration_count is clamped to CONFIG_PQC_BENCH_MAX_SAMPLES.
 *
 * The stack figure belongs to this row alone: the unused part of the thread
 * stack is repainted before the first call and scanned after the last.
 *
 * Interrupts are NOT locked unless CONFIG_PQC_BENCH_LOCK_IRQS: PQC operations
 * draw entropy through a driver that can block on an IRQ. cycles_minimum is
 * therefore the perturbation-free figure.
 *
 * Returns OK, INVALID_ARGUMENT (nothing measured, `stats` untouched),
 * ABORTED (a host asked for command mode before or during the row; nothing is
 * reported), OPERATION_FAILED, or NAME_TRUNCATED (measured, but a label was
 * cut). Not reentrant, not ISR-safe - the sample buffer is module-static.
 */
Bench_Status_t Bench_MeasureOperation(const Bench_Operation_t *const operation, uint32_t iteration_count,
                                      Bench_Stats_t *const stats);

/* One CSV row for `stats`, in the column order of Bench_PrintCsvHeader(). */
void Bench_PrintRow(const Bench_Stats_t *const stats);

/* Measure then print. Returns the Bench_MeasureOperation() status. */
Bench_Status_t Bench_RunOperationEx(const Bench_Operation_t *const operation, uint32_t iteration_count,
                                    Bench_Stats_t *const stats);

/* True when that status means a CSV row was actually printed. Nothing is
 * printed when the arguments were rejected, or when the row was abandoned for
 * an abort - and once the abort latch is set every further call returns
 * immediately, so a provider that counted unconditionally would answer
 * "OK rows=4" having printed none. Bench_RunOperationEx() decides to print on
 * exactly this condition, so the rule lives here once. */
static inline bool Bench_WasRowPrinted(Bench_Status_t status)
{
   return (status != BENCH_STATUS_INVALID_ARGUMENT) && (status != BENCH_STATUS_ABORTED);
}

/* Shorthand for the common case with no cleanup hook. */
Bench_Status_t Bench_RunOperation(const char *const scheme_name, const char *const operation_name,
                                  Bench_OperationFunction_t operation_function, void *context, uint32_t iteration_count,
                                  Bench_Stats_t *const stats);

/* The CSV column header, generated from the same table as the rows. */
void Bench_PrintCsvHeader(void);

/* True when `filter` selects `name`: NULL, "" and "*" select everything,
 * anything else must match exactly. Shared by every provider's RUN handling. */
bool Bench_MatchesFilter(const char *const filter, const char *const name);

/* True when `filter` selects at least one of `names`. A provider uses this to
 * skip a scheme whose every operation was filtered out - gate included - so a
 * narrow RUN does not spend seconds proving schemes it will not measure. */
bool Bench_MatchesAnyFilter(const char *const filter, const char *const *const names, size_t name_count);

#endif /* COMPARE_PQC_BENCH_H_ */
