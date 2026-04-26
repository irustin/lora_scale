/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Deep-sleep entry for the scale node.
 *
 * Zephyr's CONFIG_PM path is incompatible with the Heltec V3 DTS (power
 * domains + non-PM-aware ESP32 I2C driver cause the "Blocking actions
 * cannot run in this context" flood; see prj.conf). Instead we opt into
 * CONFIG_POWEROFF=y, which:
 *
 *   - Compiles the ESP-IDF sleep helpers in components/esp_hw_support
 *     (sleep_uart, sleep_gpio, sleep_modem, clk_utils, etc.) that
 *     sleep_modes.c depends on for esp_deep_sleep_start().
 *   - Provides z_sys_poweroff() via zephyr/soc/espressif/common/poweroff.c,
 *     which maps to esp_deep_sleep_start(). sys_poweroff() is therefore
 *     the correct entry point.
 *
 * scale_sleep_deep() is the high-level entry point our main loop calls:
 * arm the RTC timer + USER-button EXT0 wakeups, then call sys_poweroff().
 */

#include "sleep.h"

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/poweroff.h>

#include <driver/gpio.h>
#include <esp_sleep.h>
#include <soc/gpio_num.h>

LOG_MODULE_REGISTER(sleep, LOG_LEVEL_INF);

/* Runtime-only toggle. Always resets to true on boot so a power cycle
 * always re-enables the low-power cadence, even if we crashed mid-debug
 * with it disabled. */
static bool deep_sleep_enabled = true;

/* Heltec V3 USER button: GPIO0, active-low (external pull-up). GPIO0 is
 * an RTC GPIO on ESP32-S3, so it's valid as an EXT0 wakeup source. */
#define WAKE_BTN_GPIO GPIO_NUM_0

/* GPIO driving the Heltec V3 Vext MOSFET (open-drain, active-low). Active
 * = Vext ON (OLED VCC). We latch this pin HIGH (inactive, Vext OFF) before
 * deep sleep and ride that state through cold boot so the SSD1306 doesn't
 * flash garbage for the ~few-hundred-ms window between power_domain_gpio
 * init (which blindly asserts Vext) and main() getting to decide what
 * wake path we're on. See app.overlay `vext_ctrl` and the power_domain_gpio
 * driver in Zephyr. */
#define VEXT_CTRL_GPIO GPIO_NUM_36

enum scale_wake_cause scale_sleep_wake_cause(void)
{
	switch (esp_sleep_get_wakeup_cause()) {
	case ESP_SLEEP_WAKEUP_TIMER:
		return SCALE_WAKE_TIMER;
	case ESP_SLEEP_WAKEUP_EXT0:
	case ESP_SLEEP_WAKEUP_EXT1:
	case ESP_SLEEP_WAKEUP_GPIO:
		return SCALE_WAKE_BUTTON;
	default:
		return SCALE_WAKE_RESET;
	}
}

void scale_sleep_release_ui_hold(void)
{
	/* No-op on cold boot (no prior hold), harmless to call always. */
	(void)gpio_hold_dis(VEXT_CTRL_GPIO);
	gpio_deep_sleep_hold_dis();
}

/* PRE_KERNEL_2 runs before POST_KERNEL-priority drivers like
 * power_domain_gpio (which auto-asserts Vext) and the SSD1306 display.
 * Deciding the wake-path here lets us either drop the Vext hold so pd_gpio
 * can turn the rail on cleanly for ui_init(), or keep the hold armed so
 * pd_gpio's register write is silently blocked and the OLED stays dark
 * for the entire timer-wake uplink cycle.
 *
 * The hold persists across software resets (it's an RTC-domain register),
 * so without this hook a reflash or shell reboot would leave a freshly
 * booted firmware unable to talk to the SSD1306 until a full power cycle. */
static int scale_sleep_boot_hook(void)
{
	if (scale_sleep_wake_cause() != SCALE_WAKE_TIMER) {
		scale_sleep_release_ui_hold();
	}
	return 0;
}

SYS_INIT(scale_sleep_boot_hook, PRE_KERNEL_2, 0);

bool scale_sleep_is_enabled(void)
{
	return deep_sleep_enabled;
}

void scale_sleep_set_enabled(bool enabled)
{
	deep_sleep_enabled = enabled;
	LOG_INF("Deep sleep %s", enabled ? "enabled" : "disabled");
}

void scale_sleep_deep(void)
{
	const uint64_t sleep_us =
		(uint64_t)CONFIG_SCALE_DEEP_SLEEP_PERIOD_SEC * 1000000ULL;

	esp_sleep_enable_timer_wakeup(sleep_us);
	esp_sleep_enable_ext0_wakeup(WAKE_BTN_GPIO, 0);

	/* Latch Vext OFF through sleep and the early boot window. On wake the
	 * power_domain_gpio driver will try to re-assert Vext at POST_KERNEL,
	 * but the pad hold ignores that write -- Vext stays high-Z (external
	 * pull-up wins, MOSFET off, OLED rail dead) until main() decides on
	 * the wake path. Non-timer wakes release the hold via
	 * scale_sleep_release_ui_hold(); timer wakes keep the OLED off for
	 * the whole uplink cycle.
	 *
	 * GPIO36 is a digital-only (non-RTC) pad on ESP32-S3, so individual
	 * gpio_hold_en() only persists across deep sleep when the global
	 * digital-IO hold (gpio_deep_sleep_hold_en) is also armed. Without it
	 * the per-pad hold evaporates at the first DeepSleep->active power
	 * transition and Vext glitches on for ~500 ms during boot. */
	(void)gpio_set_direction(VEXT_CTRL_GPIO, GPIO_MODE_OUTPUT_OD);
	(void)gpio_set_level(VEXT_CTRL_GPIO, 1);
	(void)gpio_hold_en(VEXT_CTRL_GPIO);
	gpio_deep_sleep_hold_en();

	LOG_INF("Entering deep sleep for %d s",
		CONFIG_SCALE_DEEP_SLEEP_PERIOD_SEC);

	/* Give the log backend a moment to drain before the UART clock gates. */
	k_msleep(20);

	sys_poweroff();
}
