/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * OLED + button user interface state machine. Owns the display and the USER
 * key. Calibration sequencing pulls samples from the NAU7802 via a callback
 * so the UI does not have to know the I2C details.
 *
 * Pages (cycled with short presses while display is on):
 *   0  Weight (grams + raw)
 *   1  LoRaWAN status (joined / DR / RSSI)
 *   2  Identity (node id + DevEUI tail)
 *   3  Battery & uptime
 *
 * Long press (CONFIG_SCALE_LONG_PRESS_MS) on a status page enters calibration.
 * Long press on a calibration screen cancels back to the status pages.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Live status pushed in by main(); rendered by the active page. */
struct ui_status {
	int32_t  raw;            /* most recent NAU7802 reading             */
	int32_t  grams;          /* raw -> grams via cal (0 if uncalibrated) */
	bool     have_sample;    /* true after first successful sample      */
	int32_t  vbatt_mv;       /* battery voltage in mV (<=0 if unknown)  */
	bool     lw_joined;      /* LoRaWAN OTAA join completed             */
	int      last_lw_ret;    /* last lorawan_send() rc                  */
	int8_t   last_rssi;      /* last downlink RSSI (0 if none)          */
	int8_t   last_snr;       /* last downlink SNR  (0 if none)          */
	uint32_t uplinks;        /* number of successful uplinks            */
};

/**
 * Single-shot sampler used by calibration to pull a fresh raw reading.
 * Returns 0 on success, negative errno on failure.
 */
typedef int (*ui_raw_sampler_t)(int32_t *out_raw);

/** Initialize OLED + button; UI starts in the OFF state. */
int ui_init(ui_raw_sampler_t sampler);

/**
 * Push the latest status snapshot. Safe to call from any thread; the next UI
 * tick will redraw if needed.
 */
void ui_set_status(const struct ui_status *s);

/**
 * Run one UI tick: poll button, advance state machine, redraw if needed. Call
 * every CONFIG_SCALE_BUTTON_POLL_MS from a single thread.
 */
void ui_tick(void);

/** True if the UI is currently in any calibration screen. */
bool ui_in_calibration(void);

/** k_uptime_get_32() timestamp of the last UI activity (button press or
 *  state change). Main uses this to decide when to return to deep sleep. */
uint32_t ui_last_activity_ms(void);
