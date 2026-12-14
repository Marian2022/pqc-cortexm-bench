/* SPDX-License-Identifier: Apache-2.0
 *
 * DETERMINISTIC randombytes() for the KAT image only (CONFIG_PQM4_GLUE_RNG_SURF).
 *
 * This is a verbatim reproduction of the deterministic PRNG used by pqm4/mupq's
 * test-vector harness (mupq/crypto_kem/testvectors.c and crypto_sign/testvectors.c):
 * D. J. Bernstein's "surf" generator from SUPERCOP, seeded with the digits of pi.
 * Reproducing it here (rather than editing pqm4) lets an on-device fixed-seed run
 * produce the EXACT same key/ciphertext/signature stream as the host
 * `testvectors-host` binary, so the two digests can be compared directly (O1).
 *
 * The build system compiles exactly one randombytes() provider - see
 * modules/pqm4_glue/CMakeLists.txt. NEVER ship a KAT image as a product: the
 * output of this RNG is public and fully predictable.
 *
 * pqm4's testvectors binary starts every scheme from the initial seed state, so
 * kat/surfkat.c calls RandomBytesKat_Reset() before each registry scheme; that
 * is what lets one image reproduce six separate host runs.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "surfkat.h"

typedef uint32_t uint32;

static uint32 seed[32] = { 3,1,4,1,5,9,2,6,5,3,5,8,9,7,9,3,
			   2,3,8,4,6,2,6,4,3,3,8,3,2,7,9,5 };
static uint32 in[12];
static uint32 out[8];
static int outleft = 0;

#define ROTATE(x, b) (((x) << (b)) | ((x) >> (32 - (b))))
#define MUSH(i, b)   x = t[i] += (((x ^ seed[i]) + sum) ^ ROTATE(x, b));

static void surf(void)
{
	uint32 t[12];
	uint32 x;
	uint32 sum = 0;
	int r, i, loop;

	for (i = 0; i < 12; ++i) {
		t[i] = in[i] ^ seed[12 + i];
	}
	for (i = 0; i < 8; ++i) {
		out[i] = seed[24 + i];
	}
	x = t[11];
	for (loop = 0; loop < 2; ++loop) {
		for (r = 0; r < 16; ++r) {
			sum += 0x9e3779b9;
			MUSH(0, 5)  MUSH(1, 7)  MUSH(2, 9)  MUSH(3, 13)
			MUSH(4, 5)  MUSH(5, 7)  MUSH(6, 9)  MUSH(7, 13)
			MUSH(8, 5)  MUSH(9, 7)  MUSH(10, 9) MUSH(11, 13)
		}
		for (i = 0; i < 8; ++i) {
			out[i] ^= t[i + 4];
		}
	}
}

void RandomBytesKat_Reset(void)
{
	/* The seed is constant; only the counter and output buffer advance. */
	(void)memset(in, 0, sizeof(in));
	(void)memset(out, 0, sizeof(out));
	outleft = 0;
}

int randombytes(uint8_t *x, size_t xlen)
{
	while (xlen > 0) {
		if (!outleft) {
			if (!++in[0]) {
				if (!++in[1]) {
					if (!++in[2]) {
						++in[3];
					}
				}
			}
			surf();
			outleft = 8;
		}
		*x = out[--outleft];
		++x;
		--xlen;
	}
	return 0;
}
