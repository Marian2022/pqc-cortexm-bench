/*******************************************************************************
 * File name:   net_diag.h
 *
 * Description: NetDiag - network diagnostics for the console (images with the
 *              `net` feature). Not a benchmark: nothing here prints a CSV row.
 *
 *              Exists because "the board does not answer ping" has two very
 *              different causes on this bench - the interface is simply held
 *              down between transport rows (NetBench_Prepare), or frames never
 *              make it onto the wire - and the PC side alone cannot tell them
 *              apart. These commands answer it from the board side, including
 *              the Ethernet MAC's own hardware frame counters.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_NET_DIAG_H_
#define COMPARE_PQC_NET_DIAG_H_

/************************ Includes ********************************************/

#include <stdint.h>

/************************ Defines *********************************************/

/* PING with no count, and the most a single command may request (each echo
 * waits up to NET_DIAG_PING_TIMEOUT_MS, so this bounds the command's length). */
#define NET_DIAG_PING_DEFAULT_COUNT 4U
#define NET_DIAG_PING_MAXIMUM_COUNT 100U

/************************ Public Functions ************************************/

/**
 * @brief  Console `NET`: bring the default interface up and LEAVE it up, so the
 *         board answers ARP and ping from the PC afterwards, then print one
 *         '#'-prefixed status block - applied address, MAC address (flagged if
 *         it can never work), link state and the Ethernet MAC's hardware
 *         counters.
 *
 * @return 0 when the link came up, negative when it did not (the status block
 *         is printed either way).
 */
int NetDiag_ShowStatus(void);

/**
 * @brief  Console `PING <a.b.c.d> [count]`: send ICMPv4 echo requests FROM the
 *         board, one at a time, and report each reply or timeout, a summary,
 *         and how far the MAC's transmit/receive counters moved meanwhile.
 *
 * @param  address  Dotted-quad IPv4 destination.
 * @param  count    Requests to send, 1..NET_DIAG_PING_MAXIMUM_COUNT.
 *
 * @return Number of replies received, or negative if no request could be sent
 *         at all (bad address, no link, ICMP context unavailable).
 */
int NetDiag_Ping(const char *const address, uint32_t count);

#endif /* COMPARE_PQC_NET_DIAG_H_ */
