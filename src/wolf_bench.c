/* SPDX-License-Identifier: Apache-2.0
 *
 * wolfSSL / wolfCrypt image (SCHEME=wolf-*).
 *
 * STAGE 1 - wiring only. The single question this answers is whether wolfSSL's
 * Zephyr module builds, links and runs against Zephyr 4.4 on this board. It
 * calls one hash and reports the library version; no PQC, no TLS, no sockets.
 * Everything else in the wolfSSL plan sits on top of this, so it is worth
 * isolating from every other variable.
 *
 * STAGE 2 will add the ML-KEM / ML-DSA benchmarks, driven through the same
 * bench_run() harness as the pqm4 images so the two crypto providers are
 * measured identically. Note the fairness caveat in conf/wolfssl.conf: the
 * stock Zephyr settings select the SIZE-optimized ML-KEM paths, which must be
 * switched to the speed paths before comparing against pqm4's m4fspeed.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <wolfssl/wolfcrypt/settings.h>
#include <wolfssl/version.h>
#include <wolfssl/wolfcrypt/sha256.h>

/* "abc" - the SHA-256 test vector from FIPS 180-4, so a wrong answer is
 * recognisable rather than merely different. */
static const byte kTestMsg[] = { 'a', 'b', 'c' };
static const byte kTestExpect[WC_SHA256_DIGEST_SIZE] = {
	0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
	0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
	0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
	0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
};

void wolf_bench_run(void)
{
	byte digest[WC_SHA256_DIGEST_SIZE];
	wc_Sha256 sha;
	int rc;

	printk("# wolfSSL %s (crypto-only build)\n", LIBWOLFSSL_VERSION_STRING);

	rc = wc_InitSha256(&sha);
	if (rc != 0) {
		printk("SELFTEST FAIL (wolfcrypt sha256 init) rc=%d\n", rc);
		return;
	}
	rc = wc_Sha256Update(&sha, kTestMsg, (word32)sizeof(kTestMsg));
	if (rc == 0) {
		rc = wc_Sha256Final(&sha, digest);
	}
	wc_Sha256Free(&sha);

	if (rc != 0) {
		printk("SELFTEST FAIL (wolfcrypt sha256) rc=%d\n", rc);
		return;
	}

	for (int i = 0; i < WC_SHA256_DIGEST_SIZE; i++) {
		if (digest[i] != kTestExpect[i]) {
			printk("SELFTEST FAIL (wolfcrypt sha256 mismatch at %d)\n", i);
			return;
		}
	}

	printk("SELFTEST PASS (wolfcrypt sha256, FIPS 180-4 \"abc\")\n");
	printk("# wolfSSL module builds and runs on Zephyr - "
	       "ready for the ML-KEM / ML-DSA benchmarks\n");

#if defined(WOLFSSL_HAVE_MLKEM)
	printk("# WOLFSSL_HAVE_MLKEM is defined\n");
#else
	printk("# WARNING: WOLFSSL_HAVE_MLKEM NOT defined - check "
	       "CONFIG_WOLFSSL_MLKEM\n");
#endif
#if defined(WOLFSSL_HAVE_MLDSA)
	printk("# WOLFSSL_HAVE_MLDSA is defined\n");
#else
	printk("# WARNING: WOLFSSL_HAVE_MLDSA NOT defined - check "
	       "CONFIG_WOLFSSL_MLDSA\n");
#endif
}
