/*******************************************************************************
 * File name:   led_play.h
 *
 * Description: Public interface of LedPlay - the board bring-up smoke test
 *              built for SCHEME=ledtest.
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_LED_PLAY_H_
#define COMPARE_PQC_LED_PLAY_H_

/************************ Public Functions ************************************/

/**
 * @brief Run a continuous light play across the NUCLEO-H753ZI user LEDs.
 *
 * The first smoke test for a fresh board: if the LEDs dance, the image flashed,
 * the clock tree is up and Zephyr is scheduling, so later bench output can be
 * trusted.
 *
 * @note Does not return while at least one LED is usable - the animation loops
 *       until the board is reset. Returns immediately, after printing a
 *       diagnostic, when no LED could be brought up.
 * @note Only defined when SCHEME_KIND_LEDS is set.
 */
void LedPlay_Run(void);

#endif /* COMPARE_PQC_LED_PLAY_H_ */
