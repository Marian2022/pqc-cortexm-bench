/*******************************************************************************
 * File name:   kat_classic.h
 *
 * Description: KatClassic - known-answer checks for the classical baselines
 *              (thesis objective O3), run in IMAGE=kat alongside the NIST ACVP
 *              tests for the PQC schemes, so every provider in the comparison
 *              has conformance evidence and not just a round trip.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_KAT_CLASSIC_H_
#define COMPARE_PQC_KAT_CLASSIC_H_

/************************ Public Functions ************************************/

/* ECDSA P-256 (RFC 6979 A.2.5 deterministic signature, verify, tamper reject)
 * and RSA-2048 PKCS#1 v1.5 (OpenSSL-computed signature, verify, tamper
 * reject), through the Mbed TLS PSA API. Prints one line per check and
 * "KAT PASS|FAIL (<scheme>)". Returns the number of failed checks (0 = pass),
 * or a negative PSA status if PSA could not start. */
int KatClassic_Run(void);

#endif /* COMPARE_PQC_KAT_CLASSIC_H_ */
