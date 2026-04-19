/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Short LED pulse on the same cadence as the load-cell sample (heartbeat).
 */

#pragma once

/** Initialize LED devices used for the heartbeat. Safe to call once at boot. */
int heartbeat_led_init(void);

/**
 * One heartbeat pulse: LED on at CONFIG_SCALE_HEARTBEAT_LED_DUTY_PERCENT for
 * CONFIG_SCALE_HEARTBEAT_LED_PULSE_MS, then off. Blocks for the pulse duration.
 * No-op if heartbeat LED is disabled in Kconfig or init failed.
 */
void heartbeat_led_pulse(void);
