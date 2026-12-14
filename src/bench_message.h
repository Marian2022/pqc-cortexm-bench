/*******************************************************************************
 * File name:   bench_message.h
 *
 * Description: The one message every signature benchmark signs, whatever the
 *              provider: pqm4, wolfCrypt and Mbed TLS sign byte-identical input,
 *              so a difference between their rows cannot come from the data.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_BENCH_MESSAGE_H_
#define COMPARE_PQC_BENCH_MESSAGE_H_

/************************ Includes ********************************************/

#include <stdint.h>

#include <zephyr/toolchain.h>

/************************ Defines *********************************************/

/* 31 characters plus the terminating NUL, which is signed too. The compiler
 * rejects the initialiser below if it ever grows past this length. */
#define BENCH_MESSAGE_LENGTH_BYTES 32U

/************************ Variables *******************************************/

/* static const in the header: each user gets a read-only copy the compiler can
 * place in flash, and no extra source file is needed for 32 bytes. */
static const uint8_t bench_message_buffer[BENCH_MESSAGE_LENGTH_BYTES] __maybe_unused =
      "compare_pqc_algo benchmark msg.";

#endif /* COMPARE_PQC_BENCH_MESSAGE_H_ */
