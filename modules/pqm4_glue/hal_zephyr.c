/* SPDX-License-Identifier: Apache-2.0
 *
 * Implements pqm4's HAL contract (hal.h) on top of Zephyr. The cycle counter is
 * the same DWT CYCCNT the bench harness uses, reached through the shared
 * cortexm_dwt.h so the two can never disagree about the register map.
 */

#include "hal.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "cortexm_dwt.h"

void hal_setup(const enum clock_mode clock)
{
	ARG_UNUSED(clock); /* Zephyr already configured the 480 MHz clock tree. */
	CortexmDwt_EnableCycleCounter();
}

void hal_send_str(const char *in)
{
	printk("%s\n", in);
}

uint64_t hal_get_time(void)
{
	return (uint64_t)CortexmDwt_ReadCycleCounter();
}
