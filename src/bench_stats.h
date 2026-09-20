/*******************************************************************************
 * File name:   bench_stats.h
 *
 * Description: BenchStats - the pure arithmetic behind every reported figure:
 *              sorting, percentiles, coefficient of variation and cycle-counter
 *              wrap reconstruction.
 *
 *              No Zephyr, no hardware, no I/O: this file compiles unchanged on
 *              the host, where tests/host_c/test_bench_stats.c exercises it.
 *              A bug here produces a wrong number that looks right, which is
 *              exactly why it is kept testable off-target.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_BENCH_STATS_H_
#define COMPARE_PQC_BENCH_STATS_H_

/************************ Includes ********************************************/

#include <stdbool.h>
#include <stdint.h>

/************************ Defines *********************************************/

/* Variance accumulator saturated. Deliberately absurd (429496.73 %) so the
 * host sees an obvious error rather than a plausible lie. */
#define BENCH_STATS_CV_PPM_INVALID UINT32_MAX

/* One wrap of the 32-bit DWT CYCCNT. */
#define BENCH_STATS_CYCLE_COUNTER_WRAP_SPAN 0x100000000ULL

/* Below this many samples, p95/p99 are not distinguishable from the maximum
 * and p50 carries little information: the row reports them as blank rather
 * than printing three copies of one sample under percentile names. */
#define BENCH_STATS_MINIMUM_SAMPLES_FOR_PERCENTILES 20U

/************************ Types ***********************************************/

typedef struct {
   uint64_t cycles_minimum;
   uint64_t cycles_mean;
   uint64_t cycles_p50;
   uint64_t cycles_p95;
   uint64_t cycles_p99;
   uint64_t cycles_maximum;
   uint32_t coefficient_of_variation_ppm; /* BENCH_STATS_CV_PPM_INVALID if saturated */
   bool are_percentiles_valid;            /* false below the minimum sample count */
} BenchStats_Summary_t;

/************************ Public Functions ************************************/

/* Ascending in-place insertion sort. Bounded by the sample buffer size, where
 * O(n^2) costs well under a millisecond and needs no scratch memory. */
void BenchStats_SortAscending(uint64_t *const values, uint32_t value_count);

/* floor(sqrt(value)), exact over the full uint64_t range. */
uint64_t BenchStats_IntegerSquareRoot(uint64_t value);

/* Population standard deviation over the mean, in parts per million. Returns 0
 * for an empty set or a zero mean, BENCH_STATS_CV_PPM_INVALID on saturation. */
uint32_t BenchStats_CalculateCvPpm(const uint64_t *const samples, uint32_t sample_count, uint64_t mean_cycles);

/* Nearest-rank percentile index into an ascending array of value_count
 * elements: ceil(percentile * n / 100) - 1, clamped to [0, n - 1]. With n = 100
 * this gives p50 = [49], p95 = [94], p99 = [98] - so p99 is not simply the
 * maximum. value_count must be nonzero; percentile is 1..100. */
uint32_t BenchStats_NearestRankIndex(uint32_t value_count, uint32_t percentile);

/* Recover a cycle count from a 32-bit delta that may have wrapped, using the
 * coarse wall-clock interval as an independent estimate. One wrap is about
 * 8.95 s at 480 MHz while the uptime clock is accurate to a millisecond or two,
 * so rounding to the nearest whole wrap is unambiguous. wrap_count (optional)
 * receives the number of wraps added back. */
uint64_t BenchStats_ReconstructCycleDelta(uint32_t raw_delta_cycles, int64_t elapsed_ms, uint32_t cpu_hz,
                                          uint64_t *const wrap_count);

/* Sort `samples` in place and summarise them. sample_count must be nonzero. */
void BenchStats_Summarize(uint64_t *const samples, uint32_t sample_count, BenchStats_Summary_t *const summary);

#endif /* COMPARE_PQC_BENCH_STATS_H_ */
