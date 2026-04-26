/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "lw_keys.h"

#include <ctype.h>
#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_string_conv.h>

#include "nvs_store.h"

LOG_MODULE_REGISTER(lw_keys, LOG_LEVEL_INF);

static struct k_mutex lock;
static struct lw_keys cur;
static bool ready;
static uint16_t dev_nonce; /* last nonce issued; 0 means "never used yet" */

static bool buf_all_zero(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (p[i] != 0U) {
			return false;
		}
	}
	return true;
}

int lw_keys_init(void)
{
	int rc;
	uint8_t sb = 0U;

	k_mutex_init(&lock);

	rc = nvs_store_init();
	if (rc != 0) {
		return rc;
	}

	(void)nvs_store_read(NVS_KEY_LW_DEV_EUI, cur.dev_eui, sizeof(cur.dev_eui));
	(void)nvs_store_read(NVS_KEY_LW_JOIN_EUI, cur.join_eui, sizeof(cur.join_eui));
	(void)nvs_store_read(NVS_KEY_LW_APP_KEY, cur.app_key, sizeof(cur.app_key));
	if (nvs_store_read(NVS_KEY_LW_SUBBAND, &sb, sizeof(sb)) == (ssize_t)sizeof(sb)) {
		cur.subband = sb;
	} else {
		cur.subband = 0U;
	}

	{
		uint16_t nonce = 0U;
		if (nvs_store_read(NVS_KEY_LW_DEV_NONCE, &nonce, sizeof(nonce))
		    == (ssize_t)sizeof(nonce)) {
			dev_nonce = nonce;
		} else {
			dev_nonce = 0U;
		}
	}

	ready = true;
	LOG_INF("lw_keys: have_credentials=%d subband=%u dev_nonce=%u",
		lw_keys_have_credentials() ? 1 : 0, cur.subband,
		(unsigned int)dev_nonce);
	return 0;
}

bool lw_keys_have_credentials(void)
{
	return !buf_all_zero(cur.dev_eui, sizeof(cur.dev_eui)) &&
	       !buf_all_zero(cur.app_key, sizeof(cur.app_key));
}

void lw_keys_get(struct lw_keys *out)
{
	k_mutex_lock(&lock, K_FOREVER);
	*out = cur;
	k_mutex_unlock(&lock);
}

int lw_keys_set_dev_eui(const uint8_t eui[LW_DEV_EUI_LEN])
{
	int rc;

	if (!ready) {
		return -ENODEV;
	}

	k_mutex_lock(&lock, K_FOREVER);
	rc = nvs_store_write(NVS_KEY_LW_DEV_EUI, eui, LW_DEV_EUI_LEN);
	if (rc == 0) {
		memcpy(cur.dev_eui, eui, LW_DEV_EUI_LEN);
	}
	k_mutex_unlock(&lock);
	return rc;
}

int lw_keys_set_join_eui(const uint8_t eui[LW_JOIN_EUI_LEN])
{
	int rc;

	if (!ready) {
		return -ENODEV;
	}

	k_mutex_lock(&lock, K_FOREVER);
	rc = nvs_store_write(NVS_KEY_LW_JOIN_EUI, eui, LW_JOIN_EUI_LEN);
	if (rc == 0) {
		memcpy(cur.join_eui, eui, LW_JOIN_EUI_LEN);
	}
	k_mutex_unlock(&lock);
	return rc;
}

int lw_keys_set_app_key(const uint8_t key[LW_APP_KEY_LEN])
{
	int rc;

	if (!ready) {
		return -ENODEV;
	}

	k_mutex_lock(&lock, K_FOREVER);
	rc = nvs_store_write(NVS_KEY_LW_APP_KEY, key, LW_APP_KEY_LEN);
	if (rc == 0) {
		memcpy(cur.app_key, key, LW_APP_KEY_LEN);
	}
	k_mutex_unlock(&lock);
	return rc;
}

int lw_keys_set_subband(uint8_t subband)
{
	int rc;

	if (!ready) {
		return -ENODEV;
	}
	if (subband > 8U) {
		return -EINVAL;
	}

	k_mutex_lock(&lock, K_FOREVER);
	rc = nvs_store_write(NVS_KEY_LW_SUBBAND, &subband, sizeof(subband));
	if (rc == 0) {
		cur.subband = subband;
	}
	k_mutex_unlock(&lock);
	return rc;
}

int lw_keys_next_dev_nonce(uint16_t *out)
{
	int rc;
	uint16_t next;

	if (!ready || out == NULL) {
		return -ENODEV;
	}

	k_mutex_lock(&lock, K_FOREVER);
	next = (uint16_t)(dev_nonce + 1U);
	if (next == 0U) {
		/* Wrapping past 0xFFFF; 0 is a legal nonce per spec but some
		 * servers treat it specially, so skip it. */
		next = 1U;
	}
	rc = nvs_store_write(NVS_KEY_LW_DEV_NONCE, &next, sizeof(next));
	if (rc == 0) {
		dev_nonce = next;
		*out = next;
	}
	k_mutex_unlock(&lock);
	return rc;
}

uint16_t lw_keys_peek_dev_nonce(void)
{
	uint16_t v;

	k_mutex_lock(&lock, K_FOREVER);
	v = dev_nonce;
	k_mutex_unlock(&lock);
	return v;
}

int lw_keys_reset_dev_nonce(void)
{
	int rc;
	uint16_t zero = 0U;

	if (!ready) {
		return -ENODEV;
	}

	k_mutex_lock(&lock, K_FOREVER);
	rc = nvs_store_write(NVS_KEY_LW_DEV_NONCE, &zero, sizeof(zero));
	if (rc == 0) {
		dev_nonce = 0U;
	}
	k_mutex_unlock(&lock);
	return rc;
}

/* ------------------------------------------------------------------------- */
/* Shell                                                                     */
/* ------------------------------------------------------------------------- */

static int hex_nibble(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
	if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
	return -1;
}

/**
 * Decode a hex string into @p out. Accepts optional ':' or '-' separators.
 * Returns 0 on success, negative errno on malformed input or wrong length.
 */
static int parse_hex(const char *s, uint8_t *out, size_t out_len)
{
	size_t n = 0;

	while (*s) {
		while (*s == ':' || *s == '-' || *s == ' ') {
			s++;
		}
		if (*s == '\0') {
			break;
		}
		if (n >= out_len) {
			return -E2BIG;
		}
		int hi = hex_nibble(*s++);
		int lo = hex_nibble(*s++);
		if (hi < 0 || lo < 0) {
			return -EINVAL;
		}
		out[n++] = (uint8_t)((hi << 4) | lo);
	}

	return (n == out_len) ? 0 : -EINVAL;
}

static void print_hex(const struct shell *sh, const char *label,
		      const uint8_t *buf, size_t len)
{
	char line[80];
	size_t off;

	off = (size_t)snprintk(line, sizeof(line), "%s ", label);
	for (size_t i = 0; i < len && off + 3 < sizeof(line); i++) {
		off += (size_t)snprintk(&line[off], sizeof(line) - off, "%02x", buf[i]);
	}
	shell_print(sh, "%s", line);
}

static int cmd_lw_show(const struct shell *sh, size_t argc, char **argv)
{
	struct lw_keys k;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	lw_keys_get(&k);
	print_hex(sh, "dev_eui ", k.dev_eui, sizeof(k.dev_eui));
	print_hex(sh, "join_eui", k.join_eui, sizeof(k.join_eui));
	print_hex(sh, "app_key ", k.app_key, sizeof(k.app_key));
	shell_print(sh, "subband  %u", k.subband);
	shell_print(sh, "dev_nonce %u (next=%u)",
		    (unsigned int)lw_keys_peek_dev_nonce(),
		    (unsigned int)(lw_keys_peek_dev_nonce() + 1U));
	shell_print(sh, "have_creds=%d", lw_keys_have_credentials() ? 1 : 0);
	return 0;
}

static int cmd_lw_dev_eui(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t buf[LW_DEV_EUI_LEN];
	int rc;

	if (argc < 2) {
		shell_error(sh, "usage: lw dev_eui <16-hex>");
		return -EINVAL;
	}

	rc = parse_hex(argv[1], buf, sizeof(buf));
	if (rc != 0) {
		shell_error(sh, "invalid hex (need %d bytes)", LW_DEV_EUI_LEN);
		return rc;
	}

	rc = lw_keys_set_dev_eui(buf);
	if (rc != 0) {
		shell_error(sh, "set failed: %d", rc);
		return rc;
	}

	shell_print(sh, "ok");
	return 0;
}

static int cmd_lw_join_eui(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t buf[LW_JOIN_EUI_LEN];
	int rc;

	if (argc < 2) {
		shell_error(sh, "usage: lw join_eui <16-hex>");
		return -EINVAL;
	}

	rc = parse_hex(argv[1], buf, sizeof(buf));
	if (rc != 0) {
		shell_error(sh, "invalid hex (need %d bytes)", LW_JOIN_EUI_LEN);
		return rc;
	}

	rc = lw_keys_set_join_eui(buf);
	if (rc != 0) {
		shell_error(sh, "set failed: %d", rc);
		return rc;
	}

	shell_print(sh, "ok");
	return 0;
}

static int cmd_lw_app_key(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t buf[LW_APP_KEY_LEN];
	int rc;

	if (argc < 2) {
		shell_error(sh, "usage: lw app_key <32-hex>");
		return -EINVAL;
	}

	rc = parse_hex(argv[1], buf, sizeof(buf));
	if (rc != 0) {
		shell_error(sh, "invalid hex (need %d bytes)", LW_APP_KEY_LEN);
		return rc;
	}

	rc = lw_keys_set_app_key(buf);
	if (rc != 0) {
		shell_error(sh, "set failed: %d", rc);
		return rc;
	}

	shell_print(sh, "ok");
	return 0;
}

static int cmd_lw_subband(const struct shell *sh, size_t argc, char **argv)
{
	int err = 0;
	unsigned long v;
	int rc;

	if (argc < 2) {
		shell_error(sh, "usage: lw subband <0..8> (US915, 0=all)");
		return -EINVAL;
	}

	v = shell_strtoul(argv[1], 0, &err);
	if (err != 0 || v > 8) {
		shell_error(sh, "invalid value");
		return -EINVAL;
	}

	rc = lw_keys_set_subband((uint8_t)v);
	if (rc != 0) {
		shell_error(sh, "set failed: %d", rc);
		return rc;
	}

	shell_print(sh, "ok (reboot to take effect)");
	return 0;
}

static int cmd_lw_nonce_reset(const struct shell *sh, size_t argc, char **argv)
{
	int rc;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	rc = lw_keys_reset_dev_nonce();
	if (rc != 0) {
		shell_error(sh, "reset failed: %d", rc);
		return rc;
	}
	shell_print(sh, "ok (DevNonce cleared; next join uses 1). "
		    "Also flush OTAA nonces on the server.");
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(sub_lw_nonce,
	SHELL_CMD(reset, NULL,
		  "Reset DevNonce to 0 (next join uses 1)",
		  cmd_lw_nonce_reset),
	SHELL_SUBCMD_SET_END
);

SHELL_STATIC_SUBCMD_SET_CREATE(sub_lw,
	SHELL_CMD(show, NULL, "Show LoRaWAN keys/state", cmd_lw_show),
	SHELL_CMD(dev_eui, NULL, "Set DevEUI (16 hex chars)", cmd_lw_dev_eui),
	SHELL_CMD(join_eui, NULL, "Set JoinEUI (16 hex chars)", cmd_lw_join_eui),
	SHELL_CMD(app_key, NULL, "Set AppKey (32 hex chars)", cmd_lw_app_key),
	SHELL_CMD(subband, NULL, "Set US915 sub-band (0..8)", cmd_lw_subband),
	SHELL_CMD(nonce, &sub_lw_nonce, "DevNonce commands", NULL),
	SHELL_SUBCMD_SET_END
);
SHELL_CMD_REGISTER(lw, &sub_lw, "LoRaWAN OTAA credentials", NULL);
