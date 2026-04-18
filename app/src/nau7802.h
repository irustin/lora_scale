/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Minimal NAU7802 helper (register-level I2C). Zephyr does not ship an
 * upstream NAU7802 sensor driver; this is enough to bring the device up and
 * poll 24-bit conversion results for prototyping.
 */

#ifndef NAU7802_H_
#define NAU7802_H_

#include <stdint.h>

#include <zephyr/drivers/i2c.h>

int nau7802_init(const struct i2c_dt_spec *bus);
int nau7802_read_raw(const struct i2c_dt_spec *bus, int32_t *out_raw);

#endif /* NAU7802_H_ */
