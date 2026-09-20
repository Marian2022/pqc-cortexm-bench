/*******************************************************************************
 * File name:   test_bench_stats.c
 *
 * Description: Host unit tests for src/bench_stats.c - the arithmetic behind
 *              every reported cycle figure. Plain C11, no framework: compiled
 *              and run by scripts/check.py (ctest) with gcc/clang or WSL gcc.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "bench_stats.h"

/************************ Defines *********************************************/

#define CPU_HZ_480_MHZ 480000000U

static unsigned test_failures;
static unsigned test_checks;

#define CHECK_EQ_U64(actual, expected)                                         \
	do {                                                                   \
		uint64_t check_actual = (uint64_t)(actual);                    \
		uint64_t check_expected = (uint64_t)(expected);                \
		test_checks++;                                                 \
		if (check_actual != check_expected) {                          \
			test_failures++;                                       \
			printf("%s:%d: expected %" PRIu64 ", got %" PRIu64 "\n", \
			       __FILE__, __LINE__, check_expected,             \
			       check_actual);                                  \
		}                                                              \
	} while (0)

#define CHECK_TRUE(condition)                                                  \
	do {                                                                   \
		test_checks++;                                                 \
		if (!(condition)) {                                            \
			test_failures++;                                       \
			printf("%s:%d: expected true: %s\n", __FILE__, __LINE__, \
			       #condition);                                    \
		}                                                              \
	} while (0)

/************************ Tests ***********************************************/

static void test_integer_square_root(void)
{
	CHECK_EQ_U64(BenchStats_IntegerSquareRoot(0U), 0U);
	CHECK_EQ_U64(BenchStats_IntegerSquareRoot(1U), 1U);
	CHECK_EQ_U64(BenchStats_IntegerSquareRoot(15U), 3U);
	CHECK_EQ_U64(BenchStats_IntegerSquareRoot(16U), 4U);
	CHECK_EQ_U64(BenchStats_IntegerSquareRoot(17U), 4U);
	CHECK_EQ_U64(BenchStats_IntegerSquareRoot(0xFFFFFFFE00000001ULL), 0xFFFFFFFFULL);
	CHECK_EQ_U64(BenchStats_IntegerSquareRoot(UINT64_MAX), 0xFFFFFFFFULL);
}

static void test_sort(void)
{
	uint64_t values[] = { 5U, 3U, 9U, 1U, 3U, UINT64_MAX, 0U };
	uint32_t index;

	BenchStats_SortAscending(values, 7U);
	for (index = 1U; index < 7U; index++) {
		CHECK_TRUE(values[index - 1U] <= values[index]);
	}
	CHECK_EQ_U64(values[0], 0U);
	CHECK_EQ_U64(values[6], UINT64_MAX);

	/* Zero and one element are no-ops, NULL is tolerated. */
	BenchStats_SortAscending(values, 0U);
	BenchStats_SortAscending(values, 1U);
	BenchStats_SortAscending(NULL, 5U);
}

static void test_nearest_rank(void)
{
	/* The regression this module exists for: with 100 samples the old
	 * floor(n * p / 100) index made p99 == max and p50 the upper median. */
	CHECK_EQ_U64(BenchStats_NearestRankIndex(100U, 50U), 49U);
	CHECK_EQ_U64(BenchStats_NearestRankIndex(100U, 95U), 94U);
	CHECK_EQ_U64(BenchStats_NearestRankIndex(100U, 99U), 98U);
	CHECK_EQ_U64(BenchStats_NearestRankIndex(100U, 100U), 99U);

	CHECK_EQ_U64(BenchStats_NearestRankIndex(1U, 50U), 0U);
	CHECK_EQ_U64(BenchStats_NearestRankIndex(1U, 99U), 0U);
	CHECK_EQ_U64(BenchStats_NearestRankIndex(2U, 50U), 0U);
	CHECK_EQ_U64(BenchStats_NearestRankIndex(3U, 50U), 1U);
	CHECK_EQ_U64(BenchStats_NearestRankIndex(1024U, 99U), 1013U);
	CHECK_EQ_U64(BenchStats_NearestRankIndex(0U, 50U), 0U);
	CHECK_EQ_U64(BenchStats_NearestRankIndex(10U, 250U), 9U);
}

static void test_cv(void)
{
	uint64_t constant[] = { 1000U, 1000U, 1000U, 1000U };
	/* mean 20, population sd 10 -> 500000 ppm. */
	uint64_t spread[] = { 10U, 30U, 10U, 30U };
	uint64_t huge[] = { 0U, 0x200000000ULL };

	CHECK_EQ_U64(BenchStats_CalculateCvPpm(constant, 4U, 1000U), 0U);
	CHECK_EQ_U64(BenchStats_CalculateCvPpm(spread, 4U, 20U), 500000U);
	CHECK_EQ_U64(BenchStats_CalculateCvPpm(spread, 0U, 20U), 0U);
	CHECK_EQ_U64(BenchStats_CalculateCvPpm(spread, 4U, 0U), 0U);
	/* A deviation too large to square must saturate, never wrap. */
	CHECK_EQ_U64(BenchStats_CalculateCvPpm(huge, 2U, 0x100000000ULL),
		     BENCH_STATS_CV_PPM_INVALID);
}

static void test_wrap_reconstruction(void)
{
	uint64_t wraps = 99U;

	/* Short op: nothing to add back. */
	CHECK_EQ_U64(BenchStats_ReconstructCycleDelta(480000U, 1, CPU_HZ_480_MHZ, &wraps),
		     480000U);
	CHECK_EQ_U64(wraps, 0U);

	/* Sub-millisecond op reported as 0 ms elapsed. */
	CHECK_EQ_U64(BenchStats_ReconstructCycleDelta(1234U, 0, CPU_HZ_480_MHZ, &wraps),
		     1234U);

	/* 10 s at 480 MHz = 4.8e9 cycles = one wrap + 505032704. */
	CHECK_EQ_U64(BenchStats_ReconstructCycleDelta(505032704U, 10000,
						      CPU_HZ_480_MHZ, &wraps),
		     4800000000ULL);
	CHECK_EQ_U64(wraps, 1U);

	/* 30 s = 1.44e10 cycles = 3 wraps + 1515098112, with a few ms of uptime
	 * jitter in either direction still rounding to the same wrap count. */
	CHECK_EQ_U64(BenchStats_ReconstructCycleDelta(1515098112U, 30003,
						      CPU_HZ_480_MHZ, &wraps),
		     14400000000ULL);
	CHECK_EQ_U64(wraps, 3U);
	CHECK_EQ_U64(BenchStats_ReconstructCycleDelta(1515098112U, 29997,
						      CPU_HZ_480_MHZ, &wraps),
		     14400000000ULL);

	/* Unknown clock: raw value, never a guess. */
	CHECK_EQ_U64(BenchStats_ReconstructCycleDelta(42U, 10000, 0U, &wraps), 42U);
	CHECK_EQ_U64(BenchStats_ReconstructCycleDelta(42U, 10000, CPU_HZ_480_MHZ, NULL),
		     4294967338ULL);
}

static void test_summarize(void)
{
	uint64_t samples[100];
	BenchStats_Summary_t summary;
	uint32_t index;

	/* 1..100 in reverse order. */
	for (index = 0U; index < 100U; index++) {
		samples[index] = 100U - index;
	}
	BenchStats_Summarize(samples, 100U, &summary);
	CHECK_EQ_U64(summary.cycles_minimum, 1U);
	CHECK_EQ_U64(summary.cycles_maximum, 100U);
	CHECK_EQ_U64(summary.cycles_mean, 50U);
	CHECK_EQ_U64(summary.cycles_p50, 50U);
	CHECK_EQ_U64(summary.cycles_p95, 95U);
	CHECK_EQ_U64(summary.cycles_p99, 99U);
	CHECK_TRUE(summary.are_percentiles_valid);

	/* One sample (RSA keygen): percentiles flagged as not meaningful. */
	samples[0] = 777U;
	BenchStats_Summarize(samples, 1U, &summary);
	CHECK_EQ_U64(summary.cycles_minimum, 777U);
	CHECK_EQ_U64(summary.cycles_maximum, 777U);
	CHECK_EQ_U64(summary.coefficient_of_variation_ppm, 0U);
	CHECK_TRUE(!summary.are_percentiles_valid);
}

/************************ Entry point *****************************************/

int main(void)
{
	test_integer_square_root();
	test_sort();
	test_nearest_rank();
	test_cv();
	test_wrap_reconstruction();
	test_summarize();

	if (test_failures != 0U) {
		printf("bench_stats: %u of %u checks FAILED\n", test_failures, test_checks);
		return EXIT_FAILURE;
	}
	printf("bench_stats: all %u checks passed\n", test_checks);
	return EXIT_SUCCESS;
}
