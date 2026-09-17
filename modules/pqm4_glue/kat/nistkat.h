/*******************************************************************************
 * File name:   nistkat.h
 *
 * Description: NistKat - on-device NIST ACVP known-answer tests for every pqm4
 *              scheme in the registry (IMAGE=kat).
 *
 *              The fixed inputs (d||z, m, seed, rnd) reach pqm4 through a
 *              scripted randombytes() (randombytes_nistkat.c), so pqm4's own
 *              API reproduces NIST's expected outputs byte for byte without
 *              any change to the vendored sources.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef PQM4_GLUE_NISTKAT_H_
#define PQM4_GLUE_NISTKAT_H_

/************************ Includes ********************************************/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/************************ Types ***********************************************/

/* A borrowed byte string. length 0 with data NULL is the empty string. */
typedef struct {
	const uint8_t *data;
	size_t length;
} NistKat_Bytes_t;

/* ML-KEM: one keyGen case, one encapsulation case (decapsulated again with its
 * own dk), and one implicit-rejection case. tcids name the ACVP test cases. */
typedef struct {
	const char *scheme_name;
	uint32_t keygen_tcid;
	NistKat_Bytes_t keygen_d;
	NistKat_Bytes_t keygen_z;
	NistKat_Bytes_t keygen_ek;
	NistKat_Bytes_t keygen_dk;
	uint32_t encap_tcid;
	NistKat_Bytes_t encap_ek;
	NistKat_Bytes_t encap_dk;
	NistKat_Bytes_t encap_m;
	NistKat_Bytes_t encap_c;
	NistKat_Bytes_t encap_k;
	uint32_t reject_tcid;
	NistKat_Bytes_t reject_dk;
	NistKat_Bytes_t reject_c;
	NistKat_Bytes_t reject_k;
} NistKat_KemVector_t;

/* ML-DSA sigGen, external interface, pure (no pre-hash). For the deterministic
 * variant rnd is 32 zero bytes, exactly as FIPS 204 defines it. */
typedef struct {
	uint32_t tcid;
	bool is_deterministic;
	NistKat_Bytes_t sk;
	NistKat_Bytes_t message;
	NistKat_Bytes_t context;
	NistKat_Bytes_t rnd;
	NistKat_Bytes_t signature;
} NistKat_SigGenVector_t;

/* ML-DSA sigVer, external interface, pure. */
typedef struct {
	uint32_t tcid;
	bool is_expected_valid;
	NistKat_Bytes_t pk;
	NistKat_Bytes_t message;
	NistKat_Bytes_t context;
	NistKat_Bytes_t signature;
} NistKat_SigVerVector_t;

typedef struct {
	const char *scheme_name;
	uint32_t keygen_tcid;
	NistKat_Bytes_t keygen_seed;
	NistKat_Bytes_t keygen_pk;
	NistKat_Bytes_t keygen_sk;
	NistKat_SigGenVector_t siggen_deterministic;
	NistKat_SigGenVector_t siggen_hedged;
	NistKat_SigVerVector_t sigver_valid;
	NistKat_SigVerVector_t sigver_invalid;
} NistKat_SignVector_t;

/************************ Public Functions ************************************/

/* Point the scripted randombytes() at the next fixed input and reset its read
 * cursor. Reads past the end return zero bytes. Defined in
 * randombytes_nistkat.c. */
void NistKat_SetRandomFeed(const uint8_t *const data, size_t length);

/* Run every embedded vector against the matching registry scheme. Prints one
 * OK/MISMATCH line per checked field and a final
 * "NISTKAT PASS|FAIL: <n> field(s) mismatched" line. Returns the number of
 * mismatched fields (0 = pass), or a negative value if a scheme was missing
 * from the registry or a call failed outright. */
int NistKat_Run(void);

#endif /* PQM4_GLUE_NISTKAT_H_ */
