/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Battery voltage measurement via the board "vbatt" voltage divider on ADC1
 * channel 0. The divider needs the ADC_CTRL GPIO held active to enable the
 * resistor network; we drive it on demand to avoid leaking current between
 * samples.
 */

#pragma once

#include <stdint.h>

/** Initialize the ADC + divider control GPIO. */
int battery_init(void);

/**
 * Read battery voltage in millivolts. Returns 0 on success, negative errno on
 * failure. The result is the *actual* battery voltage (the divider scaling has
 * been applied).
 */
int battery_read_mv(int32_t *out_mv);
