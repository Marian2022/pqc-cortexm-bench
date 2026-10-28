/*******************************************************************************
 * File name:   command.h
 *
 * Description: Command - a line-oriented control loop on the console UART, so
 *              the host can select providers, schemes, operations and
 *              iteration counts at run time instead of rebuilding.
 *
 *              Protocol (one command per line, replies end with OK or ERR):
 *
 *                CMD                         OK (no-op; hosts retry CMD until answered)
 *                ID                          ID image=<i> git=<sha> dirty=<d> cc=<cc>
 *                INFO                        banner lines, CSV header, then one
 *                                            CELL,<provider>,<scheme>,<op> per cell
 *                MEM                         MEM main_stack=<b> stack_unused=<b>
 *                RUN <prov> <scheme> <op> [iters]
 *                                            gate + one CSV row per selected cell;
 *                                            each of the three may be '*';
 *                                            iters 0/omitted = per-op default
 *                ALL [iters]                 the full autorun sequence
 *                KAT                         known-answer tests (IMAGE=kat only)
 *                NET                         (net images) interface up and LEFT up,
 *                                            '#' status block incl. MAC counters
 *                PING <a.b.c.d> [count]      (net images) ICMPv4 echo FROM the
 *                                            board; OK replies=<n>
 *                BYE                         leave command mode (back to idle)
 *
 *                OK rows=<n>                 success
 *                ERR <code> <text>           1 unknown command, 2 unknown provider,
 *                                            3 provider failed to start, 4 no rows,
 *                                            5 KAT failed or unavailable, 6 bad argument,
 *                                            7 network diagnostic could not run
 *
 *              Lifecycle:
 *                boot     "# ready: send CMD within <ms> ms", then waits
 *                         CONFIG_PQC_COMMAND_WAIT_MS for the line "CMD"
 *                autorun  nothing arrived: "# autorun" and the full sequence,
 *                         so a board reset without a host still produces a
 *                         complete capture. The harness polls the console
 *                         BETWEEN rows, so a late CMD interrupts it at the next
 *                         row boundary ("# autorun interrupted") instead of
 *                         making the host wait minutes for the sequence
 *                idle     "=== done ===" then "# idle: send CMD for command
 *                         mode" - the board keeps listening forever, so a
 *                         host can attach at any time without a reset
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_COMMAND_H_
#define COMPARE_PQC_COMMAND_H_

/************************ Includes ********************************************/

#include <stddef.h>
#include <stdint.h>

#include "bench_provider.h"

/************************ Types ***********************************************/

typedef struct {
   const BenchProvider_t *const *providers; /* in autorun order */
   size_t provider_count;
   /* Full sequence; iteration_count 0 = per-operation defaults. */
   void (*autorun)(uint32_t iteration_count);
   /* Known-answer tests, or NULL when the image has none. Returns 0 on
	 * pass. */
   int (*known_answer_tests)(void);
} Command_Config_t;

/************************ Public Functions ************************************/

/* Boot window, then commands or the autorun, then idle-and-listen forever.
 * Does not return (except when command mode is disabled or the console is not
 * ready, after a single autorun and the done sentinel). */
void Command_Run(const Command_Config_t *const config);

#endif /* COMPARE_PQC_COMMAND_H_ */
