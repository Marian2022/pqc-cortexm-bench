/* SPDX-License-Identifier: Apache-2.0
 *
 * Implements pqm4's HAL contract (hal.h) on top of Zephyr.
 */

#include "hal.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

/* DWT CYCCNT - same core registers the bench harness uses. */
#define DWT_CYCCNT (*(volatile uint32_t *)0xE0001004u)
#define DWT_CTRL   (*(volatile uint32_t *)0xE0001000u)
#define DEMCR      (*(volatile uint32_t *)0xE000EDFCu)
#define DEMCR_TRCENA       (1u << 24)
#define DWT_CTRL_CYCCNTENA (1u << 0)

void hal_setup(const enum clock_mode clock)
{
	ARG_UNUSED(clock); /* Zephyr already configured the 480 MHz clock tree. */
	DEMCR |= DEMCR_TRCENA;
	DWT_CYCCNT = 0;
	DWT_CTRL |= DWT_CTRL_CYCCNTENA;
}

void hal_send_str(const char *in)
{
	printk("%s\n", in);
}

uint64_t hal_get_time(void)
{
	return (uint64_t)DWT_CYCCNT;
}
