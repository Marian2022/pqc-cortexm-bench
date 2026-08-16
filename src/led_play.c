/* SPDX-License-Identifier: Apache-2.0
 *
 * Board bring-up mode (-DSCHEME=ledtest): a continuous "light play" across the
 * three NUCLEO-H753ZI user LEDs. Use it as the first smoke test of a fresh board
 * - if the LEDs dance, the image flashed, the clock tree is up, and Zephyr is
 * scheduling, so bench output can be trusted.
 *
 * Board LED topology (from the upstream devicetree): LD1 green and LD2 yellow are
 * plain GPIO LEDs (aliases led0/led1); LD3 red is a *PWM* LED (alias pwm-led0),
 * so it is driven through the PWM API, not GPIO. lamp() hides that difference.
 *
 * Compiled always, but active only for SCHEME=ledtest (SCHEME_KIND_LEDS set by the
 * pqm4_glue CMake). led_play_run() never returns while any LED is usable.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#if defined(SCHEME_KIND_LEDS)

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pwm.h>

#define LED_COUNT 3        /* index 0 green (gpio), 1 yellow (gpio), 2 red (pwm) */
#define STEP_MS   120

/* Green + yellow: GPIO. */
static const struct gpio_dt_spec gpio_leds[2] = {
	GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios),
};
/* Red: PWM (full period = on, 0 = off). */
static const struct pwm_dt_spec red = PWM_DT_SPEC_GET(DT_ALIAS(pwm_led0));

static bool gpio_ok[2];
static bool red_ok;

static void lamp(int idx, int on)
{
	if (idx < 2) {
		if (gpio_ok[idx]) {
			gpio_pin_set_dt(&gpio_leds[idx], on);
		}
	} else if (red_ok) {
		pwm_set_pulse_dt(&red, on ? red.period : 0);
	}
}

static void all(int on)
{
	for (int i = 0; i < LED_COUNT; i++) {
		lamp(i, on);
	}
}

void led_play_run(void)
{
	int usable = 0;

	for (int i = 0; i < 2; i++) {
		gpio_ok[i] = gpio_is_ready_dt(&gpio_leds[i]) &&
			     gpio_pin_configure_dt(&gpio_leds[i], GPIO_OUTPUT_INACTIVE) == 0;
		if (gpio_ok[i]) {
			usable++;
		} else {
			printk("board-check: GPIO LED %d unavailable\n", i);
		}
	}
	red_ok = pwm_is_ready_dt(&red);
	if (red_ok) {
		usable++;
	} else {
		printk("board-check: PWM red LED unavailable\n");
	}

	if (usable == 0) {
		printk("board-check: no usable LEDs - is this a nucleo_h753zi?\n");
		return;   /* let main print "=== done ===" rather than spin blindly */
	}

	printk("board-check: LED light play running (%d/%d LEDs); reset to stop\n",
	       usable, LED_COUNT);

	while (1) {
		/* 1) chase forward: green -> yellow -> red */
		for (int i = 0; i < LED_COUNT; i++) {
			lamp(i, 1);
			k_msleep(STEP_MS);
			lamp(i, 0);
		}
		/* 2) chase back: yellow only (bounce, no double-hit on the ends) */
		for (int i = LED_COUNT - 2; i >= 1; i--) {
			lamp(i, 1);
			k_msleep(STEP_MS);
			lamp(i, 0);
		}
		/* 3) cumulative fill, then drain */
		for (int i = 0; i < LED_COUNT; i++) {
			lamp(i, 1);
			k_msleep(STEP_MS);
		}
		for (int i = LED_COUNT - 1; i >= 0; i--) {
			lamp(i, 0);
			k_msleep(STEP_MS);
		}
		/* 4) all blink together three times */
		for (int b = 0; b < 3; b++) {
			all(1);
			k_msleep(STEP_MS);
			all(0);
			k_msleep(STEP_MS);
		}
		k_msleep(STEP_MS * 3);   /* short breath before looping */
	}
}

#endif /* SCHEME_KIND_LEDS */
