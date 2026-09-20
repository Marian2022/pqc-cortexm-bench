/*******************************************************************************
 * File name:   bench_stats.c
 *
 * Description: Implementation of BenchStats. Pure integer arithmetic: no
 *              floating point (it would pull soft-float or libm into the image
 *              just to report statistics) and no signed intermediates that
 *              could overflow into undefined behaviour.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "bench_stats.h"

#include <stddef.h>

/************************ Defines *********************************************/

/* Largest deviation whose square still fits in uint64_t: (2^32-1)^2 < 2^64. */
#define MAXIMUM_SQUARABLE_DEVIATION 0xFFFFFFFFULL

#define PARTS_PER_MILLION       1000000ULL
#define MILLISECONDS_PER_SECOND 1000U
#define PERCENT_SCALE           100U

#define PERCENTILE_50 50U
#define PERCENTILE_95 95U
#define PERCENTILE_99 99U

/************************ Public Functions ************************************/

void BenchStats_SortAscending(uint64_t *const values, uint32_t value_count)
{
   uint32_t sorted_count;

   if (values == NULL) {
      return;
   }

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

uint64_t BenchStats_IntegerSquareRoot(uint64_t value)
{
   uint64_t remainder = value;
   uint64_t result = 0U;
   uint64_t bit = 1ULL << 62;

   /* Restoring, base-4 method. */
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

uint32_t BenchStats_CalculateCvPpm(const uint64_t *const samples, uint32_t sample_count, uint64_t mean_cycles)
{
   uint64_t squared_deviation_sum = 0U;
   uint32_t index;

   if ((samples == NULL) || (sample_count == 0U) || (mean_cycles == 0U)) {
      return 0U;
   }

   /* Unsigned domain on purpose: (int64_t)sample - (int64_t)mean can
	 * overflow a signed product, which is undefined behaviour; an absolute
	 * deviation with a saturating accumulator is fully defined. */
   for (index = 0U; index < sample_count; index++) {
      uint64_t deviation =
            (samples[index] > mean_cycles) ? (samples[index] - mean_cycles) : (mean_cycles - samples[index]);
      uint64_t squared_deviation;

      if (deviation > MAXIMUM_SQUARABLE_DEVIATION) {
         return BENCH_STATS_CV_PPM_INVALID;
      }
      squared_deviation = deviation * deviation;
      if (squared_deviation_sum > (UINT64_MAX - squared_deviation)) {
         return BENCH_STATS_CV_PPM_INVALID;
      }
      squared_deviation_sum += squared_deviation;
   }

   /* sqrt(variance) <= 2^32 - 1, so multiplying by 10^6 fits in 64 bits.
	 * A CV above UINT32_MAX ppm is itself reported as saturated. */
   {
      uint64_t cv_ppm =
            (BenchStats_IntegerSquareRoot(squared_deviation_sum / sample_count) * PARTS_PER_MILLION) / mean_cycles;

      if (cv_ppm >= (uint64_t)BENCH_STATS_CV_PPM_INVALID) {
         return BENCH_STATS_CV_PPM_INVALID;
      }
      return (uint32_t)cv_ppm;
   }
}

uint32_t BenchStats_NearestRankIndex(uint32_t value_count, uint32_t percentile)
{
   uint64_t rank;

   if (value_count == 0U) {
      return 0U;
   }
   if (percentile > PERCENT_SCALE) {
      percentile = PERCENT_SCALE;
   }

   /* ceil(p * n / 100) in 64 bits: p * n cannot overflow. */
   rank = (((uint64_t)percentile * (uint64_t)value_count) + (PERCENT_SCALE - 1U)) / PERCENT_SCALE;
   if (rank == 0U) {
      return 0U;
   }
   if (rank > value_count) {
      rank = value_count;
   }

   /* rank <= value_count <= UINT32_MAX, so the narrowing is in range. */
   return (uint32_t)(rank - 1U);
}

uint64_t BenchStats_ReconstructCycleDelta(uint32_t raw_delta_cycles, int64_t elapsed_ms, uint32_t cpu_hz,
                                          uint64_t *const wrap_count)
{
   uint64_t estimated_cycles;
   uint64_t wraps;

   if (wrap_count != NULL) {
      *wrap_count = 0U;
   }
   if ((elapsed_ms <= 0) || (cpu_hz < MILLISECONDS_PER_SECOND)) {
      return (uint64_t)raw_delta_cycles;
   }

   estimated_cycles = (uint64_t)elapsed_ms * ((uint64_t)cpu_hz / MILLISECONDS_PER_SECOND);
   if (estimated_cycles <= (uint64_t)raw_delta_cycles) {
      return (uint64_t)raw_delta_cycles;
   }

   wraps = ((estimated_cycles - (uint64_t)raw_delta_cycles) + (BENCH_STATS_CYCLE_COUNTER_WRAP_SPAN / 2ULL)) /
           BENCH_STATS_CYCLE_COUNTER_WRAP_SPAN;
   if (wrap_count != NULL) {
      *wrap_count = wraps;
   }

   return (wraps * BENCH_STATS_CYCLE_COUNTER_WRAP_SPAN) + (uint64_t)raw_delta_cycles;
}

void BenchStats_Summarize(uint64_t *const samples, uint32_t sample_count, BenchStats_Summary_t *const summary)
{
   uint64_t cycles_sum = 0U;
   uint32_t index;

   if ((samples == NULL) || (summary == NULL) || (sample_count == 0U)) {
      return;
   }

   for (index = 0U; index < sample_count; index++) {
      /* A sum of up to 2^32 samples each below 2^64 could overflow in
		 * theory; the harness bounds the count far below that and a
		 * single cycle count is below 2^40 in practice. Saturate rather
		 * than wrap if that assumption is ever broken. */
      if (cycles_sum > (UINT64_MAX - samples[index])) {
         cycles_sum = UINT64_MAX;
      } else {
         cycles_sum += samples[index];
      }
   }
   summary->cycles_mean = cycles_sum / sample_count;
   summary->coefficient_of_variation_ppm = BenchStats_CalculateCvPpm(samples, sample_count, summary->cycles_mean);

   BenchStats_SortAscending(samples, sample_count);

   summary->cycles_minimum = samples[0];
   summary->cycles_maximum = samples[sample_count - 1U];
   summary->cycles_p50 = samples[BenchStats_NearestRankIndex(sample_count, PERCENTILE_50)];
   summary->cycles_p95 = samples[BenchStats_NearestRankIndex(sample_count, PERCENTILE_95)];
   summary->cycles_p99 = samples[BenchStats_NearestRankIndex(sample_count, PERCENTILE_99)];
   summary->are_percentiles_valid = sample_count >= BENCH_STATS_MINIMUM_SAMPLES_FOR_PERCENTILES;
}
