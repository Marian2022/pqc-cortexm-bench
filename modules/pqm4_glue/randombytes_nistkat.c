/* SPDX-License-Identifier: Apache-2.0
 *
 * Scripted randombytes() for the on-device official NIST KAT
 * (CONFIG_PQM4_GLUE_NISTKAT). Instead of a PRNG, it returns bytes from a
 * caller-set feed buffer, so nistkat.c can inject the fixed ACVP seeds
 * (d||z for KeyGen, m for Encaps) and make pqm4's crypto_kem_* reproduce the
 * official ek/dk/c/K byte-for-byte.
 *
 * The build compiles EXACTLY ONE randombytes provider (see CMakeLists.txt):
 * this one, randombytes_kat.c (surf PRNG), or randombytes.c (real CSPRNG).
 * NEVER ship a NISTKAT image - the RNG output is fully attacker-predictable.
 */

#include <stddef.h>
#include <stdint.h>

static const uint8_t *g_feed;
static size_t g_feed_len;
static size_t g_feed_pos;

/* Point randombytes() at the next scripted seed; resets the read cursor. */
void nistkat_feed_set(const uint8_t *buf, size_t len)
{
	g_feed = buf;
	g_feed_len = len;
	g_feed_pos = 0;
}

int randombytes(uint8_t *x, size_t xlen)
{
	for (size_t i = 0; i < xlen; i++) {
		x[i] = (g_feed && g_feed_pos < g_feed_len) ? g_feed[g_feed_pos++] : 0;
	}
	return 0;
}
