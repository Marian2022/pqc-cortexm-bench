/*******************************************************************************
 * File name:   fault.c
 *
 * Description: Fault - a recognisable console sentinel on any fatal error.
 *
 *              Without it a hard fault in the middle of a run (a stack guard
 *              hit, a bus fault in an unported driver) looks, from the host,
 *              exactly like a very slow operation: the capture just waits for
 *              "=== done ===" until its timeout - up to 30 minutes - and then
 *              reports a timeout instead of the crash. host/pqbench/device.py
 *              watches for FAULT_SENTINEL and stops immediately.
 *
 *              Overrides Zephyr's weak k_sys_fatal_error_handler(). Zephyr has
 *              already printed its own register dump by the time this runs.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include <zephyr/fatal.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

/************************ Public Functions ************************************/

void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf)
{
   ARG_UNUSED(esf);

   /* Parsed by host/pqbench/device.py (FAULT_RE). */
   printk("\n=== FAULT reason=%u ===\n", reason);

   /* Halt rather than return: returning would let the kernel abort only the
	 * faulting thread, and a half-working bench that keeps printing rows is
	 * worse than a stopped one. */
   k_fatal_halt(reason);
}
