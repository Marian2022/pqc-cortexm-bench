/*******************************************************************************
 * File name:   surfkat.h
 *
 * Description: SurfKat - replay pqm4's own testvectors sequence for every
 *              registry scheme under its deterministic 'surf' PRNG and print a
 *              SHAKE256 digest per scheme, to compare with pqm4's host binary
 *              (IMAGE=kat with CONFIG_PQM4_GLUE_RNG_SURF, src/kat/README.md).
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef PQM4_GLUE_SURFKAT_H_
#define PQM4_GLUE_SURFKAT_H_

/************************ Public Functions ************************************/

/* Restart the surf PRNG from its initial (pi-digit) state. Defined in
 * randombytes_kat.c. */
void RandomBytesKat_Reset(void);

/* Print "KAT digest <scheme> = <64 hex>" for every registry scheme. Returns 0
 * if every scheme ran (correctness is decided by comparing the digests with the
 * host), negative if a pqm4 call failed. */
int SurfKat_Run(void);

#endif /* PQM4_GLUE_SURFKAT_H_ */
