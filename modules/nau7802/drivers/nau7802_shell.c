/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * "nau7802" shell command tree. See datasheets/NAU7802_DataSheet_EN_Rev2.6.pdf
 * for register/bit semantics referenced in the help text below.
 */

#define DT_DRV_COMPAT nuvoton_nau7802

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/nau7802.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/util.h>

/* -------------------------------------------------------------------------
 * Device lookup. We default to the first DT instance; --device <name>
 * lets the user pick another one when several NAU7802s are present.
 * ------------------------------------------------------------------------- */

#if DT_HAS_COMPAT_STATUS_OKAY(nuvoton_nau7802)
#define NAU7802_DEFAULT_DEV DEVICE_DT_GET(DT_INST(0, nuvoton_nau7802))
#else
#define NAU7802_DEFAULT_DEV NULL
#endif

struct cmd_ctx {
	const struct device *dev;
	int argc;        /* remaining argc after option parsing */
	char **argv;     /* remaining argv after option parsing */
};

static int parse_dev_option(const struct shell *sh, size_t argc, char **argv,
			    struct cmd_ctx *ctx)
{
	ctx->dev = NAU7802_DEFAULT_DEV;
	ctx->argc = (int)argc - 1;
	ctx->argv = argv + 1;

	if (ctx->argc >= 2 &&
	    (strcmp(ctx->argv[0], "-d") == 0 || strcmp(ctx->argv[0], "--device") == 0)) {
		ctx->dev = device_get_binding(ctx->argv[1]);
		if (ctx->dev == NULL) {
			shell_error(sh, "no NAU7802 device named '%s'", ctx->argv[1]);
			return -ENODEV;
		}
		ctx->argc -= 2;
		ctx->argv += 2;
	}

	if (ctx->dev == NULL) {
		shell_error(sh, "no NAU7802 device available");
		return -ENODEV;
	}
	if (!device_is_ready(ctx->dev)) {
		shell_error(sh, "device '%s' not ready", ctx->dev->name);
		return -ENODEV;
	}
	return 0;
}

/* -------------------------------------------------------------------------
 * Pretty-printers (decode register bits to human strings).
 * ------------------------------------------------------------------------- */

static const char *gain_str(uint8_t code)
{
	static const char *t[] = {"x1", "x2", "x4", "x8", "x16", "x32", "x64", "x128"};

	return t[code & 0x7];
}

static int gain_value(uint8_t code)
{
	return 1 << (code & 0x7);
}

static const char *sps_str(uint8_t code)
{
	switch (code & 0x7) {
	case 0x0: return "10";
	case 0x1: return "20";
	case 0x2: return "40";
	case 0x3: return "80";
	case 0x7: return "320";
	default:  return "reserved";
	}
}

static const char *vldo_str(uint8_t code)
{
	static const char *t[] = {"4.5V", "4.2V", "3.9V", "3.6V",
				  "3.3V", "3.0V", "2.7V", "2.4V"};

	return t[code & 0x7];
}

/* -------------------------------------------------------------------------
 * Argument parsers
 * ------------------------------------------------------------------------- */

static int parse_uint(const char *s, unsigned long max, unsigned long *out)
{
	char *end;
	unsigned long v = strtoul(s, &end, 0);

	if (*s == '\0' || *end != '\0' || v > max) {
		return -EINVAL;
	}
	*out = v;
	return 0;
}

static int gain_from_arg(const char *s, enum nau7802_gain *out)
{
	unsigned long v;

	if (parse_uint(s, 128, &v) != 0) {
		return -EINVAL;
	}
	switch (v) {
	case 1:   *out = NAU7802_GAIN_1;   return 0;
	case 2:   *out = NAU7802_GAIN_2;   return 0;
	case 4:   *out = NAU7802_GAIN_4;   return 0;
	case 8:   *out = NAU7802_GAIN_8;   return 0;
	case 16:  *out = NAU7802_GAIN_16;  return 0;
	case 32:  *out = NAU7802_GAIN_32;  return 0;
	case 64:  *out = NAU7802_GAIN_64;  return 0;
	case 128: *out = NAU7802_GAIN_128; return 0;
	default:  return -EINVAL;
	}
}

static int sps_from_arg(const char *s, enum nau7802_sps *out)
{
	unsigned long v;

	if (parse_uint(s, 320, &v) != 0) {
		return -EINVAL;
	}
	switch (v) {
	case 10:  *out = NAU7802_SPS_10;  return 0;
	case 20:  *out = NAU7802_SPS_20;  return 0;
	case 40:  *out = NAU7802_SPS_40;  return 0;
	case 80:  *out = NAU7802_SPS_80;  return 0;
	case 320: *out = NAU7802_SPS_320; return 0;
	default:  return -EINVAL;
	}
}

static int ldo_from_arg(const char *s, enum nau7802_ldo *out)
{
	/* Accept "4.5", "3.3", etc. or millivolts ("3300"). */
	double f = strtod(s, NULL);
	int mv = (f < 100.0) ? (int)(f * 1000.0 + 0.5) : (int)(f + 0.5);

	switch (mv) {
	case 4500: *out = NAU7802_LDO_4V5; return 0;
	case 4200: *out = NAU7802_LDO_4V2; return 0;
	case 3900: *out = NAU7802_LDO_3V9; return 0;
	case 3600: *out = NAU7802_LDO_3V6; return 0;
	case 3300: *out = NAU7802_LDO_3V3; return 0;
	case 3000: *out = NAU7802_LDO_3V0; return 0;
	case 2700: *out = NAU7802_LDO_2V7; return 0;
	case 2400: *out = NAU7802_LDO_2V4; return 0;
	default:   return -EINVAL;
	}
}

/* -------------------------------------------------------------------------
 * Subcommand handlers
 * ------------------------------------------------------------------------- */

static int cmd_info(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}

	uint8_t pu, c1, c2, i2c, adc_ctrl, pga, pwr, rev;

	ret = nau7802_reg_read(ctx.dev, NAU7802_REG_PU_CTRL, &pu);
	ret |= nau7802_reg_read(ctx.dev, NAU7802_REG_CTRL1, &c1);
	ret |= nau7802_reg_read(ctx.dev, NAU7802_REG_CTRL2, &c2);
	ret |= nau7802_reg_read(ctx.dev, NAU7802_REG_I2C_CTRL, &i2c);
	ret |= nau7802_reg_read(ctx.dev, NAU7802_REG_ADC_CTRL, &adc_ctrl);
	ret |= nau7802_reg_read(ctx.dev, NAU7802_REG_PGA, &pga);
	ret |= nau7802_reg_read(ctx.dev, NAU7802_REG_PWR_CTRL, &pwr);
	ret |= nau7802_reg_read(ctx.dev, NAU7802_REG_REV_ID, &rev);
	if (ret != 0) {
		shell_error(sh, "I2C read failed");
		return -EIO;
	}

	shell_print(sh, "NAU7802 '%s'  (chip rev %u)", ctx.dev->name, rev & 0x0F);
	shell_print(sh, "  Power     : %s %s %s",
		    (pu & NAU7802_PU_CTRL_PUD) ? "PUD" : "pud",
		    (pu & NAU7802_PU_CTRL_PUA) ? "PUA" : "pua",
		    (pu & NAU7802_PU_CTRL_PUR) ? "PUR" : "pur");
	shell_print(sh, "  AVDD src  : %s",
		    (pu & NAU7802_PU_CTRL_AVDDS) ? "internal LDO" : "external (AVDD pin)");
	shell_print(sh, "  Clock src : %s",
		    (pu & NAU7802_PU_CTRL_OSCS) ? "external crystal" : "internal RC (4.9152 MHz)");
	shell_print(sh, "  Gain      : %s", gain_str(c1 & NAU7802_CTRL1_PGA_MASK));
	shell_print(sh, "  LDO       : %s",
		    vldo_str((c1 & NAU7802_CTRL1_VLDO_MASK) >> NAU7802_CTRL1_VLDO_SHIFT));
	shell_print(sh, "  Channel   : %d", (c2 & NAU7802_CTRL2_CHS) ? 2 : 1);
	shell_print(sh, "  Rate      : %s SPS",
		    sps_str((c2 & NAU7802_CTRL2_CRS_MASK) >> NAU7802_CTRL2_CRS_SHIFT));
	shell_print(sh, "  Cal err   : %s", (c2 & NAU7802_CTRL2_CAL_ERR) ? "yes" : "no");
	shell_print(sh, "  PGA       : %s, %s, chopper %s, ldomode=%s",
		    (pga & NAU7802_PGA_BUF_EN) ? "buffer-on" : "buffer-off",
		    (pga & NAU7802_PGA_BYP) ? "BYPASS" : "in-path",
		    (pga & NAU7802_PGA_PGACHPDIS) ? "off" : "on",
		    (pga & NAU7802_PGA_LDOMODE) ? "stable" : "accurate");
	shell_print(sh, "  PGA cap   : %s",
		    (pwr & NAU7802_PWR_CTRL_PGA_CAP_EN) ? "enabled" : "disabled");
	shell_print(sh, "  DRDY pin  : function=%s, polarity=%s",
		    (c1 & NAU7802_CTRL1_DRDY_SEL) ? "sysclk-out" : "data-ready",
		    (c1 & NAU7802_CTRL1_DRDYP) ? "active-low" : "active-high");
	shell_print(sh, "  Streaming : CRSD=%d FRD=%d  TS=%d BOPGA=%d",
		    !!(i2c & NAU7802_I2C_CTRL_CRSD), !!(i2c & NAU7802_I2C_CTRL_FRD),
		    !!(i2c & NAU7802_I2C_CTRL_TS), !!(i2c & NAU7802_I2C_CTRL_BOPGA));
	shell_print(sh,
		    "  Regs      : PU=%02x CTRL1=%02x CTRL2=%02x I2C=%02x ADC=%02x PGA=%02x PWR=%02x",
		    pu, c1, c2, i2c, adc_ctrl, pga, pwr);
	return 0;
}

static int cmd_dump(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}

	for (uint8_t reg = 0x00; reg <= 0x1F; reg++) {
		uint8_t v;

		ret = nau7802_reg_read(ctx.dev, reg, &v);
		if (ret != 0) {
			shell_error(sh, "reg 0x%02x read failed (%d)", reg, ret);
			return ret;
		}
		shell_print(sh, "  0x%02x = 0x%02x  " "0b%c%c%c%c%c%c%c%c", reg, v,
			    (v & 0x80) ? '1' : '0', (v & 0x40) ? '1' : '0',
			    (v & 0x20) ? '1' : '0', (v & 0x10) ? '1' : '0',
			    (v & 0x08) ? '1' : '0', (v & 0x04) ? '1' : '0',
			    (v & 0x02) ? '1' : '0', (v & 0x01) ? '1' : '0');
	}
	return 0;
}

static int cmd_read(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}

	unsigned long n = 1;

	if (ctx.argc >= 1 && parse_uint(ctx.argv[0], 1000, &n) != 0) {
		shell_error(sh, "usage: nau7802 read [count]");
		return -EINVAL;
	}

	uint8_t c1, c2;

	(void)nau7802_reg_read(ctx.dev, NAU7802_REG_CTRL1, &c1);
	(void)nau7802_reg_read(ctx.dev, NAU7802_REG_CTRL2, &c2);
	int gain = gain_value(c1 & NAU7802_CTRL1_PGA_MASK);

	for (unsigned long i = 0; i < n; i++) {
		int32_t raw;

		ret = nau7802_read_raw(ctx.dev, &raw);
		if (ret != 0) {
			shell_error(sh, "read failed: %d", ret);
			return ret;
		}
		shell_print(sh, "  raw = %10d  (0x%06x, gain=x%d, sps=%s)",
			    raw, raw & 0xFFFFFF, gain,
			    sps_str((c2 & NAU7802_CTRL2_CRS_MASK) >> NAU7802_CTRL2_CRS_SHIFT));
	}
	return 0;
}

static int cmd_avg(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}

	if (ctx.argc < 1) {
		shell_error(sh,
			"usage: nau7802 avg [-d <device>] <count> [timeout-ms]");
		return -EINVAL;
	}

	unsigned long n, timeout_ms = 0;

	if (parse_uint(ctx.argv[0], 100000, &n) != 0 || n == 0) {
		shell_error(sh, "count must be 1..100000");
		return -EINVAL;
	}
	if (ctx.argc >= 2 && parse_uint(ctx.argv[1], 600000, &timeout_ms) != 0) {
		shell_error(sh, "timeout out of range (ms)");
		return -EINVAL;
	}

	int32_t avg = 0;
	int64_t t0 = k_uptime_get();
	k_timeout_t to = (timeout_ms > 0) ? K_MSEC(timeout_ms) : K_FOREVER;

	ret = nau7802_read_average(ctx.dev, (uint32_t)n, &avg, to);
	int64_t dt = k_uptime_get() - t0;

	if (ret != 0) {
		shell_error(sh, "average failed: %d (%lld ms)", ret, dt);
		return ret;
	}

	uint8_t c1, c2;

	(void)nau7802_reg_read(ctx.dev, NAU7802_REG_CTRL1, &c1);
	(void)nau7802_reg_read(ctx.dev, NAU7802_REG_CTRL2, &c2);

	shell_print(sh,
		    "  avg = %10d  (n=%lu, %lld ms, gain=x%d, sps=%s)",
		    avg, n, dt, gain_value(c1 & NAU7802_CTRL1_PGA_MASK),
		    sps_str((c2 & NAU7802_CTRL2_CRS_MASK) >> NAU7802_CTRL2_CRS_SHIFT));
	return 0;
}

static int cmd_gain(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}
	if (ctx.argc != 1) {
		shell_error(sh, "usage: nau7802 gain <1|2|4|8|16|32|64|128>");
		return -EINVAL;
	}
	enum nau7802_gain g;

	if (gain_from_arg(ctx.argv[0], &g) != 0) {
		shell_error(sh, "invalid gain '%s'", ctx.argv[0]);
		return -EINVAL;
	}
	ret = nau7802_set_gain(ctx.dev, g);
	if (ret != 0) {
		shell_error(sh, "set_gain failed: %d", ret);
		return ret;
	}
	shell_print(sh, "gain -> x%d (recalibrate is recommended)", 1 << (int)g);
	return 0;
}

static int cmd_rate(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}
	if (ctx.argc != 1) {
		shell_error(sh, "usage: nau7802 rate <10|20|40|80|320>");
		return -EINVAL;
	}
	enum nau7802_sps s;

	if (sps_from_arg(ctx.argv[0], &s) != 0) {
		shell_error(sh, "invalid rate '%s'", ctx.argv[0]);
		return -EINVAL;
	}
	ret = nau7802_set_sample_rate(ctx.dev, s);
	if (ret != 0) {
		shell_error(sh, "set_sample_rate failed: %d", ret);
		return ret;
	}
	shell_print(sh, "rate -> %s SPS", sps_str((uint8_t)s));
	return 0;
}

static int cmd_channel(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}
	if (ctx.argc != 1 || (ctx.argv[0][0] != '1' && ctx.argv[0][0] != '2')) {
		shell_error(sh, "usage: nau7802 channel <1|2>");
		return -EINVAL;
	}
	enum nau7802_channel ch =
		(ctx.argv[0][0] == '2') ? NAU7802_CHANNEL_2 : NAU7802_CHANNEL_1;

	ret = nau7802_set_channel(ctx.dev, ch);
	if (ret != 0) {
		shell_error(sh, "set_channel failed: %d", ret);
		return ret;
	}
	shell_print(sh, "channel -> %d", (int)ch + 1);
	return 0;
}

static int cmd_ldo(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}
	if (ctx.argc != 1) {
		shell_error(sh,
			"usage: nau7802 ldo <off|2.4|2.7|3.0|3.3|3.6|3.9|4.2|4.5>");
		return -EINVAL;
	}

	if (strcmp(ctx.argv[0], "off") == 0 || strcmp(ctx.argv[0], "external") == 0) {
		/* AVDDS = 0 -> external AVDD pin; VLDO setting becomes don't-care. */
		ret = nau7802_set_ldo(ctx.dev, NAU7802_LDO_3V3, false);
		if (ret == 0) {
			shell_print(sh, "AVDD source -> external pin");
		}
	} else {
		enum nau7802_ldo l;

		if (ldo_from_arg(ctx.argv[0], &l) != 0) {
			shell_error(sh, "invalid LDO voltage '%s'", ctx.argv[0]);
			return -EINVAL;
		}
		ret = nau7802_set_ldo(ctx.dev, l, true);
		if (ret == 0) {
			shell_print(sh, "AVDD -> internal LDO @ %s", vldo_str((uint8_t)l));
		}
	}
	if (ret != 0) {
		shell_error(sh, "set_ldo failed: %d", ret);
	}
	return ret;
}

static int cmd_calibrate(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}

	enum nau7802_calmode mode = NAU7802_CALMOD_OFFSET_INTERNAL;

	if (ctx.argc >= 1) {
		if (strcmp(ctx.argv[0], "internal") == 0) {
			mode = NAU7802_CALMOD_OFFSET_INTERNAL;
		} else if (strcmp(ctx.argv[0], "offset") == 0) {
			mode = NAU7802_CALMOD_OFFSET_SYSTEM;
		} else if (strcmp(ctx.argv[0], "gain") == 0) {
			mode = NAU7802_CALMOD_GAIN_SYSTEM;
		} else {
			shell_error(sh, "usage: nau7802 calibrate [internal|offset|gain]");
			return -EINVAL;
		}
	}

	ret = nau7802_calibrate(ctx.dev, mode);
	if (ret != 0) {
		shell_error(sh, "calibration failed: %d", ret);
		return ret;
	}
	shell_print(sh, "calibration OK (mode=%d)", (int)mode);
	return 0;
}

static int cmd_power(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}
	if (ctx.argc != 1 ||
	    (strcmp(ctx.argv[0], "up") != 0 && strcmp(ctx.argv[0], "down") != 0 &&
	     strcmp(ctx.argv[0], "on") != 0 && strcmp(ctx.argv[0], "off") != 0)) {
		shell_error(sh, "usage: nau7802 power <up|down>");
		return -EINVAL;
	}

	bool on = (strcmp(ctx.argv[0], "up") == 0 || strcmp(ctx.argv[0], "on") == 0);

	ret = nau7802_power(ctx.dev, on);
	if (ret != 0) {
		shell_error(sh, "power %s failed: %d", on ? "up" : "down", ret);
		return ret;
	}
	shell_print(sh, "chip powered %s", on ? "up" : "down");
	return 0;
}

static int cmd_reset(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}
	ret = nau7802_reset(ctx.dev);
	if (ret != 0) {
		shell_error(sh, "reset failed: %d", ret);
		return ret;
	}
	shell_print(sh, "chip reset + re-initialized from devicetree defaults");
	return 0;
}

static int cmd_reg_read(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}
	if (ctx.argc != 1) {
		shell_error(sh, "usage: nau7802 reg-read <addr>");
		return -EINVAL;
	}
	unsigned long reg;

	if (parse_uint(ctx.argv[0], 0x1F, &reg) != 0) {
		shell_error(sh, "register address out of range");
		return -EINVAL;
	}

	uint8_t v;

	ret = nau7802_reg_read(ctx.dev, (uint8_t)reg, &v);
	if (ret != 0) {
		shell_error(sh, "reg read failed: %d", ret);
		return ret;
	}
	shell_print(sh, "  0x%02lx = 0x%02x", reg, v);
	return 0;
}

static int cmd_reg_write(const struct shell *sh, size_t argc, char **argv)
{
	struct cmd_ctx ctx;
	int ret = parse_dev_option(sh, argc, argv, &ctx);

	if (ret != 0) {
		return ret;
	}
	if (ctx.argc != 2) {
		shell_error(sh, "usage: nau7802 reg-write <addr> <value>");
		return -EINVAL;
	}
	unsigned long reg, val;

	if (parse_uint(ctx.argv[0], 0x1F, &reg) != 0 ||
	    parse_uint(ctx.argv[1], 0xFF, &val) != 0) {
		shell_error(sh, "address must be 0..0x1F, value 0..0xFF");
		return -EINVAL;
	}
	ret = nau7802_reg_write(ctx.dev, (uint8_t)reg, (uint8_t)val);
	if (ret != 0) {
		shell_error(sh, "reg write failed: %d", ret);
		return ret;
	}
	shell_print(sh, "  0x%02lx <- 0x%02lx", reg, val);
	return 0;
}

/* -------------------------------------------------------------------------
 * Subcommand tree
 * ------------------------------------------------------------------------- */

SHELL_STATIC_SUBCMD_SET_CREATE(
	nau7802_cmds,
	SHELL_CMD_ARG(info, NULL,
		      "Decode current configuration registers.\n"
		      "Usage: nau7802 info [-d <device>]",
		      cmd_info, 1, 2),
	SHELL_CMD_ARG(dump, NULL,
		      "Dump all 0x00..0x1F registers in hex/binary.\n"
		      "Usage: nau7802 dump [-d <device>]",
		      cmd_dump, 1, 2),
	SHELL_CMD_ARG(read, NULL,
		      "Trigger a conversion and print signed 24-bit raw counts.\n"
		      "Usage: nau7802 read [-d <device>] [count]",
		      cmd_read, 1, 3),
	SHELL_CMD_ARG(avg, NULL,
		      "Collect <count> samples (DRDY-driven) and print the mean.\n"
		      "Usage: nau7802 avg [-d <device>] <count> [timeout-ms]",
		      cmd_avg, 2, 4),
	SHELL_CMD_ARG(gain, NULL,
		      "Set PGA gain (CTRL1.PGA).\n"
		      "Usage: nau7802 gain [-d <device>] <1|2|4|8|16|32|64|128>",
		      cmd_gain, 2, 2),
	SHELL_CMD_ARG(rate, NULL,
		      "Set sample rate in SPS (CTRL2.CRS).\n"
		      "Usage: nau7802 rate [-d <device>] <10|20|40|80|320>",
		      cmd_rate, 2, 2),
	SHELL_CMD_ARG(channel, NULL,
		      "Select analog input channel (CTRL2.CHS).\n"
		      "Usage: nau7802 channel [-d <device>] <1|2>",
		      cmd_channel, 2, 2),
	SHELL_CMD_ARG(ldo, NULL,
		      "Set AVDD source/voltage (PU_CTRL.AVDDS + CTRL1.VLDO).\n"
		      "Usage: nau7802 ldo [-d <device>] <off|2.4|2.7|3.0|3.3|3.6|3.9|4.2|4.5>",
		      cmd_ldo, 2, 2),
	SHELL_CMD_ARG(calibrate, NULL,
		      "Run AFE calibration (CTRL2.CALS / CALMOD).\n"
		      "Usage: nau7802 calibrate [-d <device>] [internal|offset|gain]",
		      cmd_calibrate, 1, 3),
	SHELL_CMD_ARG(power, NULL,
		      "Power chip up/down (PU_CTRL.PUA + PU_CTRL.PUD).\n"
		      "Usage: nau7802 power [-d <device>] <up|down>",
		      cmd_power, 2, 2),
	SHELL_CMD_ARG(reset, NULL,
		      "Pulse PU_CTRL.RR and re-init from devicetree settings.\n"
		      "Usage: nau7802 reset [-d <device>]",
		      cmd_reset, 1, 2),
	SHELL_CMD_ARG(reg_read, NULL,
		      "Read a single raw register.\n"
		      "Usage: nau7802 reg_read [-d <device>] <addr>",
		      cmd_reg_read, 2, 2),
	SHELL_CMD_ARG(reg_write, NULL,
		      "Write a single raw register.\n"
		      "Usage: nau7802 reg_write [-d <device>] <addr> <value>",
		      cmd_reg_write, 3, 2),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(nau7802, &nau7802_cmds, "Nuvoton NAU7802 ADC controls", NULL);
