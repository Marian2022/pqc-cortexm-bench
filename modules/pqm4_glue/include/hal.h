/* SPDX-License-Identifier: Apache-2.0
 *
 * Zephyr replacement for pqm4's <hal.h>. pqm4 test/common sources #include this
 * and expect these symbols; we implement them in hal_zephyr.c on top of Zephyr
 * (DWT cycle counter + printk) instead of pqm4's libopencm3 bare-metal HAL.
 */
#ifndef COMPARE_PQC_HAL_H_
#define COMPARE_PQC_HAL_H_

#include <stdint.h>
#include <stddef.h>

enum clock_mode { CLOCK_FAST, CLOCK_BENCHMARK };

void hal_setup(const enum clock_mode clock);
void hal_send_str(const char *in);
uint64_t hal_get_time(void);   /* free-running cycle counter (DWT CYCCNT) */

#endif /* COMPARE_PQC_HAL_H_ */
