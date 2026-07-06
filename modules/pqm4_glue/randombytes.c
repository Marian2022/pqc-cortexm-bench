/* SPDX-License-Identifier: Apache-2.0
 *
 * pqm4 crypto implementations call randombytes(); pqm4's own version is a
 * hardware TRNG driver. We back it with Zephyr's CSPRNG (seeded from the STM32
 * hardware TRNG via CONFIG_ENTROPY_STM32_RNG).
 *
 * Signature matches pqm4/PQClean: `int randombytes(uint8_t *buf, size_t n)`.
 */

#include <stddef.h>
#include <stdint.h>

#include <zephyr/random/random.h>

int randombytes(uint8_t *buf, size_t n)
{
	/* Cryptographically secure; falls back per Kconfig if CSPRNG unavailable. */
	return sys_csrand_get(buf, n);
}
