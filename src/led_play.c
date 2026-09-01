/*******************************************************************************
 * File name:   led_play.c
 *
 * Description: LedPlay - board bring-up mode (-DSCHEME=ledtest): a continuous
 *              light play across the three NUCLEO-H753ZI user LEDs. Use it as
 *              the first smoke test of a fresh board - if the LEDs dance, the
 *              image flashed, the clock tree is up and Zephyr is scheduling,
 *              so bench output from the same board can be trusted.
 *
 *              Board LED topology, from the upstream devicetree: LD1 green and
 *              LD2 yellow are plain GPIO LEDs (aliases led0 / led1); LD3 red
 *              is a PWM LED (alias pwm-led0), so it is driven through the PWM
 *              API rather than GPIO. LedPlay_SetLamp() hides that difference
 *              from the animation.
 *
 *              The file is always compiled, but the body is active only for
 *              SCHEME=ledtest (SCHEME_KIND_LEDS, set by the pqm4_glue CMake).
 *
 * License:     Apache-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#if defined(SCHEME_KIND_LEDS)

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pwm.h>

#include "led_play.h"

/************************ Defines *********************************************/

/* Lamp indices, in physical left-to-right order on the board. The GPIO lamps
 * must come first: LedPlay_SetLamp() uses the index both to select the driver
 * and to index led_play_gpio_lamps. */
#define LED_PLAY_GPIO_LAMP_COUNT 2U   /* 0 = LD1 green, 1 = LD2 yellow. */
#define LED_PLAY_PWM_LAMP_INDEX  2U   /* LD3 red. */
#define LED_PLAY_LAMP_COUNT      3U

/* Dwell per animation step. Fast enough to look deliberate, slow enough that a
 * stuck LED is obvious to the eye. */
#define LED_PLAY_STEP_MS 120U

#define LED_PLAY_BLINK_COUNT 3U
#define LED_PLAY_BREATH_STEPS 3U

/************************ Private Variables ***********************************/

static const struct gpio_dt_spec led_play_gpio_lamps[LED_PLAY_GPIO_LAMP_COUNT] = {
	GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios),
};

/* Full period = fully on, zero pulse = off. */
static const struct pwm_dt_spec led_play_pwm_lamp = PWM_DT_SPEC_GET(DT_ALIAS(pwm_led0));

static bool led_play_is_gpio_lamp_ready[LED_PLAY_GPIO_LAMP_COUNT];
static bool led_play_is_pwm_lamp_ready;

/************************ Private Function Declarations ***********************/

static void LedPlay_SetLamp(uint8_t lamp_index, bool is_on);
static void LedPlay_SetAllLamps(bool is_on);
static uint8_t LedPlay_InitializeLamps(void);

/************************ Public Functions ************************************/

void LedPlay_Run(void)
{
	uint8_t usable_lamp_count = LedPlay_InitializeLamps();

	if (usable_lamp_count == 0U) {
		printk("board-check: no usable LEDs - is this a nucleo_h753zi?\n");
		/* Return rather than spin blindly, so main() still prints its
		 * done sentinel and the host capture terminates cleanly. */
		return;
	}

	printk("board-check: LED light play running (%u/%u LEDs); reset to stop\n",
	       (unsigned int)usable_lamp_count, (unsigned int)LED_PLAY_LAMP_COUNT);

	/* Intentional non-terminating loop: this mode is a visual smoke test
	 * that runs until the operator resets the board. */
	while (true) {
		uint8_t lamp_index;
		uint8_t blink_index;

		/* 1) chase forward: green -> yellow -> red */
		for (lamp_index = 0U; lamp_index < LED_PLAY_LAMP_COUNT; lamp_index++) {
			LedPlay_SetLamp(lamp_index, true);
			k_msleep(LED_PLAY_STEP_MS);
			LedPlay_SetLamp(lamp_index, false);
		}

		/* 2) chase back over the interior lamps only, so the end lamps
		 * are not lit twice in a row and the bounce reads as a bounce. */
		for (lamp_index = LED_PLAY_LAMP_COUNT - 2U; lamp_index >= 1U; lamp_index--) {
			LedPlay_SetLamp(lamp_index, true);
			k_msleep(LED_PLAY_STEP_MS);
			LedPlay_SetLamp(lamp_index, false);
		}

		/* 3) cumulative fill, then drain */
		for (lamp_index = 0U; lamp_index < LED_PLAY_LAMP_COUNT; lamp_index++) {
			LedPlay_SetLamp(lamp_index, true);
			k_msleep(LED_PLAY_STEP_MS);
		}
		for (lamp_index = LED_PLAY_LAMP_COUNT; lamp_index > 0U; lamp_index--) {
			LedPlay_SetLamp(lamp_index - 1U, false);
			k_msleep(LED_PLAY_STEP_MS);
		}

		/* 4) all together, three times */
		for (blink_index = 0U; blink_index < LED_PLAY_BLINK_COUNT; blink_index++) {
			LedPlay_SetAllLamps(true);
			k_msleep(LED_PLAY_STEP_MS);
			LedPlay_SetAllLamps(false);
			k_msleep(LED_PLAY_STEP_MS);
		}

		k_msleep(LED_PLAY_STEP_MS * LED_PLAY_BREATH_STEPS);
	}
}

/************************ Private Functions ***********************************/

/**
 * @brief Configure every lamp and report how many are usable.
 *
 * @return Number of lamps that were brought up successfully.
 *
 * @post led_play_is_gpio_lamp_ready and led_play_is_pwm_lamp_ready describe
 *       which lamps LedPlay_SetLamp() may drive.
 */
static uint8_t LedPlay_InitializeLamps(void)
{
	uint8_t usable_lamp_count = 0U;
	uint8_t lamp_index;

	for (lamp_index = 0U; lamp_index < LED_PLAY_GPIO_LAMP_COUNT; lamp_index++) {
		bool is_ready = gpio_is_ready_dt(&led_play_gpio_lamps[lamp_index]);

		if (is_ready) {
			is_ready = gpio_pin_configure_dt(&led_play_gpio_lamps[lamp_index],
							 GPIO_OUTPUT_INACTIVE) == 0;
		}
		led_play_is_gpio_lamp_ready[lamp_index] = is_ready;

		if (is_ready) {
			usable_lamp_count++;
		} else {
			printk("board-check: GPIO LED %u unavailable\n",
			       (unsigned int)lamp_index);
		}
	}

	led_play_is_pwm_lamp_ready = pwm_is_ready_dt(&led_play_pwm_lamp);
	if (led_play_is_pwm_lamp_ready) {
		usable_lamp_count++;
	} else {
		printk("board-check: PWM red LED unavailable\n");
	}

	return usable_lamp_count;
}

/* An unavailable or out-of-range lamp is silently skipped: the caller already
 * reported it once at start-up, and this runs inside a loop that must not
 * flood the console. Driver status is discarded for the same reason (likely
 * MISRA Rule 17.7 deviation) - a failure here has no recovery in a smoke test
 * whose only output is the LEDs themselves. */
static void LedPlay_SetLamp(uint8_t lamp_index, bool is_on)
{
	if (lamp_index < LED_PLAY_GPIO_LAMP_COUNT) {
		if (led_play_is_gpio_lamp_ready[lamp_index]) {
			(void)gpio_pin_set_dt(&led_play_gpio_lamps[lamp_index],
					      is_on ? 1 : 0);
		}
	} else if (lamp_index == LED_PLAY_PWM_LAMP_INDEX) {
		if (led_play_is_pwm_lamp_ready) {
			(void)pwm_set_pulse_dt(&led_play_pwm_lamp,
					       is_on ? led_play_pwm_lamp.period : 0U);
		}
	} else {
		/* Index outside the board's lamp set; nothing to drive. */
	}
}

static void LedPlay_SetAllLamps(bool is_on)
{
	uint8_t lamp_index;

	for (lamp_index = 0U; lamp_index < LED_PLAY_LAMP_COUNT; lamp_index++) {
		LedPlay_SetLamp(lamp_index, is_on);
	}
}

#endif /* SCHEME_KIND_LEDS */
