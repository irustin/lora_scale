/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Deep-sleep orchestration for the scale node.
 *
 * Each duty cycle the MCU wakes from ESP32-S3 deep sleep (timer- or
 * button-triggered), performs a sample+uplink under an already-restored
 * LoRaWAN session (see main.c session-restore path), optionally opens an
 * interactive window for the OLED/shell, and deep-sleeps again.
 */

#ifndef LORA_SCALE_SLEEP_H_
#define LORA_SCALE_SLEEP_H_

#include <stdbool.h>
#include <stdint.h>

enum scale_wake_cause {
	/* Fresh power-on, external reset, or unrecognised wake source. */
	SCALE_WAKE_RESET = 0,
	/* ESP32-S3 RTC timer expired. Fast uplink path, skip OLED / UI. */
	SCALE_WAKE_TIMER,
	/* USER button (GPIO0) pressed during sleep. Interactive window. */
	SCALE_WAKE_BUTTON,
};

/* Returns why this boot started running. Safe to call any time. */
enum scale_wake_cause scale_sleep_wake_cause(void);

/* Configure RTC-timer + EXT0-button wake sources and enter deep sleep for
 * CONFIG_SCALE_DEEP_SLEEP_PERIOD_SEC. Never returns. The caller must have
 * flushed any pending persistence (LoRaWAN NVM is flushed implicitly by the
 * stack's NvmDataChange callback after every FCnt bump) and powered down
 * heavy peripherals. */
void scale_sleep_deep(void) __attribute__((noreturn));

/* Release the Vext / OLED-rail GPIO hold that was armed before the last
 * deep sleep so power_domain_gpio can drive it normally again. Must be
 * called on non-timer wake-ups (button / reset) before the SSD1306 driver
 * is re-initialized by ui_init(), otherwise the pad stays latched in the
 * off state and the OLED never sees VCC. Safe (no-op) on cold boots. */
void scale_sleep_release_ui_hold(void);

/* Runtime toggle for the deep-sleep cadence. Defaults to enabled on every
 * boot (intentionally NOT persisted -- a power cycle always re-arms the
 * low-power cadence so a misconfigured override can't permanently disable
 * it). Callers gate scale_sleep_deep() on scale_sleep_is_enabled(); when
 * disabled the main loop stays in the active UI path and uplinks continue
 * on their normal cadence. Useful for bench debugging where keeping the
 * shell reachable matters more than power. */
bool scale_sleep_is_enabled(void);
void scale_sleep_set_enabled(bool enabled);

#endif /* LORA_SCALE_SLEEP_H_ */
