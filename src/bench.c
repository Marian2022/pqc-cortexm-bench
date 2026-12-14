/*******************************************************************************
 * File name:   bench.c
 *
 * Description: Implementation of Bench - DWT cycle counting, per-row stack and
 *              heap attribution, trigger GPIO and self-describing CSV output.
 *
 *              Shared by every provider, so all reported numbers come from the
 *              same measurement path and stay comparable. The arithmetic lives
 *              in bench_stats.c, where it is unit-tested on the host.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "bench.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stddef.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/sys/iterable_sections.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/sys_heap.h>

#include "cortexm_dwt.h"
#include "image_features.h"

/************************ Defines *********************************************/

/* STM32H7 configuration sources. These addresses are NOT architectural: on any
 * other SoC they read garbage (e.g. the F1/F4 DBGMCU at 0xE0042000 reads back 0
 * on H7), which would attach silently wrong provenance to every row. So a port
 * must fail to compile here rather than run. */
#if defined(CONFIG_SOC_SERIES_STM32H7X)
/* DBGMCU on STM32H7 is at 0x5C001000 (RM0433). */
#define DBGMCU_IDCODE_ADDRESS 0x5C001000UL
#define FLASH_ACR_ADDRESS     0x52002000UL
#else
#error "bench.c reads STM32H7 DBGMCU/FLASH registers - port Bench_ReadBoardConfiguration() for this SoC"
#endif

/* Architectural (ARMv7-M) System Control Block. */
#define SCB_CCR_ADDRESS 0xE000ED14UL
#define SCB_CCR_IC_MASK (1UL << 17) /* I-cache enable. */
#define SCB_CCR_DC_MASK (1UL << 16) /* D-cache enable. */

#define DBGMCU_DEVICE_ID_MASK    0x00000FFFUL
#define DBGMCU_REVISION_ID_SHIFT 16U
#define DBGMCU_REVISION_ID_MASK  0x0000FFFFUL
#define FLASH_ACR_LATENCY_MASK   0x0000000FUL

/* Iterations of the busy loop used to prove the cycle counter advances. */
#define CYCLE_COUNTER_PROBE_ITERATIONS 1000

/* Row marker on the trigger pin: two pulses of this width, long enough for a
 * 100 kSa/s PPK2 digital channel to resolve them (T1.4.5). */
#define ROW_MARKER_PULSE_COUNT 2U
#define ROW_MARKER_PULSE_US    2000U

/* More wraps than this in one call means more than about 2.5 hours at 480 MHz
 * - implausible for any measured operation, so the uptime-based correction is
 * suspect and the row is flagged. */
#define IMPLAUSIBLE_WRAP_COUNT 1000U

/* How often a long row stops to ask whether a host wants command mode.
 *
 * The console is never read inside a timed call, and the UART has no receive
 * buffer behind uart_poll_in(), so every byte arriving while one runs is
 * overwritten and lost. With rows like 100 x RSA-2048 sign (~27 s) or
 * ML-DSA-87 keygen, that leaves the board deaf for tens of seconds at a time
 * and a host retrying every few seconds is never heard - the interruptible
 * autorun stops working on exactly the images where waiting hurts most.
 *
 * Polling BETWEEN iterations shrinks that deaf window from a whole row to one
 * iteration. It is rate-limited rather than done every time because the poll
 * touches a peripheral and can evict cache lines the next iteration would
 * otherwise find warm: at this interval a fast row finishes before the first
 * poll and is not perturbed at all, while a slow row - the only kind where
 * being deaf matters - becomes interruptible within this bound.
 *
 * Never inside Bench_TimeOneCall(), so no measured window can contain it. */
#define BENCH_ABORT_POLL_INTERVAL_MS 250

#define MAXIMUM_HEAP_PROBES 4U

/* CONFIG_INIT_STACKS fill value (zephyr/kernel/thread.c). */
#define STACK_FILL_BYTE 0xAAU

/* Longest row, worst case: 3 names (61) + 7 cycle counts (140) + 11 small
 * fields (121) + "OP" (2) + image (32) + 22 separators = 378. A row that does
 * not fit is truncated and warned about, never silently cut. */
#define ROW_BUFFER_BYTES 384U

#if defined(CONFIG_INIT_STACKS) && defined(CONFIG_THREAD_STACK_INFO)
#define BENCH_CAN_MEASURE_STACK 1
#else
#define BENCH_CAN_MEASURE_STACK 0
#endif

/************************ Types ***********************************************/

typedef enum {
   BENCH_COLUMN_TAG,  /* literal "OP" */
   BENCH_COLUMN_TEXT, /* NUL-terminated char array member */
   BENCH_COLUMN_BOOL,
   BENCH_COLUMN_U8,
   BENCH_COLUMN_U16,
   BENCH_COLUMN_U32,
   BENCH_COLUMN_U64,
   BENCH_COLUMN_PERCENTILE,   /* uint64_t, blank when percentiles invalid */
   BENCH_COLUMN_OPTIONAL_U32, /* blank when BENCH_NOT_MEASURED */
   BENCH_COLUMN_INT,
   BENCH_COLUMN_IMAGE /* PQC_IMAGE_NAME */
} Bench_ColumnKind_t;

typedef struct {
   const char *name;
   Bench_ColumnKind_t kind;
   size_t offset; /* into Bench_Stats_t; unused for TAG/IMAGE */
} Bench_Column_t;

/************************ Private Macros **************************************/

/* The ONE definition of the CSV schema. Header and rows are both generated
 * from bench_columns[]; host/tests/test_csv_schema.py reads these
 * BENCH_COLUMN("...") names and checks them against host/pqbench/metrics.py.
 * New columns go at the END so older parsers keep their positions. */
#define BENCH_COLUMN(column_name, column_kind, member)  {(column_name), (column_kind), offsetof(Bench_Stats_t, member)}
#define BENCH_COLUMN_CONSTANT(column_name, column_kind) {(column_name), (column_kind), 0U}

/************************ Private Variables ***********************************/

static const Bench_Column_t bench_columns[] = {
      BENCH_COLUMN_CONSTANT("kind", BENCH_COLUMN_TAG),
      BENCH_COLUMN("provider", BENCH_COLUMN_TEXT, provider_name),
      BENCH_COLUMN("scheme", BENCH_COLUMN_TEXT, scheme_name),
      BENCH_COLUMN("op", BENCH_COLUMN_TEXT, operation_name),
      BENCH_COLUMN("cpu_hz", BENCH_COLUMN_U32, cpu_hz),
      BENCH_COLUMN("icache", BENCH_COLUMN_BOOL, is_icache_enabled_hw),
      BENCH_COLUMN("dcache", BENCH_COLUMN_BOOL, is_dcache_enabled_hw),
      BENCH_COLUMN("flash_ws", BENCH_COLUMN_U8, flash_wait_states),
      BENCH_COLUMN("rev", BENCH_COLUMN_U16, revision_id),
      BENCH_COLUMN("iters", BENCH_COLUMN_U32, iteration_count),
      BENCH_COLUMN("min", BENCH_COLUMN_U64, cycles_minimum),
      BENCH_COLUMN("mean", BENCH_COLUMN_U64, cycles_mean),
      BENCH_COLUMN("p50", BENCH_COLUMN_PERCENTILE, cycles_p50),
      BENCH_COLUMN("p95", BENCH_COLUMN_PERCENTILE, cycles_p95),
      BENCH_COLUMN("p99", BENCH_COLUMN_PERCENTILE, cycles_p99),
      BENCH_COLUMN("max", BENCH_COLUMN_U64, cycles_maximum),
      BENCH_COLUMN("cv_ppm", BENCH_COLUMN_U32, coefficient_of_variation_ppm),
      BENCH_COLUMN("first", BENCH_COLUMN_U64, cycles_first),
      BENCH_COLUMN("stack", BENCH_COLUMN_OPTIONAL_U32, stack_used_bytes),
      BENCH_COLUMN("rc", BENCH_COLUMN_INT, last_operation_rc),
      BENCH_COLUMN_CONSTANT("image", BENCH_COLUMN_IMAGE),
      BENCH_COLUMN("heap", BENCH_COLUMN_OPTIONAL_U32, heap_used_bytes),
      BENCH_COLUMN("warmup", BENCH_COLUMN_U32, warmup_count),
};

static Bench_BoardConfig_t bench_board_config;

/* Implementation currently under measurement. "unknown" rather than NULL so a
 * caller that forgets to set it produces an obviously wrong column instead of
 * a crash. Copied into each row, so it only has to outlive the next measure. */
static const char *bench_provider_name = "unknown";

/* Set by the command loop; polled between rows. See Bench_SetInterruptPoll(). */
static bool (*bench_interrupt_poll)(void);
static bool bench_is_aborted;

/* Sample buffer. Static, not automatic: 1024 * 8 B would be 8 KiB of stack,
 * which would land in the very stack figure this harness reports. */
static uint64_t bench_sample_cycles[CONFIG_PQC_BENCH_MAX_SAMPLES];

static char bench_row_buffer[ROW_BUFFER_BYTES];

static const Bench_HeapProbe_t *bench_heap_probes[MAXIMUM_HEAP_PROBES];
static size_t bench_heap_probe_count;

/* Optional bench-trigger GPIO, declared by the board overlay. Absent -> the
 * toggle compiles to nothing. */
#define BENCH_TRIGGER_NODE DT_ALIAS(bench_trigger)
#if DT_NODE_EXISTS(BENCH_TRIGGER_NODE)
#define BENCH_HAS_TRIGGER 1
static const struct gpio_dt_spec bench_trigger_gpio = GPIO_DT_SPEC_GET(BENCH_TRIGGER_NODE, gpios);
static bool bench_is_trigger_ready;
#else
#define BENCH_HAS_TRIGGER 0
#endif

#if defined(CONFIG_SYS_HEAP_RUNTIME_STATS)
static size_t bench_kernel_heap_allocated_at_begin;
#endif

/************************ Private Function Declarations ***********************/

static void Bench_SetTrigger(bool is_active);
static void Bench_PulseRowMarker(void);
static bool Bench_CopyName(char *const destination, size_t destination_bytes, const char *const source);
static uint64_t Bench_TimeOneCall(const Bench_Operation_t *const operation, int *const operation_rc,
                                  uint64_t *const wrap_count);
static uintptr_t Bench_PaintUnusedStack(void);
static uint32_t Bench_ReadStackSincePaint(uintptr_t reference_address);
static void Bench_BeginHeapProbes(void);
static uint32_t Bench_EndHeapProbes(void);
static bool Bench_AppendField(size_t *const used_bytes, const char *const format, ...);
static void Bench_PrintProtocolConfiguration(void);
static void Bench_PrintEntropyConfiguration(void);

#if defined(CONFIG_SYS_HEAP_RUNTIME_STATS)
static void Bench_KernelHeapBegin(void);
static bool Bench_KernelHeapEnd(size_t *const peak_bytes);

static const Bench_HeapProbe_t bench_kernel_heap_probe = {
      .name = "k_heap",
      .begin = Bench_KernelHeapBegin,
      .end = Bench_KernelHeapEnd,
};
#endif

/************************ Public Functions ************************************/

void Bench_SetProvider(const char *const provider_name)
{
   if (provider_name != NULL) {
      bench_provider_name = provider_name;
   }
}

Bench_Status_t Bench_ReadBoardConfiguration(Bench_BoardConfig_t *const board_config)
{
   uint32_t idcode;

   if (board_config == NULL) {
      return BENCH_STATUS_INVALID_ARGUMENT;
   }

   idcode = CORTEXM_REGISTER_READ(DBGMCU_IDCODE_ADDRESS);

   board_config->cpu_hz = (uint32_t)sys_clock_hw_cycles_per_sec();
   board_config->is_icache_enabled_hw = (CORTEXM_REGISTER_READ(SCB_CCR_ADDRESS) & SCB_CCR_IC_MASK) != 0UL;
   board_config->is_dcache_enabled_hw = (CORTEXM_REGISTER_READ(SCB_CCR_ADDRESS) & SCB_CCR_DC_MASK) != 0UL;
   board_config->is_icache_enabled_kconfig = IS_ENABLED(CONFIG_ICACHE);
   board_config->is_dcache_enabled_kconfig = IS_ENABLED(CONFIG_DCACHE);
   /* Masked to 4 bits and 12/16 bits respectively, so every narrowing cast
	 * below is provably in range for its destination type. */
   board_config->flash_wait_states = (uint8_t)(CORTEXM_REGISTER_READ(FLASH_ACR_ADDRESS) & FLASH_ACR_LATENCY_MASK);
   board_config->device_id = (uint16_t)(idcode & DBGMCU_DEVICE_ID_MASK);
   board_config->revision_id = (uint16_t)((idcode >> DBGMCU_REVISION_ID_SHIFT) & DBGMCU_REVISION_ID_MASK);

   return BENCH_STATUS_OK;
}

void Bench_PrintBoardConfiguration(void)
{
   printk("# board: cpu=%u Hz icache=%u(cfg %u) dcache=%u(cfg %u) "
          "flash_ws=%u dev=0x%03x rev=0x%04x\n",
          bench_board_config.cpu_hz, (unsigned int)bench_board_config.is_icache_enabled_hw,
          (unsigned int)bench_board_config.is_icache_enabled_kconfig,
          (unsigned int)bench_board_config.is_dcache_enabled_hw,
          (unsigned int)bench_board_config.is_dcache_enabled_kconfig,
          (unsigned int)bench_board_config.flash_wait_states, (unsigned int)bench_board_config.device_id,
          (unsigned int)bench_board_config.revision_id);

   if (bench_board_config.is_dcache_enabled_kconfig && !bench_board_config.is_dcache_enabled_hw) {
      printk("# WARNING: CONFIG_DCACHE=y but SCB.CCR.DC=0 "
             "(Zephyr #45739) - D-cache is OFF in hardware\n");
   }

   Bench_PrintProtocolConfiguration();
   Bench_PrintEntropyConfiguration();
}

Bench_Status_t Bench_Initialize(void)
{
   Bench_Status_t status = BENCH_STATUS_OK;

   CortexmDwt_EnableCycleCounter();

#if BENCH_HAS_TRIGGER
   bench_is_trigger_ready = false;
   if (gpio_is_ready_dt(&bench_trigger_gpio)) {
      if (gpio_pin_configure_dt(&bench_trigger_gpio, GPIO_OUTPUT_INACTIVE) == 0) {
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

#if defined(CONFIG_SYS_HEAP_RUNTIME_STATS)
   (void)Bench_RegisterHeapProbe(&bench_kernel_heap_probe);
#endif

   return status;
}

Bench_Status_t Bench_VerifyCycleCounter(void)
{
   uint32_t counter_before = CortexmDwt_ReadCycleCounter();
   uint32_t counter_after;
   /* volatile so the compiler cannot delete the loop that is the point of
	 * the probe. */
   volatile int32_t burn_index;

   for (burn_index = 0; burn_index < CYCLE_COUNTER_PROBE_ITERATIONS; burn_index++) {
      /* Intentionally empty: burning cycles is the whole purpose. */
   }

   counter_after = CortexmDwt_ReadCycleCounter();

   if (counter_after == counter_before) {
      printk("# WARNING: DWT CYCCNT not advancing (Zephyr #30322) "
             "- timing results from this build are invalid\n");
      return BENCH_STATUS_COUNTER_STALLED;
   }

   return BENCH_STATUS_OK;
}

uint32_t Bench_GetDefaultIterationCount(void)
{
   return (uint32_t)CONFIG_PQC_BENCH_ITERATIONS;
}

Bench_Status_t Bench_RegisterHeapProbe(const Bench_HeapProbe_t *const probe)
{
   if ((probe == NULL) || (probe->begin == NULL) || (probe->end == NULL) ||
       (bench_heap_probe_count >= MAXIMUM_HEAP_PROBES)) {
      return BENCH_STATUS_INVALID_ARGUMENT;
   }
   bench_heap_probes[bench_heap_probe_count] = probe;
   bench_heap_probe_count++;
   return BENCH_STATUS_OK;
}

void Bench_SetInterruptPoll(bool (*poll_function)(void))
{
   bench_interrupt_poll = poll_function;
   bench_is_aborted = false;
}

bool Bench_IsAborted(void)
{
   /* Poll here too: a provider may spend a long time in gates and setup
	 * between two rows, and the host should not have to wait for it. */
   if (!bench_is_aborted && (bench_interrupt_poll != NULL) && bench_interrupt_poll()) {
      bench_is_aborted = true;
   }
   return bench_is_aborted;
}

void Bench_ClearAbort(void)
{
   bench_is_aborted = false;
}

Bench_Status_t Bench_MeasureOperation(const Bench_Operation_t *const operation, uint32_t iteration_count,
                                      Bench_Stats_t *const stats)
{
   Bench_Status_t status = BENCH_STATUS_OK;
   BenchStats_Summary_t summary;
   uint32_t requested_count;
   uint32_t collected_count = 0U;
   uint32_t warmup_index;
   uint64_t first_cycles = 0U;
   bool is_first_timed = false;
   uint64_t wrap_count_maximum = 0U;
   int operation_rc = 0;
   uintptr_t stack_reference = 0U;
   int64_t last_abort_poll_ms;
   bool is_aborted_mid_row = false;

   if ((operation == NULL) || (operation->scheme_name == NULL) || (operation->operation_name == NULL) ||
       (operation->operation_function == NULL) || (stats == NULL) || (iteration_count == 0U)) {
      return BENCH_STATUS_INVALID_ARGUMENT;
   }

   /* Checked before any work starts, so an interrupted sequence stops at a
	 * row boundary with every finished row already printed. */
   if (Bench_IsAborted()) {
      return BENCH_STATUS_ABORTED;
   }

   (void)memset(stats, 0, sizeof(*stats));
   if (!Bench_CopyName(stats->provider_name, sizeof(stats->provider_name), bench_provider_name) ||
       !Bench_CopyName(stats->scheme_name, sizeof(stats->scheme_name), operation->scheme_name) ||
       !Bench_CopyName(stats->operation_name, sizeof(stats->operation_name), operation->operation_name)) {
      printk("# WARNING: label truncated in row %s/%s\n", stats->scheme_name, stats->operation_name);
      status = BENCH_STATUS_NAME_TRUNCATED;
   }

   requested_count = iteration_count;
   if (requested_count > (uint32_t)CONFIG_PQC_BENCH_MAX_SAMPLES) {
      printk("# WARNING: %s/%s: %u iterations requested, clamped to "
             "CONFIG_PQC_BENCH_MAX_SAMPLES=%u\n",
             stats->scheme_name, stats->operation_name, iteration_count, (unsigned int)CONFIG_PQC_BENCH_MAX_SAMPLES);
      requested_count = (uint32_t)CONFIG_PQC_BENCH_MAX_SAMPLES;
   }

   stats->cpu_hz = bench_board_config.cpu_hz;
   stats->is_icache_enabled_hw = bench_board_config.is_icache_enabled_hw;
   stats->is_dcache_enabled_hw = bench_board_config.is_dcache_enabled_hw;
   stats->flash_wait_states = bench_board_config.flash_wait_states;
   stats->revision_id = bench_board_config.revision_id;
   stats->iteration_count_requested = iteration_count;

   /* Row marker first, then the attribution snapshots: nothing between
	 * the stack repaint and the first call runs anything but the harness. */
   Bench_PulseRowMarker();
   Bench_BeginHeapProbes();
   stack_reference = Bench_PaintUnusedStack();

   for (warmup_index = 0U; warmup_index < (uint32_t)CONFIG_PQC_BENCH_WARMUP_ITERATIONS; warmup_index++) {
      uint64_t wraps = 0U;
      uint64_t cycles = Bench_TimeOneCall(operation, &operation_rc, &wraps);

      if (!is_first_timed) {
         first_cycles = cycles;
         is_first_timed = true;
      }
      /* Unconditional, so a call that failed part-way still releases
       * whatever it did allocate - a partially successful keygen owns a
       * key slot nobody else can reach. The operation's own status is the
       * primary diagnostic, so a cleanup status is only adopted when the
       * operation itself succeeded. */
      if (operation->cleanup_function != NULL) {
         int cleanup_rc = operation->cleanup_function(operation->context);

         if ((operation_rc == 0) && (cleanup_rc != 0)) {
            operation_rc = cleanup_rc;
         }
      }
      stats->warmup_count++;
      if (operation_rc != 0) {
         break;
      }
   }

   last_abort_poll_ms = k_uptime_get();
   while ((operation_rc == 0) && (collected_count < requested_count)) {
      uint64_t wraps = 0U;

      bench_sample_cycles[collected_count] = Bench_TimeOneCall(operation, &operation_rc, &wraps);
      if (!is_first_timed) {
         first_cycles = bench_sample_cycles[collected_count];
         is_first_timed = true;
      }
      if (wraps > wrap_count_maximum) {
         wrap_count_maximum = wraps;
      }
      collected_count++;

      /* Cleanup runs after EVERY call: the last one, and a failed one too,
       * so every iteration leaves the same state behind and a call that
       * failed after allocating still releases what it took. The
       * operation's own status wins, because that is what the rc column
       * reports. A failing operation does no comparable work, so the loop
       * stops rather than averaging it in. */
      if (operation->cleanup_function != NULL) {
         int cleanup_rc = operation->cleanup_function(operation->context);

         if ((operation_rc == 0) && (cleanup_rc != 0)) {
            operation_rc = cleanup_rc;
         }
      }

      /* Give a waiting host a chance to be heard part-way through a long
		 * row; see BENCH_ABORT_POLL_INTERVAL_MS. The row is ABANDONED rather
		 * than reported: a sample set cut short at an arbitrary point is not
		 * a measurement, and printing it would put a row in the CSV that no
		 * protocol knob accounts for. */
      if ((operation_rc == 0) && (collected_count < requested_count) &&
          ((k_uptime_get() - last_abort_poll_ms) >= BENCH_ABORT_POLL_INTERVAL_MS)) {
         last_abort_poll_ms = k_uptime_get();
         if (Bench_IsAborted()) {
            is_aborted_mid_row = true;
            break;
         }
      }
   }

   if (is_aborted_mid_row) {
      /* Balance Bench_BeginHeapProbes() above; the figure is discarded with
		 * the rest of the row. */
      (void)Bench_EndHeapProbes();
      return BENCH_STATUS_ABORTED;
   }

   stats->stack_used_bytes = BENCH_NOT_MEASURED;
   if (stack_reference != 0U) {
      stats->stack_used_bytes = Bench_ReadStackSincePaint(stack_reference);
   }
   stats->heap_used_bytes = Bench_EndHeapProbes();

   stats->iteration_count = collected_count;
   stats->cycles_first = first_cycles;
   stats->wrap_count_maximum = wrap_count_maximum;
   stats->last_operation_rc = operation_rc;

   if (collected_count > 0U) {
      BenchStats_Summarize(bench_sample_cycles, collected_count, &summary);
      stats->cycles_minimum = summary.cycles_minimum;
      stats->cycles_mean = summary.cycles_mean;
      stats->cycles_p50 = summary.cycles_p50;
      stats->cycles_p95 = summary.cycles_p95;
      stats->cycles_p99 = summary.cycles_p99;
      stats->cycles_maximum = summary.cycles_maximum;
      stats->coefficient_of_variation_ppm = summary.coefficient_of_variation_ppm;
      stats->are_percentiles_valid = summary.are_percentiles_valid;
   }

   if (wrap_count_maximum > IMPLAUSIBLE_WRAP_COUNT) {
      printk("# WARNING: %s/%s: %" PRIu64 " CYCCNT wraps in one call is "
             "implausible - uptime-based correction suspect\n",
             stats->scheme_name, stats->operation_name, wrap_count_maximum);
   } else if (wrap_count_maximum > 0U) {
      printk("# note: %s/%s: CYCCNT wrapped (up to %" PRIu64 " time(s) in "
             "one call), corrected from uptime\n",
             stats->scheme_name, stats->operation_name, wrap_count_maximum);
   }

   if (operation_rc != 0) {
      return BENCH_STATUS_OPERATION_FAILED;
   }
   return status;
}

void Bench_PrintRow(const Bench_Stats_t *const stats)
{
   const uint8_t *const record = (const uint8_t *)stats;
   size_t used_bytes = 0U;
   size_t column_index;
   bool is_complete = true;

   if (stats == NULL) {
      return;
   }

   bench_row_buffer[0] = '\0';
   for (column_index = 0U; column_index < ARRAY_SIZE(bench_columns); column_index++) {
      const Bench_Column_t *const column = &bench_columns[column_index];
      const char *const separator = (column_index == 0U) ? "" : ",";
      const uint8_t *const field = &record[column->offset];

      /* Fields are copied out with memcpy rather than read through a
		 * cast pointer: no alignment assumption, no aliasing question. */
      switch (column->kind) {
      case BENCH_COLUMN_TAG:
         is_complete &= Bench_AppendField(&used_bytes, "%sOP", separator);
         break;
      case BENCH_COLUMN_TEXT:
         is_complete &= Bench_AppendField(&used_bytes, "%s%s", separator, (const char *)field);
         break;
      case BENCH_COLUMN_BOOL: {
         bool value;

         (void)memcpy(&value, field, sizeof(value));
         is_complete &= Bench_AppendField(&used_bytes, "%s%u", separator, value ? 1U : 0U);
         break;
      }
      case BENCH_COLUMN_U8: {
         uint8_t value;

         (void)memcpy(&value, field, sizeof(value));
         is_complete &= Bench_AppendField(&used_bytes, "%s%u", separator, (unsigned int)value);
         break;
      }
      case BENCH_COLUMN_U16: {
         uint16_t value;

         (void)memcpy(&value, field, sizeof(value));
         is_complete &= Bench_AppendField(&used_bytes, "%s%u", separator, (unsigned int)value);
         break;
      }
      case BENCH_COLUMN_U32: {
         uint32_t value;

         (void)memcpy(&value, field, sizeof(value));
         is_complete &= Bench_AppendField(&used_bytes, "%s%u", separator, value);
         break;
      }
      case BENCH_COLUMN_U64: {
         uint64_t value;

         (void)memcpy(&value, field, sizeof(value));
         is_complete &= Bench_AppendField(&used_bytes, "%s%" PRIu64, separator, value);
         break;
      }
      case BENCH_COLUMN_PERCENTILE: {
         uint64_t value;

         (void)memcpy(&value, field, sizeof(value));
         if (stats->are_percentiles_valid) {
            is_complete &= Bench_AppendField(&used_bytes, "%s%" PRIu64, separator, value);
         } else {
            is_complete &= Bench_AppendField(&used_bytes, "%s", separator);
         }
         break;
      }
      case BENCH_COLUMN_OPTIONAL_U32: {
         uint32_t value;

         (void)memcpy(&value, field, sizeof(value));
         if (value != BENCH_NOT_MEASURED) {
            is_complete &= Bench_AppendField(&used_bytes, "%s%u", separator, value);
         } else {
            is_complete &= Bench_AppendField(&used_bytes, "%s", separator);
         }
         break;
      }
      case BENCH_COLUMN_INT: {
         int value;

         (void)memcpy(&value, field, sizeof(value));
         is_complete &= Bench_AppendField(&used_bytes, "%s%d", separator, value);
         break;
      }
      case BENCH_COLUMN_IMAGE:
         is_complete &= Bench_AppendField(&used_bytes, "%s%s", separator, PQC_IMAGE_NAME);
         break;
      default:
         is_complete = false;
         break;
      }
   }

   /* One printk per row: a row can never interleave with another thread's
	 * output halfway through. */
   printk("%s\n", bench_row_buffer);
   if (!is_complete) {
      printk("# WARNING: row for %s/%s truncated - raise ROW_BUFFER_BYTES\n", stats->scheme_name,
             stats->operation_name);
   }
}

Bench_Status_t Bench_RunOperationEx(const Bench_Operation_t *const operation, uint32_t iteration_count,
                                    Bench_Stats_t *const stats)
{
   Bench_Status_t status = Bench_MeasureOperation(operation, iteration_count, stats);

   /* Nothing was measured in these two cases, so there is no row to print. */
   if (Bench_WasRowPrinted(status)) {
      Bench_PrintRow(stats);
   }
   return status;
}

Bench_Status_t Bench_RunOperation(const char *const scheme_name, const char *const operation_name,
                                  Bench_OperationFunction_t operation_function, void *context, uint32_t iteration_count,
                                  Bench_Stats_t *const stats)
{
   const Bench_Operation_t operation = {
         .scheme_name = scheme_name,
         .operation_name = operation_name,
         .operation_function = operation_function,
         .cleanup_function = NULL,
         .context = context,
   };

   return Bench_RunOperationEx(&operation, iteration_count, stats);
}

void Bench_PrintCsvHeader(void)
{
   size_t used_bytes = 0U;
   size_t column_index;
   bool is_complete = true;

   bench_row_buffer[0] = '\0';
   for (column_index = 0U; column_index < ARRAY_SIZE(bench_columns); column_index++) {
      is_complete &=
            Bench_AppendField(&used_bytes, "%s%s", (column_index == 0U) ? "" : ",", bench_columns[column_index].name);
   }
   printk("%s\n", bench_row_buffer);
   if (!is_complete) {
      printk("# WARNING: CSV header truncated\n");
   }
}

bool Bench_MatchesFilter(const char *const filter, const char *const name)
{
   if ((filter == NULL) || (filter[0] == '\0') || (strcmp(filter, BENCH_FILTER_ANY) == 0)) {
      return true;
   }
   if (name == NULL) {
      return false;
   }
   return strcmp(filter, name) == 0;
}

bool Bench_MatchesAnyFilter(const char *const filter, const char *const *const names, size_t name_count)
{
   size_t index;

   if (names == NULL) {
      return false;
   }
   for (index = 0U; index < name_count; index++) {
      if (Bench_MatchesFilter(filter, names[index])) {
         return true;
      }
   }
   return false;
}

/************************ Private Functions ***********************************/

/* Called inside the measured window, so it does exactly one thing.
 *
 * MISRA deviation (Rule 17.7, unused return value): gpio_pin_set_dt()'s status
 * is deliberately discarded. Checking it would add a branch to every measured
 * iteration, and the pin was validated once in Bench_Initialize(). */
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

/* Two 2 ms pulses before each row, outside any measured window, so an energy
 * capture can be sliced into rows by edge pattern alone. */
static void Bench_PulseRowMarker(void)
{
#if BENCH_HAS_TRIGGER
   uint32_t pulse_index;

   if (!bench_is_trigger_ready) {
      return;
   }
   for (pulse_index = 0U; pulse_index < ROW_MARKER_PULSE_COUNT; pulse_index++) {
      Bench_SetTrigger(true);
      k_busy_wait(ROW_MARKER_PULSE_US);
      Bench_SetTrigger(false);
      k_busy_wait(ROW_MARKER_PULSE_US);
   }
#endif
}

static bool Bench_CopyName(char *const destination, size_t destination_bytes, const char *const source)
{
   int written = snprintk(destination, destination_bytes, "%s", (source != NULL) ? source : "");

   return (written >= 0) && ((size_t)written < destination_bytes);
}

/* One timed call. The uptime reads sit OUTSIDE the CYCCNT bracket and exist
 * only to count counter wraps; the trigger and the optional interrupt lock are
 * outside it too. */
static uint64_t Bench_TimeOneCall(const Bench_Operation_t *const operation, int *const operation_rc,
                                  uint64_t *const wrap_count)
{
   int64_t uptime_start_ms;
   int64_t uptime_end_ms;
   uint32_t cycles_start;
   uint32_t cycles_end;
#if defined(CONFIG_PQC_BENCH_LOCK_IRQS)
   unsigned int irq_key;
#endif

   uptime_start_ms = k_uptime_get();
   Bench_SetTrigger(true);
#if defined(CONFIG_PQC_BENCH_LOCK_IRQS)
   irq_key = irq_lock();
#endif
   cycles_start = CortexmDwt_ReadCycleCounter();
   *operation_rc = operation->operation_function(operation->context);
   cycles_end = CortexmDwt_ReadCycleCounter();
#if defined(CONFIG_PQC_BENCH_LOCK_IRQS)
   irq_unlock(irq_key);
#endif
   Bench_SetTrigger(false);
   uptime_end_ms = k_uptime_get();

   /* Unsigned 32-bit subtraction is exact modulo 2^32; the reconstruction
	 * adds back the whole wraps the modulo discarded. */
   return BenchStats_ReconstructCycleDelta(cycles_end - cycles_start, uptime_end_ms - uptime_start_ms,
                                           bench_board_config.cpu_hz, wrap_count);
}

#if BENCH_CAN_MEASURE_STACK
/* Repaint the unused part of the current thread's stack with the
 * CONFIG_INIT_STACKS fill byte, so the next high-water scan sees only what the
 * coming row uses. The stack's own high-water mark only ever grows, so without
 * this every row would inherit the deepest operation measured before it.
 *
 * Safety: painting stops CONFIG_PQC_BENCH_STACK_PAINT_MARGIN bytes below this
 * frame. An exception taken during the memset stacks its frame (up to 104 B with
 * the FPU extended frame) just below the current stack pointer, and a context
 * switch pushes the callee-saved and FPU registers there too - all well inside
 * the margin. stack_info.start is already past the MPU guard region
 * (arch/arm/core/cortex_m/thread.c), so the guard is never written.
 *
 * __noinline keeps this frame below the caller's, so the returned reference is
 * a stable point just under Bench_MeasureOperation(). Returns 0 if the stack is
 * too shallow to paint. */
static __noinline uintptr_t Bench_PaintUnusedStack(void)
{
   uint8_t frame_marker = 0U;
   const struct k_thread *const thread = k_current_get();
   const uintptr_t stack_start = thread->stack_info.start;
   const uintptr_t frame_address = (uintptr_t)&frame_marker;
   const uintptr_t margin = (uintptr_t)CONFIG_PQC_BENCH_STACK_PAINT_MARGIN;

   if ((frame_address <= stack_start) || ((frame_address - stack_start) <= margin)) {
      return 0U;
   }

   /* MISRA deviation (Rule 11.6): an address held as an integer is turned
	 * back into a pointer to the thread's own unused stack region. */
   (void)memset((void *)stack_start, (int)STACK_FILL_BYTE, (frame_address - margin) - stack_start);
   return frame_address;
}

/* Bytes used below `reference_address` since the last repaint. The scan stops
 * at the paint boundary, so an operation using less than the margin reports
 * exactly the margin - documented as "at most" in the banner. */
static uint32_t Bench_ReadStackSincePaint(uintptr_t reference_address)
{
   const uintptr_t stack_start = k_current_get()->stack_info.start;
   uintptr_t cursor = stack_start;

   while ((cursor < reference_address) && (*(const uint8_t *)cursor == STACK_FILL_BYTE)) {
      cursor++;
   }
   if (cursor >= reference_address) {
      return 0U;
   }

   /* Bounded by the thread's stack size, far below UINT32_MAX. */
   return (uint32_t)(reference_address - cursor);
}
#else
static uintptr_t Bench_PaintUnusedStack(void)
{
   return 0U;
}

static uint32_t Bench_ReadStackSincePaint(uintptr_t reference_address)
{
   ARG_UNUSED(reference_address);
   return BENCH_NOT_MEASURED;
}
#endif /* BENCH_CAN_MEASURE_STACK */

static void Bench_BeginHeapProbes(void)
{
   size_t probe_index;

   for (probe_index = 0U; probe_index < bench_heap_probe_count; probe_index++) {
      bench_heap_probes[probe_index]->begin();
   }
}

static uint32_t Bench_EndHeapProbes(void)
{
   size_t probe_index;
   size_t peak_sum = 0U;
   bool is_any_measured = false;

   for (probe_index = 0U; probe_index < bench_heap_probe_count; probe_index++) {
      size_t peak_bytes = 0U;

      if (bench_heap_probes[probe_index]->end(&peak_bytes)) {
         peak_sum += peak_bytes;
         is_any_measured = true;
      }
   }
   if (!is_any_measured) {
      return BENCH_NOT_MEASURED;
   }
   return (peak_sum >= (size_t)BENCH_NOT_MEASURED) ? (BENCH_NOT_MEASURED - 1U) : (uint32_t)peak_sum;
}

static bool Bench_AppendField(size_t *const used_bytes, const char *const format, ...)
{
   va_list arguments;
   int written;

   if (*used_bytes >= (sizeof(bench_row_buffer) - 1U)) {
      return false;
   }

   va_start(arguments, format);
   written = vsnprintk(&bench_row_buffer[*used_bytes], sizeof(bench_row_buffer) - *used_bytes, format, arguments);
   va_end(arguments);

   if (written < 0) {
      return false;
   }
   if ((size_t)written >= (sizeof(bench_row_buffer) - *used_bytes)) {
      *used_bytes = sizeof(bench_row_buffer) - 1U;
      return false;
   }
   *used_bytes += (size_t)written;
   return true;
}

/* The measurement protocol this image runs. A captured log states it, so two
 * datasets can be checked for comparability from their logs alone. */
static void Bench_PrintProtocolConfiguration(void)
{
   printk("# build: image=%s git=%s dirty=%d cc=%s\n", PQC_IMAGE_NAME, PQC_BUILD_GIT, PQC_BUILD_DIRTY, PQC_BUILD_CC);
   printk("# protocol: iters=%u max_samples=%u warmup=%u irq_lock=%u "
          "main_stack=%u sys_heap=%u mbedtls_heap=%u\n",
          (unsigned int)CONFIG_PQC_BENCH_ITERATIONS, (unsigned int)CONFIG_PQC_BENCH_MAX_SAMPLES,
          (unsigned int)CONFIG_PQC_BENCH_WARMUP_ITERATIONS, IS_ENABLED(CONFIG_PQC_BENCH_LOCK_IRQS) ? 1U : 0U,
          (unsigned int)CONFIG_MAIN_STACK_SIZE, (unsigned int)CONFIG_HEAP_MEM_POOL_SIZE,
#if defined(CONFIG_MBEDTLS_HEAP_SIZE)
          (unsigned int)CONFIG_MBEDTLS_HEAP_SIZE
#else
          0U
#endif
   );
#if BENCH_CAN_MEASURE_STACK
   printk("# note: stack = bytes used below the harness frame during that row; "
          "a value of %u means at most %u\n",
          (unsigned int)CONFIG_PQC_BENCH_STACK_PAINT_MARGIN, (unsigned int)CONFIG_PQC_BENCH_STACK_PAINT_MARGIN);
#endif
#if defined(PQC_RELOCATION)
   printk("# relocation: %s\n", PQC_RELOCATION);
#endif
   if (IS_ENABLED(CONFIG_PQC_BENCH_LOCK_IRQS)) {
      printk("# WARNING: interrupts are locked around measured calls - "
             "RTOS-overhead experiment only, not comparable\n");
   }
}

static void Bench_PrintEntropyConfiguration(void)
{
   const char *pqm4_rng = "none";

   if (IS_ENABLED(CONFIG_PQM4_GLUE_RNG_NIST_SCRIPTED)) {
      pqm4_rng = "nist-scripted";
   } else if (IS_ENABLED(CONFIG_PQM4_GLUE_RNG_SURF)) {
      pqm4_rng = "surf-prng";
   } else if (PQC_FEATURE_PQM4) {
      pqm4_rng = "zephyr-csprng";
   }

#if DT_HAS_CHOSEN(zephyr_entropy)
   printk("# rng: pqm4_randombytes=%s entropy=%s(%s) csprng=%s\n", pqm4_rng,
          DT_NODE_FULL_NAME(DT_CHOSEN(zephyr_entropy)),
          device_is_ready(DEVICE_DT_GET(DT_CHOSEN(zephyr_entropy))) ? "ready" : "NOT READY",
          IS_ENABLED(CONFIG_CSPRNG_ENABLED) ? "enabled" : "absent");
   if (!device_is_ready(DEVICE_DT_GET(DT_CHOSEN(zephyr_entropy)))) {
      printk("# WARNING: entropy device not ready - RNG-dependent rows "
             "are invalid\n");
   }
#else
   printk("# rng: pqm4_randombytes=%s entropy=none\n", pqm4_rng);
#endif
}

#if defined(CONFIG_SYS_HEAP_RUNTIME_STATS)
/* Kernel heaps (k_malloc and every K_HEAP_DEFINE): current usage is recorded
 * and each heap's peak reset to it, so the row reports only its own growth. */
static void Bench_KernelHeapBegin(void)
{
   size_t allocated_bytes = 0U;

   STRUCT_SECTION_FOREACH(k_heap, heap) {
      struct sys_memory_stats heap_stats;

      if (sys_heap_runtime_stats_get(&heap->heap, &heap_stats) == 0) {
         allocated_bytes += heap_stats.allocated_bytes;
      }
      (void)sys_heap_runtime_stats_reset_max(&heap->heap);
   }
   bench_kernel_heap_allocated_at_begin = allocated_bytes;
}

static bool Bench_KernelHeapEnd(size_t *const peak_bytes)
{
   size_t peak_sum = 0U;

   STRUCT_SECTION_FOREACH(k_heap, heap) {
      struct sys_memory_stats heap_stats;

      if (sys_heap_runtime_stats_get(&heap->heap, &heap_stats) == 0) {
         peak_sum += heap_stats.max_allocated_bytes;
      }
   }
   *peak_bytes =
         (peak_sum > bench_kernel_heap_allocated_at_begin) ? (peak_sum - bench_kernel_heap_allocated_at_begin) : 0U;
   return true;
}
#endif /* CONFIG_SYS_HEAP_RUNTIME_STATS */
