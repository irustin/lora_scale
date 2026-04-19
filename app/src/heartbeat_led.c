/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * GPIO35 white LED on Heltec WiFi LoRa 32 V3: `led0` (gpio-leds) and optional
 * dimming via `pwm_led0` (pwm-leds). Full brightness uses GPIO only so the PWM
 * peripheral stays idle between pulses.
 */

#include "heartbeat_led.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/led.h>
#include <zephyr/kernel.h>

#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(heartbeat_led, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_SCALE_HEARTBEAT_LED)

#define GPIO_LED_NODE   DT_ALIAS(led0)
#define PWM_LED_NODE    DT_ALIAS(pwm_led0)

#define GPIO_LEDS_DEV   DEVICE_DT_GET(DT_PARENT(GPIO_LED_NODE))
#define PWM_LEDS_DEV    DEVICE_DT_GET(DT_PARENT(PWM_LED_NODE))

#define GPIO_LED_INDEX  DT_NODE_CHILD_IDX(GPIO_LED_NODE)
#define PWM_LED_INDEX   DT_NODE_CHILD_IDX(PWM_LED_NODE)

static bool hb_ok;
#endif

int heartbeat_led_init(void)
{
#if !IS_ENABLED(CONFIG_SCALE_HEARTBEAT_LED)
	return 0;
#else
	if (!device_is_ready(GPIO_LEDS_DEV)) {
		LOG_WRN("gpio heartbeat LED controller not ready");
		hb_ok = false;
		return -ENODEV;
	}

	if (CONFIG_SCALE_HEARTBEAT_LED_DUTY_PERCENT < 100) {
		if (!device_is_ready(PWM_LEDS_DEV)) {
			LOG_WRN("PWM heartbeat LED not ready (duty %u%%)",
				(unsigned)CONFIG_SCALE_HEARTBEAT_LED_DUTY_PERCENT);
			hb_ok = false;
			return -ENODEV;
		}
	}

	hb_ok = true;
	return 0;
#endif
}

void heartbeat_led_pulse(void)
{
#if !IS_ENABLED(CONFIG_SCALE_HEARTBEAT_LED)
	return;
#else
	int rc;

	if (!hb_ok) {
		return;
	}

	if (CONFIG_SCALE_HEARTBEAT_LED_DUTY_PERCENT >= 100) {
		rc = led_on(GPIO_LEDS_DEV, GPIO_LED_INDEX);
		if (rc != 0) {
			LOG_DBG("led_on: %d", rc);
			return;
		}
		k_msleep(CONFIG_SCALE_HEARTBEAT_LED_PULSE_MS);
		(void)led_off(GPIO_LEDS_DEV, GPIO_LED_INDEX);
		return;
	}

	rc = led_set_brightness(PWM_LEDS_DEV, PWM_LED_INDEX,
				(uint8_t)CONFIG_SCALE_HEARTBEAT_LED_DUTY_PERCENT);
	if (rc != 0) {
		LOG_DBG("led_set_brightness: %d", rc);
		return;
	}
	k_msleep(CONFIG_SCALE_HEARTBEAT_LED_PULSE_MS);
	(void)led_set_brightness(PWM_LEDS_DEV, PWM_LED_INDEX, 0U);
#endif
}
