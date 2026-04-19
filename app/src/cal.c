/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "cal.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_string_conv.h>

#include "nvs_store.h"

LOG_MODULE_REGISTER(cal, LOG_LEVEL_INF);

static struct k_mutex lock;
static struct cal_data cur;
static bool ready;

static void load_field(uint16_t key, int32_t *dst, int32_t fallback)
{
	int32_t v;
	ssize_t rc;

	rc = nvs_store_read(key, &v, sizeof(v));
	*dst = (rc == (ssize_t)sizeof(v)) ? v : fallback;
}

int cal_init(void)
{
	int rc;

	k_mutex_init(&lock);

	rc = nvs_store_init();
	if (rc != 0) {
		return rc;
	}

	load_field(NVS_KEY_CAL_OFFSET, &cur.offset, 0);
	load_field(NVS_KEY_CAL_SLOPE_NUM, &cur.slope_num, 0);
	load_field(NVS_KEY_CAL_SLOPE_DEN, &cur.slope_den, 0);

	ready = true;
	LOG_INF("cal: offset=%d slope=%d/%d (valid=%d)", cur.offset, cur.slope_num,
		cur.slope_den, cal_is_valid() ? 1 : 0);
	return 0;
}

bool cal_is_valid(void)
{
	return cur.slope_den != 0 && cur.slope_num != 0;
}

void cal_get(struct cal_data *out)
{
	k_mutex_lock(&lock, K_FOREVER);
	*out = cur;
	k_mutex_unlock(&lock);
}

int32_t cal_raw_to_milligrams(int32_t raw)
{
	int64_t mg;

	if (!cal_is_valid()) {
		return 0;
	}

	mg = (int64_t)(raw - cur.offset) * 1000 * cur.slope_den;
	mg /= cur.slope_num;
	return (int32_t)mg;
}

int32_t cal_raw_to_grams(int32_t raw)
{
	int64_t g;

	if (!cal_is_valid()) {
		return 0;
	}

	g = (int64_t)(raw - cur.offset) * cur.slope_den;
	if (g >= 0) {
		g = (g + cur.slope_num / 2) / cur.slope_num;
	} else {
		g = (g - cur.slope_num / 2) / cur.slope_num;
	}
	return (int32_t)g;
}

int cal_set_zero(int32_t raw_at_zero)
{
	int rc;

	if (!ready) {
		return -ENODEV;
	}

	k_mutex_lock(&lock, K_FOREVER);
	rc = nvs_store_write(NVS_KEY_CAL_OFFSET, &raw_at_zero, sizeof(raw_at_zero));
	if (rc == 0) {
		cur.offset = raw_at_zero;
	}
	k_mutex_unlock(&lock);
	return rc;
}

int cal_set_full(int32_t raw_at_full, int32_t grams)
{
	int rc;
	int32_t num;

	if (!ready) {
		return -ENODEV;
	}

	if (grams <= 0) {
		return -EINVAL;
	}

	k_mutex_lock(&lock, K_FOREVER);
	num = raw_at_full - cur.offset;
	if (num == 0) {
		k_mutex_unlock(&lock);
		return -EINVAL;
	}

	rc = nvs_store_write(NVS_KEY_CAL_SLOPE_NUM, &num, sizeof(num));
	if (rc == 0) {
		cur.slope_num = num;
		rc = nvs_store_write(NVS_KEY_CAL_SLOPE_DEN, &grams, sizeof(grams));
		if (rc == 0) {
			cur.slope_den = grams;
		}
	}
	k_mutex_unlock(&lock);
	return rc;
}

int cal_clear(void)
{
	int rc1, rc2, rc3;

	if (!ready) {
		return -ENODEV;
	}

	k_mutex_lock(&lock, K_FOREVER);
	rc1 = nvs_store_delete(NVS_KEY_CAL_OFFSET);
	rc2 = nvs_store_delete(NVS_KEY_CAL_SLOPE_NUM);
	rc3 = nvs_store_delete(NVS_KEY_CAL_SLOPE_DEN);
	cur.offset = 0;
	cur.slope_num = 0;
	cur.slope_den = 0;
	k_mutex_unlock(&lock);

	if (rc1 != 0) return rc1;
	if (rc2 != 0) return rc2;
	if (rc3 != 0) return rc3;
	return 0;
}

/* ------------------------------------------------------------------------- */
/* Shell                                                                     */
/* ------------------------------------------------------------------------- */

static int cmd_cal_show(const struct shell *sh, size_t argc, char **argv)
{
	struct cal_data c;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	cal_get(&c);
	shell_print(sh, "offset=%d slope=%d/%d (%s)", c.offset, c.slope_num, c.slope_den,
		    cal_is_valid() ? "valid" : "uncalibrated");
	return 0;
}

static int cmd_cal_clear(const struct shell *sh, size_t argc, char **argv)
{
	int rc;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	rc = cal_clear();
	if (rc != 0) {
		shell_error(sh, "clear failed: %d", rc);
		return rc;
	}

	shell_print(sh, "calibration cleared");
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(sub_cal,
	SHELL_CMD(show, NULL, "Show calibration", cmd_cal_show),
	SHELL_CMD(clear, NULL, "Clear calibration", cmd_cal_clear),
	SHELL_SUBCMD_SET_END
);
SHELL_CMD_REGISTER(cal, &sub_cal, "Load-cell calibration", NULL);
