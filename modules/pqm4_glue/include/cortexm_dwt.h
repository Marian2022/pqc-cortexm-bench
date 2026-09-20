/*******************************************************************************
 * File name:   cortexm_dwt.h
 *
 * Description: CortexmDwt - the one definition of the ARMv7-M debug registers
 *              this project touches (CoreDebug DEMCR, DWT CTRL / CYCCNT).
 *
 *              Shared by the bench harness (src/bench.c) and pqm4's HAL
 *              contract (hal_zephyr.c), so the two cannot disagree about where
 *              the cycle counter lives or how it is enabled.
 *
 *              Addressed numerically rather than through CMSIS so no SoC HAL
 *              header is needed. These addresses are architectural (ARMv7-M),
 *              not vendor specific.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef PQM4_GLUE_CORTEXM_DWT_H_
#define PQM4_GLUE_CORTEXM_DWT_H_

/************************ Includes ********************************************/

#include <stdint.h>

/************************ Defines *********************************************/

#define CORTEXM_DWT_CTRL_ADDRESS   0xE0001000UL
#define CORTEXM_DWT_CYCCNT_ADDRESS 0xE0001004UL
#define CORTEXM_DEMCR_ADDRESS      0xE000EDFCUL

#define CORTEXM_DEMCR_TRCENA_MASK       (1UL << 24) /* enables the DWT unit */
#define CORTEXM_DWT_CTRL_CYCCNTENA_MASK (1UL << 0)

/* Memory-mapped 32-bit register access.
 *
 * MISRA deviation (Rule 11.4, integer-to-pointer cast): unavoidable for fixed-
 * address registers, recorded in docs/coding-style.md and confined to these two
 * macros. volatile stops the compiler caching or reordering the accesses.
 * Macros rather than inline functions so the address stays a constant
 * expression. */
#define CORTEXM_REGISTER_READ(address)         (*(volatile uint32_t *)(address))
#define CORTEXM_REGISTER_WRITE(address, value) (*(volatile uint32_t *)(address) = (value))

/************************ Public Functions ************************************/

/* TRCENA must be set before the DWT registers respond; CYCCNT is zeroed first
 * so the counter starts from a known point. Idempotent. */
static inline void CortexmDwt_EnableCycleCounter(void)
{
	CORTEXM_REGISTER_WRITE(CORTEXM_DEMCR_ADDRESS,
			       CORTEXM_REGISTER_READ(CORTEXM_DEMCR_ADDRESS) |
			       CORTEXM_DEMCR_TRCENA_MASK);
	CORTEXM_REGISTER_WRITE(CORTEXM_DWT_CYCCNT_ADDRESS, 0UL);
	CORTEXM_REGISTER_WRITE(CORTEXM_DWT_CTRL_ADDRESS,
			       CORTEXM_REGISTER_READ(CORTEXM_DWT_CTRL_ADDRESS) |
			       CORTEXM_DWT_CTRL_CYCCNTENA_MASK);
}

/* Free-running 32-bit cycle count; wraps every 2^32 cycles. */
static inline uint32_t CortexmDwt_ReadCycleCounter(void)
{
	return CORTEXM_REGISTER_READ(CORTEXM_DWT_CYCCNT_ADDRESS);
}

#endif /* PQM4_GLUE_CORTEXM_DWT_H_ */
