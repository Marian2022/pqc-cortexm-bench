/* SPDX-License-Identifier: Apache-2.0
 *
 * randombytes() contract header for the pqm4 sources.
 *
 * pqm4/mupq expects <randombytes.h> on the include path; upstream it is a
 * symlink to pqclean/common/randombytes.h. That pqclean header additionally
 * does `#define randombytes PQCLEAN_randombytes`, which would NOT match the
 * plain `randombytes` our glue implements (randombytes.c / randombytes_kat.c).
 * It is also a symlink, so on a native-Windows git checkout (core.symlinks
 * =false) it materializes as a text stub and fails to compile.
 *
 * Since this glue module owns the randombytes contract, we provide the header
 * here. modules/pqm4_glue/include is first on the include path, so this
 * shadows the mupq stub on every platform - consistent and self-contained.
 *
 * Signature matches modules/pqm4_glue/randombytes.c and PQClean:
 *   int randombytes(uint8_t *buf, size_t n);
 */
#ifndef PQM4_GLUE_RANDOMBYTES_H
#define PQM4_GLUE_RANDOMBYTES_H

#include <stddef.h>
#include <stdint.h>

int randombytes(uint8_t *buf, size_t n);

#endif /* PQM4_GLUE_RANDOMBYTES_H */
