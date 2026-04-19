/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "battery.h"

#include <errno.h>
#include <stdint.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/adc/voltage_divider.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/shell/shell.h>

LOG_MODULE_REGISTER(battery, LOG_LEVEL_INF);

#define VBATT_NODE DT_PATH(vbatt)

#if !DT_NODE_EXISTS(VBATT_NODE)
#error "Devicetree must provide a /vbatt voltage-divider node"
#endif

static const struct voltage_divider_dt_spec vbatt =
	VOLTAGE_DIVIDER_DT_SPEC_GET(VBATT_NODE);

/*
 * Heltec V3 switches the battery divider with GPIO37 (gpio1 pin 5), exposed as
 * `adc_ctrl` in the board DTS. On this board revision, the divider is enabled
 * when `adc_ctrl` is driven with logical 0, and disabled with logical 1.
 *
 * The power-domain driver asserts this pin at boot ("ADC Control is now ON").
 * Do not call gpio_pin_configure_dt(..., GPIO_OUTPUT_INACTIVE) in init: for an
 * active-low enable that configures the pin as output-inactive = drive high,
 * which turns the divider off and can leave readings near 0 V at the ADC tap.
 *
 * For each sample: drive `adc_ctrl` to the ON level, wait for the divider to
 * settle, read, then drive it back OFF to save current.
 */
#if DT_NODE_HAS_PROP(DT_NODELABEL(adc_ctrl), enable_gpios)
#define HAVE_ADC_CTRL 1
static const struct gpio_dt_spec adc_ctrl =
	GPIO_DT_SPEC_GET(DT_NODELABEL(adc_ctrl), enable_gpios);
#else
#define HAVE_ADC_CTRL 0
#endif

static bool ready;
#if HAVE_ADC_CTRL
/* Empirically verified on this hardware: 0 enables divider, 1 disables. */
static const uint8_t adc_ctrl_on_level = 0U;
static const uint8_t adc_ctrl_off_level = 1U;
#endif

static int battery_read_tap_uv(int32_t *out_uv)
{
	uint16_t raw = 0U;
	int32_t uv;
	struct adc_sequence seq = {0};
	int rc;

	rc = adc_sequence_init_dt(&vbatt.port, &seq);
	if (rc != 0) {
		return rc;
	}
	seq.buffer = &raw;
	seq.buffer_size = sizeof(raw);
	/* ESP32 ADC driver handles calibration internally. */
	seq.calibrate = false;

	rc = adc_read(vbatt.port.dev, &seq);
	if (rc != 0) {
		return rc;
	}

	uv = (int32_t)raw;
	rc = adc_raw_to_microvolts_dt(&vbatt.port, &uv);
	if (rc != 0) {
		return rc;
	}

	*out_uv = uv;
	return 0;
}

int battery_init(void)
{
	int rc;

	if (ready) {
		return 0;
	}

	if (!adc_is_ready_dt(&vbatt.port)) {
		LOG_ERR("vbatt ADC not ready");
		return -ENODEV;
	}

	rc = adc_channel_setup_dt(&vbatt.port);
	if (rc != 0) {
		LOG_ERR("adc_channel_setup_dt: %d", rc);
		return rc;
	}

#if HAVE_ADC_CTRL
	if (!gpio_is_ready_dt(&adc_ctrl)) {
		LOG_ERR("adc_ctrl GPIO not ready");
		return -ENODEV;
	}
#endif

	ready = true;
	return 0;
}

int battery_read_mv(int32_t *out_mv)
{
	int32_t uv;
	int64_t scaled_uv;
	int rc;

	if (!ready) {
		return -ENODEV;
	}
	if (!out_mv) {
		return -EINVAL;
	}

#if HAVE_ADC_CTRL
	(void)gpio_pin_set_dt(&adc_ctrl, adc_ctrl_on_level);
	k_msleep(20); /* divider + ADC input RC settling */
#endif

	rc = battery_read_tap_uv(&uv);
	if (rc != 0) {
		goto out;
	}

	scaled_uv = uv;
	(void)voltage_divider_scale64_dt(&vbatt, &scaled_uv);
	*out_mv = (int32_t)(scaled_uv / 1000);

out:
#if HAVE_ADC_CTRL
	(void)gpio_pin_set_dt(&adc_ctrl, adc_ctrl_off_level);
#endif
	return rc;
}

static int cmd_batt(const struct shell *sh, size_t argc, char **argv)
{
	int32_t mv;
	int rc;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	rc = battery_read_mv(&mv);
	if (rc != 0) {
		shell_error(sh, "battery read failed: %d", rc);
		return rc;
	}

	shell_print(sh, "vbatt=%d mV", mv);
	return 0;
}

SHELL_CMD_REGISTER(batt, NULL, "Read battery voltage", cmd_batt);
