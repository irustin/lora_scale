/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Heltec WiFi LoRa 32 V3 (HTIT-WB32LA_V3) scale node:
 *   - NAU7802 load cell on I2C1 / GPIO2(SDA)+GPIO4(SCL) (J3 header pins);
 *     see app.overlay: nuvoton,nau7802
 *   - SX1262 LoRa modem on SPI2 driven by Zephyr's LoRaWAN stack
 *   - SSD1306 128x64 OLED on the on-board I2C0 (status pages + calibration UI)
 *   - USER key (GPIO0) for short-press page cycle and long-press calibration
 *   - vbatt voltage divider on ADC1.0 (gated by GPIO37 / adc_ctrl)
 *   - White LED on GPIO35 (`led0`): optional heartbeat on each load-cell sample
 *
 * Normal operation: OLED is OFF, the load cell is sampled every
 * CONFIG_SCALE_SENSOR_PERIOD_MS, and successful samples are uplinked over
 * LoRaWAN class A. Deep sleep is intentionally not used because the LoRaMAC
 * stack must service RX1/RX2 windows after every uplink; we rely instead on
 * the kernel's tickless idle for power savings.
 *
 * See README for shell commands (`node_id`, `cal`, `lw`, `batt`, `scale`).
 */

#include <errno.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/nau7802.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/lorawan/lorawan.h>
#include <zephyr/shell/shell.h>

/* The Zephyr lorawan subsys hides the LoRaMac-node MIB behind lorawan_*()
 * helpers, but there is no public "am I already joined?" accessor. When
 * CONFIG_LORAWAN_NVM_SETTINGS=y, lorawan_start() transparently restores the
 * full MAC context (session keys, FCnts, channel state) from flash, so we
 * need to query MIB_NETWORK_ACTIVATION directly to tell whether a prior
 * session survived reboot and we can skip the OTAA-join. */
#include <LoRaMac.h>
#include <zephyr/shell/shell_string_conv.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include "battery.h"
#include "cal.h"
#include "heartbeat_led.h"
#include "lw_keys.h"
#include "node_id.h"
#include "nvs_store.h"
#if defined(CONFIG_SCALE_DEEP_SLEEP)
#include "sleep.h"
#endif
#include "ui.h"

LOG_MODULE_REGISTER(lora_scale, LOG_LEVEL_INF);

#if !DT_HAS_COMPAT_STATUS_OKAY(nuvoton_nau7802)
#error "Devicetree must define a status okay nuvoton,nau7802 node (see app.overlay)."
#endif

static const struct device *const nau7802_dev = DEVICE_DT_GET_ONE(nuvoton_nau7802);

#define LW_TX_PORT       2
#define BATT_REFRESH_MS  30000U

/* US915 sub-band 1..8 → 16-bit channel mask blocks (LoRaWAN regional spec). */
#define US915_NB_CH_MASKS 5

/* FPort 2 uplink, version 1 (10 bytes, big-endian).
 *
 * Why int16 grams? DR_0 US915 caps the application payload at 11 bytes, which
 * the cold-boot join and any DR_0 session must fit under. int16 allows
 * +/-32767 g, ~10x the default full-scale calibration (SCALE_CAL_FULL_GRAMS).
 * raw_adc is the pre-calibration NAU7802 sample (24-bit signed, carried in
 * an int32 so the codec can sign-extend without extra knobs). */
struct __packed scale_uplink {
	uint8_t  version;        /* 0x01 */
	uint8_t  flags;          /* bit0: cal_valid, bit1: have_sample */
	int16_t  vbatt_dv_be;    /* 1/10 V; INT16_MIN if unknown */
	int16_t  grams_be;       /* clamped to INT16_MIN..INT16_MAX */
	int32_t  raw_adc_be;     /* NAU7802 24-bit reading, sign-extended */
};

#define UL_FLAG_CAL_VALID   BIT(0)
#define UL_FLAG_HAVE_SAMPLE BIT(1)
#define UL_VERSION          0x01

static const struct device *const lora_dev = DEVICE_DT_GET(DT_ALIAS(lora0));

/* Snapshot of the most recent sample for the UI / shell / uplink. */
static struct {
	struct k_mutex lock;
	int32_t  raw;
	int32_t  grams;
	bool     have_sample;
	bool     nau_available;
	int32_t  vbatt_mv;
	uint32_t uplinks;
	int      last_lw_ret;
	int8_t   last_rssi;
	int8_t   last_snr;
	bool     lw_joined;
} g;

/* ------------------------------------------------------------------------- */
/* UI sampler callback                                                       */
/* ------------------------------------------------------------------------- */

static int ui_sampler(int32_t *out_raw)
{
	if (!g.nau_available) {
		return -ENODEV;
	}
	return nau7802_read_raw(nau7802_dev, out_raw);
}

static void publish_status(void)
{
	struct ui_status s = {0};

	k_mutex_lock(&g.lock, K_FOREVER);
	s.raw         = g.raw;
	s.grams       = g.grams;
	s.have_sample = g.have_sample;
	s.vbatt_mv    = g.vbatt_mv;
	s.lw_joined   = g.lw_joined;
	s.last_lw_ret = g.last_lw_ret;
	s.last_rssi   = g.last_rssi;
	s.last_snr    = g.last_snr;
	s.uplinks     = g.uplinks;
	k_mutex_unlock(&g.lock);
	ui_set_status(&s);
}

/* ------------------------------------------------------------------------- */
/* LoRaWAN                                                                   */
/* ------------------------------------------------------------------------- */

static void dl_callback(uint8_t port, uint8_t flags, int16_t rssi, int8_t snr,
			uint8_t len, const uint8_t *data)
{
	ARG_UNUSED(data);
	LOG_INF("downlink port=%u flags=0x%02x rssi=%d snr=%d len=%u", port, flags,
		rssi, snr, len);
	k_mutex_lock(&g.lock, K_FOREVER);
	g.last_rssi = (int8_t)rssi;
	g.last_snr = snr;
	k_mutex_unlock(&g.lock);
	publish_status();
}

static void dr_changed_callback(enum lorawan_datarate dr)
{
	uint8_t unused, max_size;

	lorawan_get_payload_sizes(&unused, &max_size);
	LOG_INF("DR_%d, max payload %u", (int)dr, max_size);
}

static struct lorawan_downlink_cb dl_cb = {
	.port = LW_RECV_PORT_ANY,
	.cb = dl_callback,
};

#if defined(CONFIG_LORAWAN_REGION_US915)
static int apply_us915_subband(uint8_t sb)
{
	uint16_t mask[US915_NB_CH_MASKS] = {0};

	if (sb == 0U) {
		return 0; /* leave default */
	}
	if (sb < 1U || sb > 8U) {
		return -EINVAL;
	}

	/* Sub-band N enables 8x125 kHz channels (N-1)*8..(N-1)*8+7 plus 1x500 kHz */
	uint8_t base = (uint8_t)((sb - 1U) * 8U);

	mask[base / 16U] |= (uint16_t)(0xFFU << (base % 16U));
	mask[4] = (uint16_t)BIT(sb - 1U);

	return lorawan_set_channels_mask(mask, US915_NB_CH_MASKS);
}
#endif

/* Background thread: bring up LoRaWAN, OTAA-join (or restore from NVM), and
 * then service uplink requests posted by the main / UI loop. Keeping the
 * blocking lorawan_send() off the main thread is what makes the button stay
 * snappy -- a single uplink at DR_0 holds the radio for TX + RX1 + RX2 for
 * several seconds, which would otherwise freeze ui_tick() for that long. */
static K_THREAD_STACK_DEFINE(lw_stack, 4096);
static struct k_thread lw_thread;
static K_SEM_DEFINE(uplink_req, 0, 1);

static void lw_send_uplink(void);

static void lw_request_uplink(void)
{
	/* One pending request max. k_sem_give on a full binary semaphore is
	 * a no-op, which is exactly the coalescing behaviour we want: if the
	 * radio is still busy servicing the previous uplink when the next
	 * sample period ticks, we drop the new request rather than queueing
	 * it (samples are quasi-continuous anyway; the value will be captured
	 * by the uplink-worker when it actually runs). */
	k_sem_give(&uplink_req);
}

static void lw_thread_fn(void *a, void *b, void *c)
{
	struct lw_keys keys;
	struct lorawan_join_config join = {0};
	int rc;

	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);

	if (!device_is_ready(lora_dev)) {
		LOG_ERR("LoRa modem device not ready");
		return;
	}

	lw_keys_get(&keys);
	if (!lw_keys_have_credentials()) {
		LOG_WRN("No LoRaWAN credentials yet (use `lw dev_eui`/`lw app_key`); "
			"will retry every 30s.");
	}

#if defined(CONFIG_LORAWAN_REGION_US915)
	rc = lorawan_set_region(LORAWAN_REGION_US915);
	if (rc != 0) {
		LOG_ERR("lorawan_set_region: %d", rc);
		return;
	}

	/* Apply the US915 sub-band mask BEFORE lorawan_start(). The LoRaMAC MIB
	 * rejects MIB_CHANNELS_MASK on some paths once the MAC state machine is
	 * running, and even when it accepts it the first JoinRequest can still
	 * be scheduled on a channel outside the sub-band (deterministic PRNG
	 * channel hop). That was why our very first join attempt after every
	 * boot timed out while the second always worked. */
	if (keys.subband != 0U) {
		rc = apply_us915_subband(keys.subband);
		if (rc != 0) {
			LOG_WRN("US915 subband %u apply rc=%d", keys.subband, rc);
		} else {
			LOG_INF("US915 sub-band %u active", keys.subband);
		}
	}
#endif

	rc = lorawan_start();
	if (rc != 0) {
		LOG_ERR("lorawan_start: %d", rc);
		return;
	}

	lorawan_register_downlink_callback(&dl_cb);
	lorawan_register_dr_changed_callback(dr_changed_callback);
	lorawan_enable_adr(true);

	/* If lorawan_start() restored a joined session from settings-NVM, skip
	 * the OTAA handshake entirely and pick up with persisted FCnts. This is
	 * what lets us cold-boot out of deep sleep without burning a DevNonce. */
	{
		MibRequestConfirm_t mib_req = { .Type = MIB_NETWORK_ACTIVATION };
		LoRaMacStatus_t mib_status = LoRaMacMibGetRequestConfirm(&mib_req);

		if (mib_status == LORAMAC_STATUS_OK &&
		    mib_req.Param.NetworkActivation != ACTIVATION_TYPE_NONE) {
			LOG_INF("LoRaWAN: session restored from NVM, skipping OTAA-join");
			k_mutex_lock(&g.lock, K_FOREVER);
			g.lw_joined = true;
			k_mutex_unlock(&g.lock);
			publish_status();
			goto uplink_loop;
		}
	}

	/* One-shot migration from the legacy (NVM_NONE era) monotonic DevNonce
	 * counter kept in our own NVS to loramac-node's NVM_SETTINGS-backed
	 * crypto context. Without this seed the MAC would start DevNonce=0 on a
	 * freshly flashed device whose join-server already remembers every
	 * nonce we burned pre-migration, and ChirpStack would silently drop
	 * join requests until the internal counter climbed past the last value
	 * -- i.e. ~31 × 60s of retries. We bump loramac-node's counter to
	 * (legacy + 1) so the very next join uses a fresh nonce. */
	{
		uint16_t legacy_nonce = lw_keys_peek_dev_nonce();
		MibRequestConfirm_t ctx_req = { .Type = MIB_NVM_CTXS };

		if (legacy_nonce > 0U &&
		    LoRaMacMibGetRequestConfirm(&ctx_req) == LORAMAC_STATUS_OK &&
		    ctx_req.Param.Contexts->Crypto.DevNonce < legacy_nonce) {
			LOG_INF("Seeding loramac-node DevNonce from legacy NVS: %u -> %u",
				(unsigned int)ctx_req.Param.Contexts->Crypto.DevNonce,
				(unsigned int)legacy_nonce);
			ctx_req.Param.Contexts->Crypto.DevNonce = legacy_nonce;
			(void)LoRaMacMibSetRequestConfirm(&ctx_req);
		}
	}

	/* OTAA-join loop.
	 *
	 * DevNonce must increase monotonically across boots AND across retries
	 * within a boot - LoRaWAN 1.0.4+ / 1.1 (ChirpStack's default) enforce
	 * this and silently drop JoinRequests that replay a previously-seen
	 * nonce. We persist the last-used value to NVS and bump it before every
	 * attempt. Zephyr's loramac-node wrapper writes join_cfg->otaa.dev_nonce
	 * straight into the crypto context when CONFIG_LORAWAN_NVM_NONE=y, so
	 * without this the node would transmit DevNonce=1 forever. */
	for (;;) {
		uint16_t nonce = 0U;

		lw_keys_get(&keys);
		if (!lw_keys_have_credentials()) {
			k_sleep(K_SECONDS(30));
			continue;
		}

		rc = lw_keys_next_dev_nonce(&nonce);
		if (rc != 0) {
			LOG_ERR("DevNonce alloc failed: %d", rc);
			k_sleep(K_SECONDS(30));
			continue;
		}

		join.mode = LORAWAN_ACT_OTAA;
		join.dev_eui = keys.dev_eui;
		join.otaa.join_eui = keys.join_eui;
		join.otaa.app_key = keys.app_key;
		join.otaa.nwk_key = keys.app_key;
		join.otaa.dev_nonce = nonce;

		LOG_INF("LoRaWAN: joining (OTAA), DevNonce=%u", (unsigned int)nonce);
		rc = lorawan_join(&join);
		if (rc == 0) {
			LOG_INF("LoRaWAN: joined");
			k_mutex_lock(&g.lock, K_FOREVER);
			g.lw_joined = true;
			k_mutex_unlock(&g.lock);
			publish_status();
			break;
		}

		LOG_WRN("LoRaWAN join failed: %d (DevNonce=%u), retry in 60s",
			rc, (unsigned int)nonce);
		k_sleep(K_SECONDS(60));
	}

uplink_loop:
	/* Uplink worker: block on a request semaphore, then service one
	 * lorawan_send() at a time. This is the only thread that should call
	 * lorawan_send() when the UI / active loop is running; the timer-wake
	 * path in main() still calls lw_send_uplink() directly, but only
	 * before the active loop starts so there is no concurrent sender. */
	for (;;) {
		(void)k_sem_take(&uplink_req, K_FOREVER);
		lw_send_uplink();
	}
}

/* Build and send a single uplink (best-effort). Updates g.last_lw_ret. */
static void lw_send_uplink(void)
{
	struct scale_uplink pkt;
	bool joined;
	int32_t grams_local, vbatt_local, raw_local;
	bool have_sample_local, cal_valid_local;
	int16_t grams_clamped;
	int rc;

	cal_valid_local = cal_is_valid();

	k_mutex_lock(&g.lock, K_FOREVER);
	joined = g.lw_joined;
	grams_local = g.grams;
	raw_local = g.raw;
	vbatt_local = g.vbatt_mv;
	have_sample_local = g.have_sample;
	k_mutex_unlock(&g.lock);

	if (!joined) {
		return;
	}

	pkt.version = UL_VERSION;
	pkt.flags = 0;
	if (cal_valid_local) {
		pkt.flags |= UL_FLAG_CAL_VALID;
	}
	if (have_sample_local) {
		pkt.flags |= UL_FLAG_HAVE_SAMPLE;
	}

	if (vbatt_local > 0) {
		int16_t dv = (int16_t)CLAMP(vbatt_local / 100, 0, INT16_MAX);
		pkt.vbatt_dv_be = (int16_t)sys_cpu_to_be16((uint16_t)dv);
	} else {
		pkt.vbatt_dv_be = (int16_t)sys_cpu_to_be16((uint16_t)INT16_MIN);
	}

	grams_clamped = (int16_t)CLAMP(grams_local, INT16_MIN, INT16_MAX);
	pkt.grams_be = (int16_t)sys_cpu_to_be16((uint16_t)grams_clamped);
	pkt.raw_adc_be = (int32_t)sys_cpu_to_be32((uint32_t)raw_local);

	rc = lorawan_send(LW_TX_PORT, (uint8_t *)&pkt, sizeof(pkt),
			  LORAWAN_MSG_UNCONFIRMED);

	k_mutex_lock(&g.lock, K_FOREVER);
	g.last_lw_ret = rc;
	if (rc == 0) {
		g.uplinks++;
	}
	k_mutex_unlock(&g.lock);

	if (rc != 0) {
		LOG_WRN("lorawan_send rc=%d", rc);
	} else {
		LOG_INF("uplink sent: %d g (raw=%d), vbatt=%d mV",
			grams_local, raw_local, vbatt_local);
	}
}

/* ------------------------------------------------------------------------- */
/* Sensor + battery                                                          */
/* ------------------------------------------------------------------------- */

static void sample_load_cell(void)
{
	int32_t raw = 0;
	int rc;

	if (!g.nau_available) {
		return;
	}

	rc = nau7802_read_raw(nau7802_dev, &raw);
	if (rc != 0) {
		LOG_WRN("nau7802_read_raw: %d", rc);
		return;
	}

	int32_t grams = cal_raw_to_grams(raw);

	k_mutex_lock(&g.lock, K_FOREVER);
	g.raw = raw;
	g.grams = grams;
	g.have_sample = true;
	k_mutex_unlock(&g.lock);

	publish_status();
}

static void sample_battery(void)
{
	int32_t mv = 0;
	int rc;

	rc = battery_read_mv(&mv);
	if (rc != 0) {
		LOG_DBG("battery_read_mv: %d", rc);
		return;
	}

	k_mutex_lock(&g.lock, K_FOREVER);
	g.vbatt_mv = mv;
	k_mutex_unlock(&g.lock);
	publish_status();
}

/* ------------------------------------------------------------------------- */
/* Shell                                                                     */
/* ------------------------------------------------------------------------- */

static int cmd_scale_status(const struct shell *sh, size_t argc, char **argv)
{
	int32_t raw, grams, vbatt;
	bool joined, have_sample;
	uint32_t uplinks;
	int last_lw;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	k_mutex_lock(&g.lock, K_FOREVER);
	raw = g.raw; grams = g.grams; vbatt = g.vbatt_mv;
	joined = g.lw_joined; have_sample = g.have_sample;
	uplinks = g.uplinks; last_lw = g.last_lw_ret;
	k_mutex_unlock(&g.lock);

	shell_print(sh, "node_id=%u nau=%s sample=%s",
		    (unsigned int)node_id_get(),
		    g.nau_available ? "ok" : "absent",
		    have_sample ? "yes" : "no");
	shell_print(sh, "raw=%d grams=%d cal=%s", raw, grams,
		    cal_is_valid() ? "valid" : "uncalibrated");
	shell_print(sh, "vbatt=%d mV", vbatt);
	shell_print(sh, "lorawan: %s uplinks=%u last_send=%d",
		    joined ? "joined" : "not-joined", (unsigned int)uplinks, last_lw);
	return 0;
}

static int cmd_node_id_get(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t id = node_id_get();

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	shell_print(sh, "%u 0x%08x", (unsigned int)id, (unsigned int)id);
	return 0;
}

static int cmd_node_id_set(const struct shell *sh, size_t argc, char **argv)
{
	int err = 0;
	unsigned long v;
	int rc;

	if (argc < 2) {
		shell_error(sh, "usage: node_id set <uint>");
		return -EINVAL;
	}

	v = shell_strtoul(argv[1], 0, &err);
	if (err != 0) {
		shell_error(sh, "invalid number");
		return -EINVAL;
	}

	rc = node_id_set((uint32_t)v);
	if (rc != 0) {
		shell_error(sh, "nvs write failed: %d", rc);
		return rc;
	}

	shell_print(sh, "node_id=%lu", v);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(sub_node_id,
	SHELL_CMD(get, NULL, "Print node id (decimal and hex)", cmd_node_id_get),
	SHELL_CMD(set, NULL, "Set node id (decimal or 0x hex)", cmd_node_id_set),
	SHELL_SUBCMD_SET_END
);
SHELL_CMD_REGISTER(node_id, &sub_node_id, "Node identity", NULL);

#if defined(CONFIG_SCALE_DEEP_SLEEP)
static int cmd_scale_sleep(const struct shell *sh, size_t argc, char **argv)
{
	if (argc < 2) {
		shell_print(sh, "deep_sleep=%s",
			    scale_sleep_is_enabled() ? "on" : "off");
		return 0;
	}

	if (strcmp(argv[1], "on") == 0) {
		scale_sleep_set_enabled(true);
	} else if (strcmp(argv[1], "off") == 0) {
		scale_sleep_set_enabled(false);
		shell_print(sh, "deep sleep disabled (reboot / power-cycle re-enables)");
	} else {
		shell_error(sh, "usage: scale sleep [on|off]");
		return -EINVAL;
	}

	shell_print(sh, "deep_sleep=%s",
		    scale_sleep_is_enabled() ? "on" : "off");
	return 0;
}
#endif /* CONFIG_SCALE_DEEP_SLEEP */

SHELL_STATIC_SUBCMD_SET_CREATE(sub_scale,
	SHELL_CMD(status, NULL, "Show latest sample, cal, battery, LoRaWAN", cmd_scale_status),
#if defined(CONFIG_SCALE_DEEP_SLEEP)
	SHELL_CMD(sleep, NULL,
		  "Toggle deep sleep (on|off; runtime-only, resets on boot)",
		  cmd_scale_sleep),
#endif
	SHELL_SUBCMD_SET_END
);
SHELL_CMD_REGISTER(scale, &sub_scale, "Scale node debug commands", NULL);

/* ------------------------------------------------------------------------- */
/* main                                                                      */
/* ------------------------------------------------------------------------- */

int main(void)
{
	int rc;

	k_mutex_init(&g.lock);

	rc = nvs_store_init();
	if (rc != 0) {
		LOG_ERR("NVS init failed: %d", rc);
		return 0;
	}

	(void)node_id_init();
	(void)cal_init();
	(void)lw_keys_init();

	rc = battery_init();
	if (rc != 0) {
		LOG_WRN("battery init failed: %d", rc);
	}

	(void)heartbeat_led_init();

	if (device_is_ready(nau7802_dev)) {
		g.nau_available = true;
		LOG_INF("NAU7802 device ready");
	} else {
		LOG_WRN("NAU7802 not ready (driver init failed or missing); continuing");
	}

#if defined(CONFIG_SCALE_DEEP_SLEEP)
	const enum scale_wake_cause wake = scale_sleep_wake_cause();
	const bool skip_ui = (wake == SCALE_WAKE_TIMER);
#else
	const bool skip_ui = false;
#endif

	if (!skip_ui) {
		/* Vext hold (if any) was released by the PRE_KERNEL_2 hook in
		 * sleep.c before pd_gpio re-asserted the rail, so the OLED has
		 * VCC by now and the deferred SSD1306 init inside ui_init()
		 * will succeed. */
		rc = ui_init(ui_sampler);
		if (rc != 0) {
			LOG_WRN("UI init failed: %d (display/button disabled)", rc);
		}
	}

	/* LoRaWAN brings itself up + joins (or restores from NVM) in a
	 * dedicated thread so the UI/shell remain responsive. On a timer wake
	 * the join is immediate (NVM session restore). */
	(void)k_thread_create(&lw_thread, lw_stack, K_THREAD_STACK_SIZEOF(lw_stack),
			      lw_thread_fn, NULL, NULL, NULL,
			      5, 0, K_NO_WAIT);
	k_thread_name_set(&lw_thread, "lorawan");

	/* Take an initial battery + sample before entering the loop. */
	sample_battery();
	heartbeat_led_pulse();
	sample_load_cell();

#if defined(CONFIG_SCALE_DEEP_SLEEP)
	/* Bootstrap guard: don't start the deep-sleep cadence until the user
	 * has provisioned LoRaWAN credentials via the shell -- otherwise every
	 * wake would just fail to join and sleep again, making the shell
	 * effectively unreachable. */
	const bool can_sleep = lw_keys_have_credentials();

	if (!can_sleep) {
		LOG_WRN("No LoRaWAN credentials; deep-sleep disabled until "
			"`lw dev_eui`/`lw app_key` are set and saved.");
	}

	/* Timer wake: the only reason we booted is to push an uplink and go
	 * back to sleep. Block here (no UI running anyway) until the session
	 * is restored from NVM (usually <1 s) or we hit the backstop timeout,
	 * then send one uplink and sleep. */
	if (can_sleep && wake == SCALE_WAKE_TIMER) {
		for (int i = 0; i < 300; i++) {
			bool joined;

			k_mutex_lock(&g.lock, K_FOREVER);
			joined = g.lw_joined;
			k_mutex_unlock(&g.lock);
			if (joined) {
				break;
			}
			k_msleep(100);
		}

		bool joined;

		k_mutex_lock(&g.lock, K_FOREVER);
		joined = g.lw_joined;
		k_mutex_unlock(&g.lock);
		if (joined) {
			lw_send_uplink();
		} else {
			LOG_WRN("LoRaWAN not joined within boot window; skipping uplink");
		}

		scale_sleep_deep();
	}

	/* Non-timer wake (RESET or BUTTON): fall through to the active UI
	 * loop immediately so button presses register within one tick. The
	 * lw thread will restore the session in the background; the active
	 * loop's periodic lw_send_uplink() already no-ops until lw_joined. */

	/* Power-on / button / reset: give the user a UI window. Each button
	 * press bumps ui.last_activity_ms and resets the timeout. */
	LOG_INF("Active UI window: %d ms (press button to extend)",
		CONFIG_SCALE_DEEP_SLEEP_ACTIVE_WINDOW_MS);

	uint32_t last_sample_ms = k_uptime_get_32();
	uint32_t last_batt_ms = k_uptime_get_32();

	for (;;) {
		uint32_t t = k_uptime_get_32();

		ui_tick();

		if (!ui_in_calibration()) {
			if ((t - last_sample_ms) >= (uint32_t)CONFIG_SCALE_SENSOR_PERIOD_MS) {
				last_sample_ms = t;
				heartbeat_led_pulse();
				sample_load_cell();
				/* Hand off to lw_thread -- don't block the UI. */
				lw_request_uplink();
			}
			if ((t - last_batt_ms) >= BATT_REFRESH_MS) {
				last_batt_ms = t;
				sample_battery();
			}

			if (can_sleep && scale_sleep_is_enabled() &&
			    (t - ui_last_activity_ms()) >=
			    (uint32_t)CONFIG_SCALE_DEEP_SLEEP_ACTIVE_WINDOW_MS) {
				scale_sleep_deep();
			}
		}

		k_msleep(CONFIG_SCALE_BUTTON_POLL_MS);
	}
#else
	uint32_t last_sample_ms = k_uptime_get_32();
	uint32_t last_batt_ms = k_uptime_get_32();

	for (;;) {
		uint32_t t = k_uptime_get_32();

		ui_tick();

		/* Skip background sampling during calibration so the UI's
		 * dedicated sampling has uncontended use of the I2C bus. */
		if (!ui_in_calibration()) {
			if ((t - last_sample_ms) >= (uint32_t)CONFIG_SCALE_SENSOR_PERIOD_MS) {
				last_sample_ms = t;
				heartbeat_led_pulse();
				sample_load_cell();
				/* Hand off to lw_thread -- don't block the UI. */
				lw_request_uplink();
			}
			if ((t - last_batt_ms) >= BATT_REFRESH_MS) {
				last_batt_ms = t;
				sample_battery();
			}
		}

		k_msleep(CONFIG_SCALE_BUTTON_POLL_MS);
	}
#endif

	return 0;
}
