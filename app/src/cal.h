/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Two-point load-cell calibration:
 *
 *   grams = (raw - offset) * slope_num / slope_den
 *
 *   offset      = raw counts measured with 0 g on the scale.
 *   slope_num   = (raw_at_full - offset)
 *   slope_den   = full-scale weight in grams (e.g. 3600).
 *
 * Calibration data is persisted in NVS via nvs_store.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

struct cal_data {
	int32_t offset;
	int32_t slope_num;
	int32_t slope_den;
};

/** Default full-scale weight used by the UI calibration flow. */
#define CAL_FULL_GRAMS_DEFAULT 3600

/** Load calibration from NVS (zeros if unset). */
int cal_init(void);

/** True iff a usable (non-zero denominator) calibration is loaded. */
bool cal_is_valid(void);

/** Convert raw ADC counts to milligrams (signed). Returns 0 if uncalibrated. */
int32_t cal_raw_to_milligrams(int32_t raw);

/** Convert raw ADC counts to grams (signed, rounded). Returns 0 if uncalibrated. */
int32_t cal_raw_to_grams(int32_t raw);

/** Read current calibration (snapshot). */
void cal_get(struct cal_data *out);

/**
 * Set zero-point: raw counts that correspond to 0 g. Persists to NVS.
 */
int cal_set_zero(int32_t raw_at_zero);

/**
 * Set full-scale point: raw counts at @p grams. Persists to NVS and uses the
 * current zero-point as the offset.
 */
int cal_set_full(int32_t raw_at_full, int32_t grams);

/** Clear calibration in NVS (after this, cal_is_valid() == false). */
int cal_clear(void);
