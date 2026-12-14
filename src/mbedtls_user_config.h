/*******************************************************************************
 * File name:   mbedtls_user_config.h
 *
 * Description: Mbed TLS / TF-PSA-Crypto tuning that Kconfig cannot reach.
 *
 *              Zephyr hard-codes two elliptic-curve knobs at their SLOWEST
 *              settings in zephyr/modules/mbedtls/configs/config-tf-psa-crypto.h:
 *
 *                MBEDTLS_ECP_WINDOW_SIZE       2   (minimum; 6 is the maximum)
 *                MBEDTLS_ECP_FIXED_POINT_OPTIM 0   (no base-point comb table)
 *
 *              Those are `#define`s in an upstream header, not Kconfig symbols,
 *              so no prj.conf fragment can change them. Zephyr's own escape
 *              hatch is CONFIG_TF_PSA_CRYPTO_USER_CONFIG_FILE, a header
 *              included AFTER that one precisely so a project can undefine and
 *              re-set what it ships. That keeps ../zephyr untouched, which is
 *              this project's hard rule.
 *
 *              WHY THIS MATTERS FOR THE THESIS (objective O3): with the stock
 *              settings the classical baseline is roughly an order of magnitude
 *              slower than a properly configured Mbed TLS, which would make PQC
 *              look far better than it is. A "cost of transition" figure taken
 *              against a deliberately hobbled classical implementation is not a
 *              fair comparison and would not survive review. The diagnostic
 *              that isolated it: RSA-2048 measured in a plausible range while
 *              P-256 did not, and the two share the same bignum core - so the
 *              fault had to be in the curve layer, which is exactly what these
 *              two knobs control.
 *
 *              Cost: both trade RAM and Flash for speed. The comb table is
 *              built per curve; on a 1 MB SRAM / 2 MB Flash H7 that is
 *              affordable, and the footprint is recorded per build anyway.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_MBEDTLS_USER_CONFIG_H_
#define COMPARE_PQC_MBEDTLS_USER_CONFIG_H_

/* Window used by the scalar multiplication ladder. Larger windows mean fewer
 * point additions at the cost of a bigger precomputation table. 6 is the
 * maximum Mbed TLS accepts and the usual choice when RAM is not scarce. */
#undef MBEDTLS_ECP_WINDOW_SIZE
#define MBEDTLS_ECP_WINDOW_SIZE 6

/* Precomputed comb table for the curve's base point. Without it, generating a
 * key pair or signing costs the same as an arbitrary-point multiplication -
 * which is why the measured ECDSA sign and ECDH derive rows sat within 3x of
 * each other when base-point work should be markedly cheaper. */
#undef MBEDTLS_ECP_FIXED_POINT_OPTIM
#define MBEDTLS_ECP_FIXED_POINT_OPTIM 1

#endif /* COMPARE_PQC_MBEDTLS_USER_CONFIG_H_ */
