/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Nuvoton NAU7802 24-bit ADC driver.
 *
 * Datasheet: NAU7802 Rev 2.6 (Dec 4, 2023). All section references in this
 * file (e.g. "§4.2") refer to that datasheet, copy in datasheets/.
 *
 * Power-on register sequencing follows the procedure in §2.1 ("Power-On
 * Sequencing"), with all configurable values sourced from devicetree.
 */

#define DT_DRV_COMPAT nuvoton_nau7802

#include <errno.h>
#include <stdbool.h>

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/nau7802.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(nau7802, CONFIG_NAU7802_LOG_LEVEL);

/* -------------------------------------------------------------------------
 * DT helpers — translate human-readable property values to register codes.
 * ------------------------------------------------------------------------- */

#define NAU7802_GAIN_FROM_DT(n)                                                                    \
	(DT_INST_PROP(n, nuvoton_gain) == 1 ? NAU7802_GAIN_1 :                                     \
	 DT_INST_PROP(n, nuvoton_gain) == 2 ? NAU7802_GAIN_2 :                                     \
	 DT_INST_PROP(n, nuvoton_gain) == 4 ? NAU7802_GAIN_4 :                                     \
	 DT_INST_PROP(n, nuvoton_gain) == 8 ? NAU7802_GAIN_8 :                                     \
	 DT_INST_PROP(n, nuvoton_gain) == 16 ? NAU7802_GAIN_16 :                                   \
	 DT_INST_PROP(n, nuvoton_gain) == 32 ? NAU7802_GAIN_32 :                                   \
	 DT_INST_PROP(n, nuvoton_gain) == 64 ? NAU7802_GAIN_64 :                                   \
	 NAU7802_GAIN_128)

#define NAU7802_SPS_FROM_DT(n)                                                                     \
	(DT_INST_PROP(n, nuvoton_sample_rate_sps) == 10 ? NAU7802_SPS_10 :                         \
	 DT_INST_PROP(n, nuvoton_sample_rate_sps) == 20 ? NAU7802_SPS_20 :                         \
	 DT_INST_PROP(n, nuvoton_sample_rate_sps) == 40 ? NAU7802_SPS_40 :                         \
	 DT_INST_PROP(n, nuvoton_sample_rate_sps) == 320 ? NAU7802_SPS_320 :                       \
	 NAU7802_SPS_80)

#define NAU7802_LDO_FROM_DT(n)                                                                     \
	(DT_INST_PROP(n, nuvoton_ldo_microvolt) == 2400000 ? NAU7802_LDO_2V4 :                     \
	 DT_INST_PROP(n, nuvoton_ldo_microvolt) == 2700000 ? NAU7802_LDO_2V7 :                     \
	 DT_INST_PROP(n, nuvoton_ldo_microvolt) == 3000000 ? NAU7802_LDO_3V0 :                     \
	 DT_INST_PROP(n, nuvoton_ldo_microvolt) == 3300000 ? NAU7802_LDO_3V3 :                     \
	 DT_INST_PROP(n, nuvoton_ldo_microvolt) == 3600000 ? NAU7802_LDO_3V6 :                     \
	 DT_INST_PROP(n, nuvoton_ldo_microvolt) == 3900000 ? NAU7802_LDO_3V9 :                     \
	 DT_INST_PROP(n, nuvoton_ldo_microvolt) == 4200000 ? NAU7802_LDO_4V2 :                     \
	 NAU7802_LDO_4V5)

#define NAU7802_CHANNEL_FROM_DT(n)                                                                 \
	(DT_INST_PROP(n, nuvoton_channel) == 2 ? NAU7802_CHANNEL_2 : NAU7802_CHANNEL_1)

#define NAU7802_AVDD_INTERNAL_FROM_DT(n)                                                           \
	DT_INST_ENUM_HAS_VALUE(n, nuvoton_avdd_source, internal)

#define NAU7802_EXT_XTAL_FROM_DT(n)                                                                \
	DT_INST_ENUM_HAS_VALUE(n, nuvoton_clock_source, external_crystal)

/* -------------------------------------------------------------------------
 * Per-instance state
 * ------------------------------------------------------------------------- */

struct nau7802_config {
	struct i2c_dt_spec bus;
	struct gpio_dt_spec drdy;
	bool has_drdy;

	/* DT-sourced power-up configuration */
	enum nau7802_gain	init_gain;
	enum nau7802_sps	init_sps;
	enum nau7802_channel	init_channel;
	enum nau7802_ldo	init_ldo;
	bool			avdd_internal;
	bool			external_crystal;

	bool pga_bypass;
	bool pga_buffer_disable;
	bool pga_cap_disable;
	bool pga_chopper_disable;
	bool ldomode_stable;
	bool calibrate_on_init;
	bool auto_sleep;
};

/* Async capture state, protected by data->lock except where noted. */
struct nau7802_capture_state {
	bool			active;
	bool			cancel_pending;
	uint32_t		target;
	uint32_t		collected;
	int64_t			sum;       /* int64 keeps any practical N safe */
	int			result_err;
	nau7802_capture_cb_t	cb;
	void			*user_data;
	struct k_poll_signal	done;      /* used by the sync wrapper */
	struct k_work_delayable	sample_work;
	struct k_work		complete_work;
};

struct nau7802_data {
	const struct device *dev;	/* back-pointer for work handlers */
	struct k_mutex lock;
	struct k_sem drdy_sem;
	struct gpio_callback drdy_cb;
	bool powered;
	struct nau7802_capture_state cap;
};

/* -------------------------------------------------------------------------
 * Low-level register helpers
 * ------------------------------------------------------------------------- */

static int nau7802_raw_read(const struct device *dev, uint8_t reg, uint8_t *val)
{
	const struct nau7802_config *cfg = dev->config;

	return i2c_reg_read_byte_dt(&cfg->bus, reg, val);
}

static int nau7802_raw_write(const struct device *dev, uint8_t reg, uint8_t val)
{
	const struct nau7802_config *cfg = dev->config;

	return i2c_reg_write_byte_dt(&cfg->bus, reg, val);
}

static int nau7802_modify(const struct device *dev, uint8_t reg, uint8_t mask, uint8_t set)
{
	uint8_t v;
	int ret = nau7802_raw_read(dev, reg, &v);

	if (ret != 0) {
		return ret;
	}
	v = (uint8_t)((v & (uint8_t)~mask) | (set & mask));
	return nau7802_raw_write(dev, reg, v);
}

/* -------------------------------------------------------------------------
 * DRDY ISR / wait helpers
 * ------------------------------------------------------------------------- */

static void nau7802_drdy_isr(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	struct nau7802_data *data = CONTAINER_OF(cb, struct nau7802_data, drdy_cb);

	ARG_UNUSED(port);
	ARG_UNUSED(pins);

	/* Always satisfy the synchronous waiter; if an async capture is
	 * running, also kick the workqueue so it consumes this sample.
	 * Reading data->cap.active without the mutex is OK here: it's a
	 * single bool that capture_async sets before enabling the IRQ
	 * and clears after disabling it.
	 */
	k_sem_give(&data->drdy_sem);
	if (data->cap.active) {
		(void)k_work_schedule(&data->cap.sample_work, K_NO_WAIT);
	}
}

static int nau7802_apply_drdy_polarity(const struct device *dev)
{
	const struct nau7802_config *cfg = dev->config;
	int ret;

	if (!cfg->has_drdy) {
		return 0;
	}

	/* Make the pin function = DRDY (not buffered clock). */
	ret = nau7802_modify(dev, NAU7802_REG_CTRL1, NAU7802_CTRL1_DRDY_SEL, 0);
	if (ret != 0) {
		return ret;
	}

	/* Match GPIO active level (CTRL1.DRDYP: 1 = active-low). */
	uint8_t set = (cfg->drdy.dt_flags & GPIO_ACTIVE_LOW) ? NAU7802_CTRL1_DRDYP : 0;

	return nau7802_modify(dev, NAU7802_REG_CTRL1, NAU7802_CTRL1_DRDYP, set);
}

static int nau7802_wait_conversion(const struct device *dev)
{
	const struct nau7802_config *cfg = dev->config;
	struct nau7802_data *data = dev->data;
	const k_timeout_t tmo = K_MSEC(CONFIG_NAU7802_CONVERSION_TIMEOUT_MS);

	if (cfg->has_drdy) {
		while (k_sem_take(&data->drdy_sem, K_NO_WAIT) == 0) {
		}

		int ret = k_sem_take(&data->drdy_sem, tmo);

		if (ret == 0) {
			return 0;
		}
		LOG_DBG("DRDY wait timed out (%d), polling CR", ret);
	}

	for (int n = 0; n < CONFIG_NAU7802_CONVERSION_TIMEOUT_MS; n++) {
		uint8_t pu;
		int ret = nau7802_raw_read(dev, NAU7802_REG_PU_CTRL, &pu);

		if (ret != 0) {
			return ret;
		}
		if ((pu & NAU7802_PU_CTRL_CR) != 0U) {
			return 0;
		}
		k_msleep(1);
	}

	return -ETIMEDOUT;
}

/* -------------------------------------------------------------------------
 * Calibration
 * ------------------------------------------------------------------------- */

static int nau7802_run_calibration(const struct device *dev, enum nau7802_calmode mode)
{
	uint8_t v;
	int ret;

	ret = nau7802_modify(dev, NAU7802_REG_CTRL2, NAU7802_CTRL2_CALMOD_MASK,
			     ((uint8_t)mode << NAU7802_CTRL2_CALMOD_SHIFT) &
				     NAU7802_CTRL2_CALMOD_MASK);
	if (ret != 0) {
		return ret;
	}

	ret = nau7802_modify(dev, NAU7802_REG_CTRL2, NAU7802_CTRL2_CALS, NAU7802_CTRL2_CALS);
	if (ret != 0) {
		return ret;
	}

	for (int n = 0; n < CONFIG_NAU7802_CALIBRATION_TIMEOUT_MS; n++) {
		ret = nau7802_raw_read(dev, NAU7802_REG_CTRL2, &v);
		if (ret != 0) {
			return ret;
		}
		if ((v & NAU7802_CTRL2_CALS) == 0U) {
			break;
		}
		k_msleep(1);
	}

	if ((v & NAU7802_CTRL2_CALS) != 0U) {
		return -ETIMEDOUT;
	}
	if ((v & NAU7802_CTRL2_CAL_ERR) != 0U) {
		return -EIO;
	}
	return 0;
}

/* -------------------------------------------------------------------------
 * Power-up / chip-init
 * ------------------------------------------------------------------------- */

static int nau7802_power_up(const struct device *dev)
{
	uint8_t pu;
	int ret;

	ret = nau7802_modify(dev, NAU7802_REG_PU_CTRL, NAU7802_PU_CTRL_PUD,
			     NAU7802_PU_CTRL_PUD);
	if (ret != 0) {
		return ret;
	}
	ret = nau7802_modify(dev, NAU7802_REG_PU_CTRL, NAU7802_PU_CTRL_PUA,
			     NAU7802_PU_CTRL_PUA);
	if (ret != 0) {
		return ret;
	}

	for (int n = 0; n < 100; n++) {
		ret = nau7802_raw_read(dev, NAU7802_REG_PU_CTRL, &pu);
		if (ret != 0) {
			return ret;
		}
		if ((pu & NAU7802_PU_CTRL_PUR) != 0U) {
			return 0;
		}
		k_msleep(1);
	}
	return -ETIMEDOUT;
}

/*
 * The NAU7802's internal POR releases a few ms after DVDD is stable
 * (datasheet §1.14), and on cold boot the bus controller occasionally
 * needs a retry too. Probe with a short retry loop so the driver init
 * doesn't fail just because we got there a hair too early.
 */
#define NAU7802_PROBE_RETRIES 10U
#define NAU7802_PROBE_DELAY_MS 5U

static int nau7802_probe(const struct device *dev)
{
	const struct nau7802_config *cfg = dev->config;
	uint8_t scratch;
	int ret = -EIO;

	for (unsigned int i = 0; i < NAU7802_PROBE_RETRIES; i++) {
		ret = i2c_reg_read_byte_dt(&cfg->bus, NAU7802_REG_PU_CTRL, &scratch);
		if (ret == 0) {
			if (i > 0) {
				LOG_DBG("Probe succeeded after %u retries", i);
			}
			return 0;
		}
		k_msleep(NAU7802_PROBE_DELAY_MS);
	}

	LOG_ERR("No ACK from NAU7802 at 0x%02x on %s after %u tries (err %d). "
		"Check wiring, 3V3, and SDA/SCL pull-ups (4.7k to 3V3).",
		cfg->bus.addr, cfg->bus.bus->name, NAU7802_PROBE_RETRIES, ret);
	return ret;
}

static int nau7802_chip_init(const struct device *dev)
{
	const struct nau7802_config *cfg = dev->config;
	struct nau7802_data *data = dev->data;
	int ret;

	ret = nau7802_probe(dev);
	if (ret != 0) {
		return ret;
	}

	/* §2.1 step 1: register reset. */
	ret = nau7802_modify(dev, NAU7802_REG_PU_CTRL, NAU7802_PU_CTRL_RR, NAU7802_PU_CTRL_RR);
	if (ret != 0) {
		return ret;
	}
	k_msleep(1);
	ret = nau7802_modify(dev, NAU7802_REG_PU_CTRL, NAU7802_PU_CTRL_RR, 0);
	if (ret != 0) {
		return ret;
	}

	/* §2.1 step 2-3: power up digital + analog, wait PUR=1. */
	ret = nau7802_power_up(dev);
	if (ret != 0) {
		LOG_ERR("Chip did not signal PUR=1 after power-up");
		return ret;
	}

	/* Cycle start so conversions actually run. */
	ret = nau7802_modify(dev, NAU7802_REG_PU_CTRL, NAU7802_PU_CTRL_CS, NAU7802_PU_CTRL_CS);
	if (ret != 0) {
		return ret;
	}

	/* AVDD source + clock select live in PU_CTRL. */
	uint8_t pu_set = 0;

	if (cfg->avdd_internal) {
		pu_set |= NAU7802_PU_CTRL_AVDDS;
	}
	if (cfg->external_crystal) {
		pu_set |= NAU7802_PU_CTRL_OSCS;
	}
	ret = nau7802_modify(dev, NAU7802_REG_PU_CTRL,
			     NAU7802_PU_CTRL_AVDDS | NAU7802_PU_CTRL_OSCS, pu_set);
	if (ret != 0) {
		return ret;
	}

	/* CTRL1: VLDO + PGA gain (DRDYP / DRDY_SEL handled separately). */
	uint8_t ctrl1_mask = NAU7802_CTRL1_VLDO_MASK | NAU7802_CTRL1_PGA_MASK;
	uint8_t ctrl1_val =
		((uint8_t)cfg->init_ldo << NAU7802_CTRL1_VLDO_SHIFT) & NAU7802_CTRL1_VLDO_MASK;
	ctrl1_val |= ((uint8_t)cfg->init_gain << NAU7802_CTRL1_PGA_SHIFT) & NAU7802_CTRL1_PGA_MASK;

	ret = nau7802_modify(dev, NAU7802_REG_CTRL1, ctrl1_mask, ctrl1_val);
	if (ret != 0) {
		return ret;
	}

	/* CTRL2: channel + conversion rate (don't touch CALS/CAL_ERR/CALMOD). */
	uint8_t ctrl2_mask = NAU7802_CTRL2_CHS | NAU7802_CTRL2_CRS_MASK;
	uint8_t ctrl2_val =
		((uint8_t)cfg->init_sps << NAU7802_CTRL2_CRS_SHIFT) & NAU7802_CTRL2_CRS_MASK;

	if (cfg->init_channel == NAU7802_CHANNEL_2) {
		ctrl2_val |= NAU7802_CTRL2_CHS;
	}
	ret = nau7802_modify(dev, NAU7802_REG_CTRL2, ctrl2_mask, ctrl2_val);
	if (ret != 0) {
		return ret;
	}

	/* §4.10: REG_CHPS = 11 is the recommended value. */
	uint8_t adc_ctrl_v = (0x3U << NAU7802_ADC_CTRL_REG_CHPS_SHIFT);

	ret = nau7802_modify(dev, NAU7802_REG_ADC_CTRL, NAU7802_ADC_CTRL_REG_CHPS_MASK,
			     adc_ctrl_v);
	if (ret != 0) {
		return ret;
	}

	/* PWR_CTRL.PGA_CAP_EN — enabled by default (cap on VIN2P/VIN2N). */
	ret = nau7802_modify(dev, NAU7802_REG_PWR_CTRL, NAU7802_PWR_CTRL_PGA_CAP_EN,
			     cfg->pga_cap_disable ? 0 : NAU7802_PWR_CTRL_PGA_CAP_EN);
	if (ret != 0) {
		return ret;
	}

	/* PGA register: buffer-en, bypass, ldomode, chopper-disable. */
	uint8_t pga_mask = NAU7802_PGA_BUF_EN | NAU7802_PGA_BYP | NAU7802_PGA_LDOMODE |
			   NAU7802_PGA_PGACHPDIS;
	uint8_t pga_val = 0;

	if (!cfg->pga_buffer_disable) {
		pga_val |= NAU7802_PGA_BUF_EN;
	}
	if (cfg->pga_bypass) {
		pga_val |= NAU7802_PGA_BYP;
	}
	if (cfg->ldomode_stable) {
		pga_val |= NAU7802_PGA_LDOMODE;
	}
	if (cfg->pga_chopper_disable) {
		pga_val |= NAU7802_PGA_PGACHPDIS;
	}
	ret = nau7802_modify(dev, NAU7802_REG_PGA, pga_mask, pga_val);
	if (ret != 0) {
		return ret;
	}

	/* Re-apply DRDY pin function/polarity if the host wired up INT. */
	ret = nau7802_apply_drdy_polarity(dev);
	if (ret != 0) {
		return ret;
	}

	/* Allow analog to settle (datasheet §1.3 T_RDY ≈ 600 ms at 10 SPS). */
	k_msleep(250);

	if (cfg->calibrate_on_init) {
		ret = nau7802_run_calibration(dev, NAU7802_CALMOD_OFFSET_INTERNAL);
		if (ret != 0) {
			LOG_ERR("Initial calibration failed: %d", ret);
			return ret;
		}
	}

	data->powered = true;
	return 0;
}

/* -------------------------------------------------------------------------
 * Public API impls
 * ------------------------------------------------------------------------- */

/* Read the latest 24-bit ADC result. Caller must hold data->lock. */
static int nau7802_read_adc(const struct device *dev, int32_t *out_raw)
{
	uint8_t msb, mid, lsb;
	uint32_t uval;
	int ret;

	ret = nau7802_raw_read(dev, NAU7802_REG_ADCO_B2, &msb);
	if (ret != 0) {
		return ret;
	}
	ret = nau7802_raw_read(dev, NAU7802_REG_ADCO_B1, &mid);
	if (ret != 0) {
		return ret;
	}
	ret = nau7802_raw_read(dev, NAU7802_REG_ADCO_B0, &lsb);
	if (ret != 0) {
		return ret;
	}

	uval = ((uint32_t)msb << 16) | ((uint32_t)mid << 8) | (uint32_t)lsb;
	if ((uval & 0x800000U) != 0U) {
		uval |= 0xFF000000U;
	}
	*out_raw = (int32_t)uval;
	return 0;
}

static int nau7802_read_raw_impl(const struct device *dev, int32_t *out_raw)
{
	struct nau7802_data *data = dev->data;
	int ret;

	if (out_raw == NULL) {
		return -EINVAL;
	}

	k_mutex_lock(&data->lock, K_FOREVER);

	if (!data->powered) {
		ret = -ESHUTDOWN;
		goto out;
	}
	if (data->cap.active) {
		ret = -EBUSY;
		goto out;
	}

	ret = nau7802_modify(dev, NAU7802_REG_PU_CTRL, NAU7802_PU_CTRL_CS, NAU7802_PU_CTRL_CS);
	if (ret != 0) {
		goto out;
	}

	ret = nau7802_wait_conversion(dev);
	if (ret != 0) {
		goto out;
	}

	ret = nau7802_read_adc(dev, out_raw);

out:
	k_mutex_unlock(&data->lock);
	return ret;
}

static int nau7802_set_gain_impl(const struct device *dev, enum nau7802_gain gain)
{
	struct nau7802_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);
	ret = nau7802_modify(dev, NAU7802_REG_CTRL1, NAU7802_CTRL1_PGA_MASK,
			     ((uint8_t)gain << NAU7802_CTRL1_PGA_SHIFT) & NAU7802_CTRL1_PGA_MASK);
	k_mutex_unlock(&data->lock);
	return ret;
}

static int nau7802_set_sample_rate_impl(const struct device *dev, enum nau7802_sps sps)
{
	struct nau7802_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);
	ret = nau7802_modify(dev, NAU7802_REG_CTRL2, NAU7802_CTRL2_CRS_MASK,
			     ((uint8_t)sps << NAU7802_CTRL2_CRS_SHIFT) & NAU7802_CTRL2_CRS_MASK);
	k_mutex_unlock(&data->lock);
	return ret;
}

static int nau7802_set_channel_impl(const struct device *dev, enum nau7802_channel ch)
{
	struct nau7802_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);
	ret = nau7802_modify(dev, NAU7802_REG_CTRL2, NAU7802_CTRL2_CHS,
			     (ch == NAU7802_CHANNEL_2) ? NAU7802_CTRL2_CHS : 0);
	k_mutex_unlock(&data->lock);
	return ret;
}

static int nau7802_set_ldo_impl(const struct device *dev, enum nau7802_ldo ldo, bool internal)
{
	struct nau7802_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);

	ret = nau7802_modify(dev, NAU7802_REG_CTRL1, NAU7802_CTRL1_VLDO_MASK,
			     ((uint8_t)ldo << NAU7802_CTRL1_VLDO_SHIFT) & NAU7802_CTRL1_VLDO_MASK);
	if (ret != 0) {
		goto out;
	}

	ret = nau7802_modify(dev, NAU7802_REG_PU_CTRL, NAU7802_PU_CTRL_AVDDS,
			     internal ? NAU7802_PU_CTRL_AVDDS : 0);
out:
	k_mutex_unlock(&data->lock);
	return ret;
}

static int nau7802_calibrate_impl(const struct device *dev, enum nau7802_calmode mode)
{
	struct nau7802_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);
	if (!data->powered) {
		ret = -ESHUTDOWN;
	} else {
		ret = nau7802_run_calibration(dev, mode);
	}
	k_mutex_unlock(&data->lock);
	return ret;
}

static int nau7802_power_impl(const struct device *dev, bool on)
{
	struct nau7802_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);

	if (on) {
		ret = nau7802_power_up(dev);
		data->powered = (ret == 0);
	} else {
		ret = nau7802_modify(dev, NAU7802_REG_PU_CTRL,
				     NAU7802_PU_CTRL_PUA | NAU7802_PU_CTRL_PUD, 0);
		data->powered = false;
	}

	k_mutex_unlock(&data->lock);
	return ret;
}

static int nau7802_reset_impl(const struct device *dev)
{
	struct nau7802_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);
	data->powered = false;
	ret = nau7802_chip_init(dev);
	k_mutex_unlock(&data->lock);
	return ret;
}

/* -------------------------------------------------------------------------
 * Async capture state machine
 *
 * Lifecycle (mutex held while inspecting/mutating cap.*):
 *
 *   capture_async()        prepare()  ── wake+recal if auto-sleep
 *      │                        │
 *      ▼                        ▼
 *   cap.active = true   set CS, arm DRDY IRQ (or schedule poll)
 *      │
 *      ▼
 *   sample_work_fn  ◄──── DRDY ISR / self-reschedule (poll mode)
 *      │   read 3 bytes; sum += val; collected++
 *      │   if collected == target  →  finish(0)
 *      │   if cancel_pending      →  finish(-ECANCELED)
 *      │
 *      ▼
 *   finish()  ── teardown(): clear CS, optional power-down,
 *                            cap.active = false, queue complete_work
 *
 *   complete_work_fn  ── invokes user callback + raises k_poll_signal
 *
 * Polling fallback period (when drdy is not wired): chosen to be ~half
 * the conversion interval so we don't add more than one cycle of latency.
 * ------------------------------------------------------------------------- */

/* Map current CTRL2.CRS code back to milliseconds per conversion. */
static uint32_t nau7802_period_ms(const struct device *dev)
{
	uint8_t v;

	if (nau7802_raw_read(dev, NAU7802_REG_CTRL2, &v) != 0) {
		return 13U; /* assume 80 SPS (~12.5 ms) */
	}

	switch ((v & NAU7802_CTRL2_CRS_MASK) >> NAU7802_CTRL2_CRS_SHIFT) {
	case NAU7802_SPS_10:  return 100U;
	case NAU7802_SPS_20:  return 50U;
	case NAU7802_SPS_40:  return 25U;
	case NAU7802_SPS_80:  return 13U;
	case NAU7802_SPS_320: return 4U;
	default:              return 13U;
	}
}

/* Tear down a capture (caller holds data->lock). */
static int nau7802_capture_teardown(const struct device *dev)
{
	const struct nau7802_config *cfg = dev->config;
	struct nau7802_data *data = dev->data;
	int ret = 0;

	/* Stop continuous conversions; DRDY won't fire again until CS is set. */
	(void)nau7802_modify(dev, NAU7802_REG_PU_CTRL, NAU7802_PU_CTRL_CS, 0);

	if (cfg->auto_sleep) {
		ret = nau7802_modify(dev, NAU7802_REG_PU_CTRL,
				     NAU7802_PU_CTRL_PUA | NAU7802_PU_CTRL_PUD, 0);
		data->powered = false;
	}

	data->cap.active = false;
	data->cap.cancel_pending = false;
	return ret;
}

/* Bring the chip up for a capture. Caller holds data->lock. */
static int nau7802_capture_prepare(const struct device *dev)
{
	const struct nau7802_config *cfg = dev->config;
	struct nau7802_data *data = dev->data;
	int ret;

	if (cfg->auto_sleep || !data->powered) {
		ret = nau7802_power_up(dev);
		if (ret != 0) {
			return ret;
		}
		data->powered = true;

		/* Re-applying DRDY config is cheap and idempotent; do it
		 * after wake so the pin function is correct.
		 */
		ret = nau7802_apply_drdy_polarity(dev);
		if (ret != 0) {
			return ret;
		}

		/* Always recal on wake (per design choice). */
		ret = nau7802_run_calibration(dev, NAU7802_CALMOD_OFFSET_INTERNAL);
		if (ret != 0) {
			LOG_WRN("Wake-time recal failed: %d", ret);
			return ret;
		}
	}

	/* Drain any stale DRDY events from previous activity. */
	while (k_sem_take(&data->drdy_sem, K_NO_WAIT) == 0) {
	}

	/* CR may already be asserted from a conversion that completed
	 * before we armed this capture (in continuous mode the chip just
	 * keeps overwriting ADCO; CR sticks at 1 until ADCO is read).
	 * Drop that stale sample with a clearing read so the *next*
	 * conversion produces a fresh DRDY rising edge whose ADCO
	 * contents we know are stable.
	 */
	{
		uint8_t pu;

		if (nau7802_raw_read(dev, NAU7802_REG_PU_CTRL, &pu) == 0 &&
		    (pu & NAU7802_PU_CTRL_CR) != 0U) {
			int32_t junk;

			(void)nau7802_read_adc(dev, &junk);
		}
	}

	/* Start continuous conversions. */
	return nau7802_modify(dev, NAU7802_REG_PU_CTRL, NAU7802_PU_CTRL_CS,
			      NAU7802_PU_CTRL_CS);
}

static void nau7802_capture_finish(const struct device *dev, int err)
{
	struct nau7802_data *data = dev->data;

	(void)nau7802_capture_teardown(dev);
	data->cap.result_err = err;
	(void)k_work_submit(&data->cap.complete_work);
}

static void nau7802_sample_work_fn(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct nau7802_capture_state *cap =
		CONTAINER_OF(dwork, struct nau7802_capture_state, sample_work);
	struct nau7802_data *data = CONTAINER_OF(cap, struct nau7802_data, cap);
	const struct device *dev = data->dev;
	const struct nau7802_config *cfg = dev->config;
	int32_t sample;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);

	if (!cap->active) {
		goto out;
	}
	if (cap->cancel_pending) {
		nau7802_capture_finish(dev, -ECANCELED);
		goto out;
	}

	/* Always verify CR=1 before reading ADCO. In IRQ mode this is a
	 * cheap sanity check that protects against torn reads if we ever
	 * get scheduled before the chip has finished writing ADCO; in
	 * poll mode it's how we know data is ready at all.
	 */
	{
		uint8_t pu;

		ret = nau7802_raw_read(dev, NAU7802_REG_PU_CTRL, &pu);
		if (ret != 0) {
			nau7802_capture_finish(dev, ret);
			goto out;
		}
		if ((pu & NAU7802_PU_CTRL_CR) == 0U) {
			if (cfg->has_drdy) {
				/* Next DRDY rising edge will requeue us. */
				goto out;
			}
			(void)k_work_schedule(&cap->sample_work,
					      K_MSEC(MAX(1U, nau7802_period_ms(dev) / 2U)));
			goto out;
		}
	}

	ret = nau7802_read_adc(dev, &sample);
	if (ret != 0) {
		nau7802_capture_finish(dev, ret);
		goto out;
	}

	cap->sum += sample;
	cap->collected++;

	if (cap->collected >= cap->target) {
		nau7802_capture_finish(dev, 0);
		goto out;
	}

	/* In poll mode, schedule the next read. In IRQ mode, do nothing —
	 * the next DRDY edge will requeue us.
	 */
	if (!cfg->has_drdy) {
		(void)k_work_schedule(&cap->sample_work,
				      K_MSEC(MAX(1U, nau7802_period_ms(dev) / 2U)));
	}

out:
	k_mutex_unlock(&data->lock);
}

static void nau7802_complete_work_fn(struct k_work *work)
{
	struct nau7802_capture_state *cap =
		CONTAINER_OF(work, struct nau7802_capture_state, complete_work);
	struct nau7802_data *data = CONTAINER_OF(cap, struct nau7802_data, cap);
	const struct device *dev = data->dev;
	nau7802_capture_cb_t cb;
	void *user;
	int err;
	uint32_t n;
	int32_t avg;

	k_mutex_lock(&data->lock, K_FOREVER);
	cb   = cap->cb;
	user = cap->user_data;
	err  = cap->result_err;
	n    = cap->collected;
	avg  = (n > 0) ? (int32_t)(cap->sum / (int64_t)n) : 0;
	k_mutex_unlock(&data->lock);

	if (cb != NULL) {
		cb(dev, err, avg, n, user);
	}
	k_poll_signal_raise(&cap->done, err);
}

static int nau7802_capture_async_impl(const struct device *dev, uint32_t n_samples,
				      nau7802_capture_cb_t cb, void *user_data)
{
	const struct nau7802_config *cfg = dev->config;
	struct nau7802_data *data = dev->data;
	int ret;

	if (n_samples == 0U) {
		return -EINVAL;
	}

	k_mutex_lock(&data->lock, K_FOREVER);

	if (data->cap.active) {
		ret = -EBUSY;
		goto out;
	}

	data->cap.target = n_samples;
	data->cap.collected = 0;
	data->cap.sum = 0;
	data->cap.result_err = 0;
	data->cap.cancel_pending = false;
	data->cap.cb = cb;
	data->cap.user_data = user_data;
	k_poll_signal_reset(&data->cap.done);

	ret = nau7802_capture_prepare(dev);
	if (ret != 0) {
		(void)nau7802_modify(dev, NAU7802_REG_PU_CTRL, NAU7802_PU_CTRL_CS, 0);
		goto out;
	}

	data->cap.active = true;

	if (cfg->has_drdy) {
		/* DRDY IRQ stays armed from device init; if the line is
		 * already asserted (we missed the edge while waking the
		 * chip) pump the workqueue once so we don't stall.
		 */
		(void)k_work_schedule(&data->cap.sample_work, K_NO_WAIT);
	} else {
		(void)k_work_schedule(&data->cap.sample_work,
				      K_MSEC(MAX(1U, nau7802_period_ms(dev) / 2U)));
	}

out:
	k_mutex_unlock(&data->lock);
	return ret;
}

static int nau7802_capture_cancel_impl(const struct device *dev)
{
	struct nau7802_data *data = dev->data;

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->cap.active) {
		data->cap.cancel_pending = true;
		/* Make sure something runs to observe the cancel. */
		(void)k_work_schedule(&data->cap.sample_work, K_NO_WAIT);
	}
	k_mutex_unlock(&data->lock);
	return 0;
}

/* Synchronous wrapper: starts a capture, then blocks on cap.done. */
static void nau7802_sync_cb(const struct device *dev, int err, int32_t avg,
			    uint32_t n, void *user_data)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(err);
	ARG_UNUSED(avg);
	ARG_UNUSED(n);
	ARG_UNUSED(user_data);
}

static int nau7802_read_average_impl(const struct device *dev, uint32_t n_samples,
				     int32_t *out_avg, k_timeout_t timeout)
{
	struct nau7802_data *data = dev->data;
	struct k_poll_event ev;
	int ret;

	if (out_avg == NULL || n_samples == 0U) {
		return -EINVAL;
	}

	ret = nau7802_capture_async_impl(dev, n_samples, nau7802_sync_cb, NULL);
	if (ret != 0) {
		return ret;
	}

	k_poll_event_init(&ev, K_POLL_TYPE_SIGNAL, K_POLL_MODE_NOTIFY_ONLY,
			  &data->cap.done);

	ret = k_poll(&ev, 1, timeout);
	if (ret == -EAGAIN) {
		(void)nau7802_capture_cancel_impl(dev);
		/* Drain the (now-pending) completion so the signal isn't
		 * left raised for the next caller. */
		(void)k_poll(&ev, 1, K_MSEC(50));
		return -ETIMEDOUT;
	}
	if (ret != 0) {
		return ret;
	}

	int signaled, signal_result;

	k_poll_signal_check(&data->cap.done, &signaled, &signal_result);
	if (!signaled) {
		return -EIO;
	}

	if (signal_result != 0) {
		return signal_result;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->cap.collected == 0U) {
		ret = -EIO;
	} else {
		*out_avg = (int32_t)(data->cap.sum / (int64_t)data->cap.collected);
		ret = 0;
	}
	k_mutex_unlock(&data->lock);

	return ret;
}

static int nau7802_reg_read_impl(const struct device *dev, uint8_t reg, uint8_t *val)
{
	struct nau7802_data *data = dev->data;
	int ret;

	if (val == NULL) {
		return -EINVAL;
	}
	k_mutex_lock(&data->lock, K_FOREVER);
	ret = nau7802_raw_read(dev, reg, val);
	k_mutex_unlock(&data->lock);
	return ret;
}

static int nau7802_reg_write_impl(const struct device *dev, uint8_t reg, uint8_t val)
{
	struct nau7802_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);
	ret = nau7802_raw_write(dev, reg, val);
	k_mutex_unlock(&data->lock);
	return ret;
}

/* -------------------------------------------------------------------------
 * Zephyr device init
 * ------------------------------------------------------------------------- */

static int nau7802_init(const struct device *dev)
{
	const struct nau7802_config *cfg = dev->config;
	struct nau7802_data *data = dev->data;
	int ret;

	if (!device_is_ready(cfg->bus.bus)) {
		LOG_ERR("I2C bus not ready");
		return -ENODEV;
	}

	data->dev = dev;
	k_mutex_init(&data->lock);
	k_work_init_delayable(&data->cap.sample_work, nau7802_sample_work_fn);
	k_work_init(&data->cap.complete_work, nau7802_complete_work_fn);
	k_poll_signal_init(&data->cap.done);

	if (cfg->has_drdy) {
		if (!gpio_is_ready_dt(&cfg->drdy)) {
			LOG_ERR("DRDY GPIO device not ready");
			return -ENODEV;
		}

		k_sem_init(&data->drdy_sem, 0, 4);

		ret = gpio_pin_configure_dt(&cfg->drdy, GPIO_INPUT);
		if (ret != 0) {
			return ret;
		}

		gpio_init_callback(&data->drdy_cb, nau7802_drdy_isr, BIT(cfg->drdy.pin));
		ret = gpio_add_callback(cfg->drdy.port, &data->drdy_cb);
		if (ret != 0) {
			return ret;
		}

		ret = gpio_pin_interrupt_configure_dt(&cfg->drdy, GPIO_INT_EDGE_TO_ACTIVE);
		if (ret != 0) {
			return ret;
		}
	}

	ret = nau7802_chip_init(dev);
	if (ret != 0) {
		LOG_ERR("Chip init failed: %d", ret);
		return ret;
	}

	LOG_INF("NAU7802 ready (%s, gain=%d, sps=%d, ch=%d)",
		cfg->has_drdy ? "DRDY GPIO" : "poll CR",
		1 << (int)cfg->init_gain,
		cfg->init_sps == NAU7802_SPS_320 ? 320 : (10 << (int)cfg->init_sps),
		(int)cfg->init_channel + 1);
	return 0;
}

static const struct nau7802_driver_api nau7802_driver_api = {
	.read_raw	= nau7802_read_raw_impl,
	.set_gain	= nau7802_set_gain_impl,
	.set_sample_rate = nau7802_set_sample_rate_impl,
	.set_channel	= nau7802_set_channel_impl,
	.set_ldo	= nau7802_set_ldo_impl,
	.calibrate	= nau7802_calibrate_impl,
	.power		= nau7802_power_impl,
	.reset		= nau7802_reset_impl,
	.reg_read	= nau7802_reg_read_impl,
	.reg_write	= nau7802_reg_write_impl,
	.read_average	= nau7802_read_average_impl,
	.capture_async	= nau7802_capture_async_impl,
	.capture_cancel	= nau7802_capture_cancel_impl,
};

#define NAU7802_DEFINE(inst)                                                                       \
	static const struct nau7802_config nau7802_cfg_##inst = {                                  \
		.bus = I2C_DT_SPEC_INST_GET(inst),                                                 \
		.drdy = GPIO_DT_SPEC_INST_GET_OR(inst, drdy_gpios, {0}),                           \
		.has_drdy = DT_INST_NODE_HAS_PROP(inst, drdy_gpios),                               \
		.init_gain = NAU7802_GAIN_FROM_DT(inst),                                           \
		.init_sps = NAU7802_SPS_FROM_DT(inst),                                             \
		.init_channel = NAU7802_CHANNEL_FROM_DT(inst),                                     \
		.init_ldo = NAU7802_LDO_FROM_DT(inst),                                             \
		.avdd_internal = NAU7802_AVDD_INTERNAL_FROM_DT(inst),                              \
		.external_crystal = NAU7802_EXT_XTAL_FROM_DT(inst),                                \
		.pga_bypass = DT_INST_PROP(inst, nuvoton_pga_bypass),                              \
		.pga_buffer_disable = DT_INST_PROP(inst, nuvoton_pga_buffer_disable),              \
		.pga_cap_disable = DT_INST_PROP(inst, nuvoton_pga_cap_disable),                    \
		.pga_chopper_disable = DT_INST_PROP(inst, nuvoton_pga_chopper_disable),            \
		.ldomode_stable = DT_INST_PROP(inst, nuvoton_ldomode_stable),                      \
		.calibrate_on_init = !DT_INST_PROP(inst, nuvoton_skip_init_calibration),           \
		.auto_sleep = DT_INST_PROP_OR(inst, nuvoton_auto_sleep,                            \
					      IS_ENABLED(CONFIG_NAU7802_AUTO_SLEEP)),              \
	};                                                                                         \
	static struct nau7802_data nau7802_data_##inst;                                            \
	DEVICE_DT_INST_DEFINE(inst, nau7802_init, NULL, &nau7802_data_##inst,                      \
			      &nau7802_cfg_##inst, POST_KERNEL, CONFIG_NAU7802_INIT_PRIORITY,      \
			      &nau7802_driver_api);

DT_INST_FOREACH_STATUS_OKAY(NAU7802_DEFINE)
