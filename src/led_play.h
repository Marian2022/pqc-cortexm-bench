/*******************************************************************************
 * File name:   led_play.h
 *
 * Description: LedPlay - board bring-up smoke test (IMAGE=ledtest).
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_LED_PLAY_H_
#define COMPARE_PQC_LED_PLAY_H_

/************************ Public Functions ************************************/

/* Animates the user LEDs until reset; returns immediately if no LED is usable.
 * If the LEDs dance, the image flashed and Zephyr is scheduling. */
void LedPlay_Run(void);

#endif /* COMPARE_PQC_LED_PLAY_H_ */
