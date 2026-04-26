/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ui.h"

#include <errno.h>
#include <string.h>

#include <zephyr/devicetree.h>
#include <zephyr/display/cfb.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include "cal.h"
#include "lw_keys.h"
#include "node_id.h"

LOG_MODULE_REGISTER(ui, LOG_LEVEL_INF);

#if !DT_HAS_CHOSEN(zephyr_display)
#error "ui requires chosen zephyr,display"
#endif

#if !DT_HAS_ALIAS(sw0)
#error "ui requires alias sw0"
#endif

static const struct device *const oled = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
static const struct gpio_dt_spec btn = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);

/* ------------------------------------------------------------------------- */
/* OLED helpers                                                              */
/* ------------------------------------------------------------------------- */

static bool oled_ready;
static bool oled_lit;
static uint8_t line_step = 16U;
static uint8_t max_lines = 4U;

static int oled_hw_init_once(void)
{
	int rc;
	uint8_t fw, fh;

	if (oled_ready) {
		return 0;
	}

	/* SSD1306 is marked zephyr,deferred-init in app.overlay so its
	 * POST_KERNEL init does not try to talk to the chip when Vext is
	 * held off on deep-sleep timer wakes. Kick it off now that we know
	 * the UI actually wants the display and Vext is powered. */
	if (!device_is_ready(oled)) {
		rc = device_init(oled);
		if (rc != 0) {
			return rc;
		}
	}

	rc = display_set_pixel_format(oled, PIXEL_FORMAT_MONO10);
	if (rc != 0) {
		rc = display_set_pixel_format(oled, PIXEL_FORMAT_MONO01);
		if (rc != 0) {
			return rc;
		}
	}

	rc = cfb_framebuffer_init(oled);
	if (rc != 0) {
		return rc;
	}

	/*
	 * Pick the densest built-in font that still leaves room for at least
	 * 3 lines on the panel; default CFB fonts are 10x16 / 15x24 / 20x32.
	 * We prefer the smallest because pages need 4 lines on a 128x64 panel.
	 */
	uint16_t panel_w = 128, panel_h = 64;
	struct display_capabilities caps;

	display_get_capabilities(oled, &caps);
	panel_w = caps.x_resolution ? caps.x_resolution : panel_w;
	panel_h = caps.y_resolution ? caps.y_resolution : panel_h;

	uint8_t nfonts = cfb_get_numof_fonts(oled);
	uint8_t best = 0;
	uint8_t best_h = 255;

	for (uint8_t i = 0; i < nfonts; i++) {
		if (cfb_get_font_size(oled, i, &fw, &fh) != 0) {
			continue;
		}
		if (fh < best_h && fw > 0) {
			best_h = fh;
			best = i;
		}
	}

	if (cfb_framebuffer_set_font(oled, best) == 0 &&
	    cfb_get_font_size(oled, best, &fw, &fh) == 0 && fw > 0 && fh > 0) {
		line_step = fh; /* tight pack so 4 rows fit on 128x64 */
		max_lines = (uint8_t)(panel_h / fh);
		if (max_lines > 4U) {
			max_lines = 4U;
		}
		LOG_INF("OLED %ux%u, font %ux%u -> %u rows", panel_w, panel_h, fw,
			fh, max_lines);
	} else {
		ARG_UNUSED(panel_w);
	}

	oled_ready = true;
	oled_lit = false;
	(void)display_blanking_on(oled);
	return 0;
}

static void oled_unblank(void)
{
	if (oled_hw_init_once() != 0) {
		return;
	}
	if (!oled_lit) {
		(void)display_blanking_off(oled);
		oled_lit = true;
	}
}

static void oled_blank(void)
{
	if (!oled_ready || !oled_lit) {
		return;
	}
	(void)display_blanking_on(oled);
	oled_lit = false;
}

/*
 * Render up to 4 lines of text. NULL entries are skipped. Lines past the
 * panel's row capacity (max_lines) are dropped to keep things readable on
 * smaller screens.
 */
static void oled_draw_lines(const char *l0, const char *l1, const char *l2, const char *l3)
{
	const char *lines[4] = {l0, l1, l2, l3};

	if (!oled_ready) {
		return;
	}
	cfb_framebuffer_clear(oled, false);
	for (uint8_t i = 0; i < 4U && i < max_lines; i++) {
		if (lines[i]) {
			cfb_print(oled, lines[i], 0, line_step * i);
		}
	}
	(void)cfb_framebuffer_finalize(oled);
}

/* ------------------------------------------------------------------------- */
/* State machine                                                             */
/* ------------------------------------------------------------------------- */

enum ui_state {
	S_OFF = 0,
	S_PAGE,
	S_CAL_ZERO,
	S_CAL_FULL,
	S_CAL_DONE,
};

#define NUM_PAGES 4

enum btn_evt {
	EV_NONE = 0,
	EV_SHORT,
	EV_LONG,
};

static struct {
	enum ui_state state;
	uint8_t       page;
	uint32_t      last_activity_ms;
	uint32_t      done_at_ms;
	bool          dirty;
	struct ui_status status;
	struct k_mutex   status_lock;
	ui_raw_sampler_t sampler;

	/* button tracking */
	bool          btn_held;        /* logical "pressed" state */
	uint32_t      btn_press_ms;
	bool          long_fired;      /* long event already emitted while held */
} ui;

static uint32_t now_ms(void)
{
	return k_uptime_get_32();
}

static void touch_activity(void)
{
	ui.last_activity_ms = now_ms();
}

static bool btn_logical_pressed(void)
{
	int v = gpio_pin_get_dt(&btn);
	return v == 1; /* gpio_pin_get_dt returns logical level (active = 1) */
}

static enum btn_evt btn_poll(void)
{
	bool pressed = btn_logical_pressed();
	uint32_t t = now_ms();
	enum btn_evt ev = EV_NONE;

	if (pressed && !ui.btn_held) {
		ui.btn_held = true;
		ui.btn_press_ms = t;
		ui.long_fired = false;
	} else if (pressed && ui.btn_held && !ui.long_fired) {
		if ((t - ui.btn_press_ms) >= (uint32_t)CONFIG_SCALE_LONG_PRESS_MS) {
			ui.long_fired = true;
			ev = EV_LONG;
		}
	} else if (!pressed && ui.btn_held) {
		ui.btn_held = false;
		if (!ui.long_fired) {
			uint32_t held = t - ui.btn_press_ms;
			if (held >= 30U) { /* debounce */
				ev = EV_SHORT;
			}
		}
		ui.long_fired = false;
	}

	return ev;
}

/* ------------------------------------------------------------------------- */
/* Page rendering                                                            */
/* ------------------------------------------------------------------------- */

static void format_eui_tail(char *out, size_t n, const uint8_t *eui, size_t len)
{
	if (len < 4) {
		snprintk(out, n, "----");
		return;
	}
	snprintk(out, n, "%02x%02x%02x%02x",
		 eui[len - 4], eui[len - 3], eui[len - 2], eui[len - 1]);
}

/*
 * Page text is constrained to ~12 chars/line to fit on a 128x64 OLED with
 * the 10x16 default font (max 12 columns x 4 rows). Keep labels terse.
 */
static void render_page(void)
{
	struct ui_status s;
	char l0[16], l1[16], l2[16], l3[16];

	k_mutex_lock(&ui.status_lock, K_FOREVER);
	s = ui.status;
	k_mutex_unlock(&ui.status_lock);

	switch (ui.page) {
	case 0: { /* Weight */
		snprintk(l0, sizeof(l0), "Weight  1/%d", NUM_PAGES);
		if (!s.have_sample) {
			snprintk(l1, sizeof(l1), "  -- g");
			snprintk(l2, sizeof(l2), "raw: --");
		} else if (cal_is_valid()) {
			snprintk(l1, sizeof(l1), "%6d g", s.grams);
			snprintk(l2, sizeof(l2), "raw:%d", s.raw);
		} else {
			snprintk(l1, sizeof(l1), "uncal");
			snprintk(l2, sizeof(l2), "raw:%d", s.raw);
		}
		snprintk(l3, sizeof(l3), "n=%u", (unsigned int)s.uplinks);
		oled_draw_lines(l0, l1, l2, l3);
		break;
	}
	case 1: { /* LoRaWAN */
		snprintk(l0, sizeof(l0), "LoRaWAN 2/%d", NUM_PAGES);
		snprintk(l1, sizeof(l1), s.lw_joined ? "joined" : "not join");
		snprintk(l2, sizeof(l2), "tx ret:%d", s.last_lw_ret);
		snprintk(l3, sizeof(l3), "rssi:%d", s.last_rssi);
		oled_draw_lines(l0, l1, l2, l3);
		break;
	}
	case 2: { /* Identity */
		struct lw_keys k;
		char tail[12];

		lw_keys_get(&k);
		format_eui_tail(tail, sizeof(tail), k.dev_eui, sizeof(k.dev_eui));
		snprintk(l0, sizeof(l0), "Ident   3/%d", NUM_PAGES);
		snprintk(l1, sizeof(l1), "id:%u", (unsigned int)node_id_get());
		snprintk(l2, sizeof(l2), "Eui %s", tail);
		snprintk(l3, sizeof(l3), lw_keys_have_credentials() ? "creds:ok" : "creds:none");
		oled_draw_lines(l0, l1, l2, l3);
		break;
	}
	case 3: { /* Battery + uptime */
		uint32_t up_s = now_ms() / 1000U;
		uint32_t h = up_s / 3600U;
		uint32_t m = (up_s % 3600U) / 60U;

		snprintk(l0, sizeof(l0), "Power   4/%d", NUM_PAGES);
		if (s.vbatt_mv > 0) {
			snprintk(l1, sizeof(l1), "vb:%d.%02dV",
				 s.vbatt_mv / 1000, (s.vbatt_mv % 1000) / 10);
		} else {
			snprintk(l1, sizeof(l1), "vb: ?");
		}
		if (h < 100U) {
			snprintk(l2, sizeof(l2), "up:%uh%02um",
				 (unsigned int)h, (unsigned int)m);
		} else {
			snprintk(l2, sizeof(l2), "up:%ud%uh",
				 (unsigned int)(h / 24U), (unsigned int)(h % 24U));
		}
		snprintk(l3, sizeof(l3), "%s", s.lw_joined ? "lw:ok" : "lw:--");
		oled_draw_lines(l0, l1, l2, l3);
		break;
	}
	default:
		ui.page = 0;
		render_page();
		break;
	}
}

static void render_cal_zero(void)
{
	oled_draw_lines("CAL 1/2",
			"empty, then",
			"tap button.",
			"hold=cancel");
}

static void render_cal_full(void)
{
	char l1[16];

	snprintk(l1, sizeof(l1), "load %dg,", CONFIG_SCALE_CAL_FULL_GRAMS);
	oled_draw_lines("CAL 2/2", l1, "tap button.", "hold=cancel");
}

static void render_cal_done(void)
{
	oled_draw_lines("Calibration", "complete.", NULL, NULL);
}

static void render_cal_busy(int sample, int total)
{
	char l1[16];

	snprintk(l1, sizeof(l1), "sample %d/%d", sample, total);
	oled_draw_lines("Measuring..", l1, NULL, NULL);
}

/* Pull N samples and average them. Updates UI between samples. */
static int do_calibration_measurement(int32_t *out_avg)
{
	int total = CONFIG_SCALE_CAL_SAMPLES;
	int64_t sum = 0;
	int got = 0;

	if (!ui.sampler) {
		return -ENOSYS;
	}

	for (int i = 0; i < total; i++) {
		int32_t r = 0;
		int rc;

		render_cal_busy(i + 1, total);
		rc = ui.sampler(&r);
		if (rc != 0) {
			return rc;
		}
		sum += r;
		got++;
	}

	if (got == 0) {
		return -EIO;
	}

	*out_avg = (int32_t)(sum / got);
	return 0;
}

/* ------------------------------------------------------------------------- */
/* State transitions                                                         */
/* ------------------------------------------------------------------------- */

static void enter_off(void)
{
	ui.state = S_OFF;
	oled_blank();
}

static void enter_page(uint8_t p)
{
	ui.state = S_PAGE;
	ui.page = p % NUM_PAGES;
	touch_activity();
	oled_unblank();
	render_page();
}

static void enter_cal_zero(void)
{
	ui.state = S_CAL_ZERO;
	touch_activity();
	oled_unblank();
	render_cal_zero();
}

static void enter_cal_full(void)
{
	ui.state = S_CAL_FULL;
	touch_activity();
	render_cal_full();
}

static void enter_cal_done(void)
{
	ui.state = S_CAL_DONE;
	ui.done_at_ms = now_ms();
	render_cal_done();
}

static void run_cal_zero(void)
{
	int32_t avg = 0;
	int rc;

	rc = do_calibration_measurement(&avg);
	if (rc != 0) {
		LOG_WRN("cal zero sampling failed: %d", rc);
		oled_draw_lines("CAL error", "sampling failed", "", "press button");
		return;
	}

	rc = cal_set_zero(avg);
	if (rc != 0) {
		LOG_WRN("cal_set_zero NVS write failed: %d", rc);
		oled_draw_lines("CAL error", "save failed", "", "press button");
		return;
	}

	enter_cal_full();
}

static void run_cal_full(void)
{
	int32_t avg = 0;
	int rc;

	rc = do_calibration_measurement(&avg);
	if (rc != 0) {
		LOG_WRN("cal full sampling failed: %d", rc);
		oled_draw_lines("CAL error", "sampling failed", "", "press button");
		return;
	}

	rc = cal_set_full(avg, CONFIG_SCALE_CAL_FULL_GRAMS);
	if (rc != 0) {
		LOG_WRN("cal_set_full NVS write failed: %d", rc);
		oled_draw_lines("CAL error", "save failed", "", "press button");
		return;
	}

	enter_cal_done();
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

int ui_init(ui_raw_sampler_t sampler)
{
	int rc;

	k_mutex_init(&ui.status_lock);
	ui.sampler = sampler;
	ui.state = S_OFF;
	ui.page = 0;
	ui.dirty = false;

	if (!gpio_is_ready_dt(&btn)) {
		LOG_ERR("USER button GPIO not ready");
		return -ENODEV;
	}

	rc = gpio_pin_configure_dt(&btn, GPIO_INPUT);
	if (rc != 0) {
		LOG_ERR("button configure: %d", rc);
		return rc;
	}

	(void)oled_hw_init_once();
	oled_blank();
	return 0;
}

void ui_set_status(const struct ui_status *s)
{
	k_mutex_lock(&ui.status_lock, K_FOREVER);
	ui.status = *s;
	k_mutex_unlock(&ui.status_lock);
	if (ui.state == S_PAGE) {
		ui.dirty = true;
	}
}

bool ui_in_calibration(void)
{
	return ui.state == S_CAL_ZERO || ui.state == S_CAL_FULL || ui.state == S_CAL_DONE;
}

uint32_t ui_last_activity_ms(void)
{
	return ui.last_activity_ms;
}

void ui_tick(void)
{
	enum btn_evt ev = btn_poll();
	uint32_t t = now_ms();

	switch (ui.state) {
	case S_OFF:
		if (ev == EV_SHORT || ev == EV_LONG) {
			enter_page(0);
		}
		break;
	case S_PAGE:
		if (ev == EV_SHORT) {
			enter_page((uint8_t)((ui.page + 1U) % NUM_PAGES));
		} else if (ev == EV_LONG) {
			enter_cal_zero();
		} else if ((t - ui.last_activity_ms) >= (uint32_t)CONFIG_SCALE_DISPLAY_TIMEOUT_MS) {
			enter_off();
		} else if (ui.dirty) {
			ui.dirty = false;
			render_page();
		}
		break;
	case S_CAL_ZERO:
		if (ev == EV_LONG) {
			LOG_INF("cal cancelled at zero");
			enter_page(0);
		} else if (ev == EV_SHORT) {
			run_cal_zero();
		}
		break;
	case S_CAL_FULL:
		if (ev == EV_LONG) {
			LOG_INF("cal cancelled at full");
			enter_page(0);
		} else if (ev == EV_SHORT) {
			run_cal_full();
		}
		break;
	case S_CAL_DONE:
		if (ev == EV_SHORT || ev == EV_LONG ||
		    (t - ui.done_at_ms) >= 3000U) {
			enter_page(0);
		}
		break;
	}
}
