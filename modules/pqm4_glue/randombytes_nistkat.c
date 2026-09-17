/* SPDX-License-Identifier: Apache-2.0
 *
 * Scripted randombytes() for the on-device official NIST KAT
 * (CONFIG_PQM4_GLUE_RNG_NIST_SCRIPTED, IMAGE=kat). Instead of a PRNG it returns
 * bytes from a caller-set feed, so kat/nistkat.c can inject the fixed ACVP
 * inputs (ML-KEM d||z and m, ML-DSA seed and rnd) and pqm4's own API reproduces
 * NIST's expected outputs byte for byte.
 *
 * Exactly one randombytes() provider is compiled (see CMakeLists.txt). NEVER
 * use this one outside the KAT image - its output is fully predictable, and the
 * build refuses to combine it with any benchmarking image.
 */

#include <stddef.h>
#include <stdint.h>

#include "nistkat.h"
#include "randombytes.h"

static const uint8_t *nistkat_feed_data;
static size_t nistkat_feed_length;
static size_t nistkat_feed_position;

void NistKat_SetRandomFeed(const uint8_t *const data, size_t length)
{
	nistkat_feed_data = data;
	nistkat_feed_length = length;
	nistkat_feed_position = 0U;
}

/* Reads past the end of the feed return zero bytes - which is also exactly the
 * 32-byte rnd that FIPS 204 defines for deterministic ML-DSA signing. */
int randombytes(uint8_t *buf, size_t n)
{
	size_t index;

	for (index = 0U; index < n; index++) {
		if ((nistkat_feed_data != NULL) &&
		    (nistkat_feed_position < nistkat_feed_length)) {
			buf[index] = nistkat_feed_data[nistkat_feed_position];
			nistkat_feed_position++;
		} else {
			buf[index] = 0U;
		}
	}
	return 0;
}
