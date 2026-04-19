/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * NAU7802 24-bit precision ADC — public API.
 *
 * Register / bit naming follows the Nuvoton NAU7802 datasheet revision 2.6
 * (Dec 4, 2023). See datasheets/NAU7802_DataSheet_EN_Rev2.6.pdf in this
 * repository, in particular section 3 ("Summary Device Register Map") and
 * section 4 ("Device Register Map Details").
 */

#ifndef ZEPHYR_INCLUDE_DRIVERS_NAU7802_H_
#define ZEPHYR_INCLUDE_DRIVERS_NAU7802_H_

/**
 * @defgroup nau7802_driver NAU7802
 * @{
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * Register map  (datasheet §3 "Summary Device Register Map")
 * ------------------------------------------------------------------------- */

#define NAU7802_REG_PU_CTRL	0x00U /* Power-up / status / reset */
#define NAU7802_REG_CTRL1	0x01U /* DRDY pin, LDO, PGA gain */
#define NAU7802_REG_CTRL2	0x02U /* Channel, conv. rate, calibration */
#define NAU7802_REG_OCAL1_B2	0x03U /* CH1 offset cal [23:16] */
#define NAU7802_REG_OCAL1_B1	0x04U /* CH1 offset cal [15:8]  */
#define NAU7802_REG_OCAL1_B0	0x05U /* CH1 offset cal [7:0]   */
#define NAU7802_REG_GCAL1_B3	0x06U /* CH1 gain cal [31:24]   */
#define NAU7802_REG_GCAL1_B2	0x07U
#define NAU7802_REG_GCAL1_B1	0x08U
#define NAU7802_REG_GCAL1_B0	0x09U
#define NAU7802_REG_OCAL2_B2	0x0AU /* CH2 offset cal [23:16] */
#define NAU7802_REG_OCAL2_B1	0x0BU
#define NAU7802_REG_OCAL2_B0	0x0CU
#define NAU7802_REG_GCAL2_B3	0x0DU /* CH2 gain cal [31:24]   */
#define NAU7802_REG_GCAL2_B2	0x0EU
#define NAU7802_REG_GCAL2_B1	0x0FU
#define NAU7802_REG_GCAL2_B0	0x10U
#define NAU7802_REG_I2C_CTRL	0x11U /* Streaming, pull-ups, BOPGA, TS */
#define NAU7802_REG_ADCO_B2	0x12U /* ADC result [23:16] */
#define NAU7802_REG_ADCO_B1	0x13U /* ADC result [15:8]  */
#define NAU7802_REG_ADCO_B0	0x14U /* ADC result [7:0]   */
#define NAU7802_REG_ADC_CTRL	0x15U /* REG_CHPS / ADC_VCM / REG_CHP */
#define NAU7802_REG_OTP_B1	0x16U /* OTP [23:16] when RD_OTP_SEL=1 */
#define NAU7802_REG_OTP_B0	0x17U /* OTP [15:8]  when RD_OTP_SEL=1 */
#define NAU7802_REG_PGA		0x1BU /* PGA / LDOMODE / RD_OTP_SEL */
#define NAU7802_REG_PWR_CTRL	0x1CU /* PGA cap / bias / current */
#define NAU7802_REG_REV_ID	0x1FU /* Chip revision (lower nibble) */

/* -------------------------------------------------------------------------
 * REG0x00: PU_CTRL  (datasheet §4.1)
 * ------------------------------------------------------------------------- */
#define NAU7802_PU_CTRL_RR	BIT(0) /* Register reset (level)         */
#define NAU7802_PU_CTRL_PUD	BIT(1) /* Power up digital               */
#define NAU7802_PU_CTRL_PUA	BIT(2) /* Power up analog (PUD=1)        */
#define NAU7802_PU_CTRL_PUR	BIT(3) /* Power up ready (RO)            */
#define NAU7802_PU_CTRL_CS	BIT(4) /* Cycle start (0->1 starts conv.) */
#define NAU7802_PU_CTRL_CR	BIT(5) /* Cycle ready / data ready (RO)  */
#define NAU7802_PU_CTRL_OSCS	BIT(6) /* 1 = external crystal           */
#define NAU7802_PU_CTRL_AVDDS	BIT(7) /* 1 = use internal LDO for AVDD  */

/* -------------------------------------------------------------------------
 * REG0x01: CTRL1  (datasheet §4.2)
 * ------------------------------------------------------------------------- */
#define NAU7802_CTRL1_PGA_MASK		(0x07U << 0)
#define NAU7802_CTRL1_PGA_SHIFT		0
#define NAU7802_CTRL1_VLDO_MASK		(0x07U << 3)
#define NAU7802_CTRL1_VLDO_SHIFT	3
#define NAU7802_CTRL1_DRDY_SEL		BIT(6) /* 1 = output sysclk on DRDY  */
#define NAU7802_CTRL1_DRDYP		BIT(7) /* 1 = DRDY active low        */

/* -------------------------------------------------------------------------
 * REG0x02: CTRL2  (datasheet §4.3)
 * ------------------------------------------------------------------------- */
#define NAU7802_CTRL2_CALMOD_MASK	(0x03U << 0)
#define NAU7802_CTRL2_CALMOD_SHIFT	0
#define NAU7802_CTRL2_CALS		BIT(2) /* Start cal / busy           */
#define NAU7802_CTRL2_CAL_ERR		BIT(3) /* Calibration error (RO)     */
#define NAU7802_CTRL2_CRS_MASK		(0x07U << 4)
#define NAU7802_CTRL2_CRS_SHIFT		4
#define NAU7802_CTRL2_CHS		BIT(7) /* 1 = channel 2              */

/* -------------------------------------------------------------------------
 * REG0x11: I2C_CTRL  (datasheet §4.8)
 * ------------------------------------------------------------------------- */
#define NAU7802_I2C_CTRL_BGPCP	BIT(0) /* 1 = disable bandgap chopper */
#define NAU7802_I2C_CTRL_TS	BIT(1) /* 1 = PGA in = temperature sensor */
#define NAU7802_I2C_CTRL_BOPGA	BIT(2) /* 1 = enable 2.5 uA burnout source */
#define NAU7802_I2C_CTRL_SI	BIT(3) /* 1 = short PGA inputs (offset meas.) */
#define NAU7802_I2C_CTRL_WPD	BIT(4) /* 1 = disable weak pull-up           */
#define NAU7802_I2C_CTRL_SPE	BIT(5) /* 1 = enable strong pull-up           */
#define NAU7802_I2C_CTRL_FRD	BIT(6) /* 1 = streaming mode 2 (fast read)    */
#define NAU7802_I2C_CTRL_CRSD	BIT(7) /* 1 = streaming mode 1 (CRSD low on rdy) */

/* -------------------------------------------------------------------------
 * REG0x15: ADC_CTRL  (datasheet §4.10)
 * ------------------------------------------------------------------------- */
#define NAU7802_ADC_CTRL_REG_CHP_MASK	(0x03U << 0)
#define NAU7802_ADC_CTRL_REG_CHP_SHIFT	0
#define NAU7802_ADC_CTRL_ADC_VCM_MASK	(0x03U << 2)
#define NAU7802_ADC_CTRL_ADC_VCM_SHIFT	2
#define NAU7802_ADC_CTRL_REG_CHPS_MASK	(0x03U << 4) /* 11 = recommended */
#define NAU7802_ADC_CTRL_REG_CHPS_SHIFT	4

/* -------------------------------------------------------------------------
 * REG0x1B: PGA  (datasheet §4.15)
 * ------------------------------------------------------------------------- */
#define NAU7802_PGA_PGACHPDIS	BIT(0) /* 1 = PGA chopper disabled    */
#define NAU7802_PGA_PGAINV	BIT(3) /* 1 = invert PGA input phase  */
#define NAU7802_PGA_BYP		BIT(4) /* 1 = PGA bypass enabled      */
#define NAU7802_PGA_BUF_EN	BIT(5) /* 1 = PGA output buffer enable */
#define NAU7802_PGA_LDOMODE	BIT(6) /* 1 = stable / lower DC gain (ESR<5) */
#define NAU7802_PGA_RD_OTP_SEL	BIT(7) /* 1 = read OTP via REG0x15    */

/* -------------------------------------------------------------------------
 * REG0x1C: PWR_CTRL  (datasheet §4.16)
 * ------------------------------------------------------------------------- */
#define NAU7802_PWR_CTRL_PGA_CURR_MASK		(0x03U << 0)
#define NAU7802_PWR_CTRL_PGA_CURR_SHIFT		0
#define NAU7802_PWR_CTRL_ADC_CURR_MASK		(0x03U << 2)
#define NAU7802_PWR_CTRL_ADC_CURR_SHIFT		2
#define NAU7802_PWR_CTRL_BIAS_CURR_MASK		(0x07U << 4)
#define NAU7802_PWR_CTRL_BIAS_CURR_SHIFT	4
#define NAU7802_PWR_CTRL_PGA_CAP_EN		BIT(7)

/* -------------------------------------------------------------------------
 * Field-value enums (datasheet §4)
 * ------------------------------------------------------------------------- */

/** PGA gain selection (CTRL1.PGA, datasheet §4.2). */
enum nau7802_gain {
	NAU7802_GAIN_1   = 0x0U,
	NAU7802_GAIN_2   = 0x1U,
	NAU7802_GAIN_4   = 0x2U,
	NAU7802_GAIN_8   = 0x3U,
	NAU7802_GAIN_16  = 0x4U,
	NAU7802_GAIN_32  = 0x5U,
	NAU7802_GAIN_64  = 0x6U,
	NAU7802_GAIN_128 = 0x7U,
};

/** Internal LDO output voltage (CTRL1.VLDO, datasheet §4.2). */
enum nau7802_ldo {
	NAU7802_LDO_4V5 = 0x0U, /* 4.5 V (default) */
	NAU7802_LDO_4V2 = 0x1U,
	NAU7802_LDO_3V9 = 0x2U,
	NAU7802_LDO_3V6 = 0x3U,
	NAU7802_LDO_3V3 = 0x4U,
	NAU7802_LDO_3V0 = 0x5U,
	NAU7802_LDO_2V7 = 0x6U,
	NAU7802_LDO_2V4 = 0x7U,
};

/** Conversion rate (CTRL2.CRS, datasheet §4.3). */
enum nau7802_sps {
	NAU7802_SPS_10  = 0x0U,
	NAU7802_SPS_20  = 0x1U,
	NAU7802_SPS_40  = 0x2U,
	NAU7802_SPS_80  = 0x3U,
	NAU7802_SPS_320 = 0x7U,
};

/** Analog input channel (CTRL2.CHS, datasheet §4.3). */
enum nau7802_channel {
	NAU7802_CHANNEL_1 = 0,
	NAU7802_CHANNEL_2 = 1,
};

/** Calibration mode (CTRL2.CALMOD, datasheet §4.3). */
enum nau7802_calmode {
	NAU7802_CALMOD_OFFSET_INTERNAL = 0x0U, /* default */
	/* 01 = reserved                                */
	NAU7802_CALMOD_OFFSET_SYSTEM   = 0x2U,
	NAU7802_CALMOD_GAIN_SYSTEM     = 0x3U,
};

/* -------------------------------------------------------------------------
 * Driver API (vtable)
 * ------------------------------------------------------------------------- */

/**
 * @brief Asynchronous capture-completion callback.
 *
 * @param dev          Device that finished the capture.
 * @param result_err   0 on success, negative errno on error/cancel.
 * @param avg          Integer mean of the collected samples (24-bit signed
 *                     domain). Valid only when @p result_err == 0.
 * @param n_collected  Number of samples actually accumulated.
 * @param user_data    Opaque pointer the caller passed to capture_async.
 *
 * Runs from the system workqueue context. Keep it short; do not call back
 * into nau7802 capture APIs from inside it (use a separate work item if
 * you want to chain another capture).
 */
typedef void (*nau7802_capture_cb_t)(const struct device *dev, int result_err,
				     int32_t avg, uint32_t n_collected,
				     void *user_data);

typedef int (*nau7802_api_read_raw)(const struct device *dev, int32_t *out_raw);
typedef int (*nau7802_api_set_gain)(const struct device *dev, enum nau7802_gain gain);
typedef int (*nau7802_api_set_sample_rate)(const struct device *dev, enum nau7802_sps sps);
typedef int (*nau7802_api_set_channel)(const struct device *dev, enum nau7802_channel ch);
typedef int (*nau7802_api_set_ldo)(const struct device *dev, enum nau7802_ldo ldo, bool internal);
typedef int (*nau7802_api_calibrate)(const struct device *dev, enum nau7802_calmode mode);
typedef int (*nau7802_api_power)(const struct device *dev, bool on);
typedef int (*nau7802_api_reset)(const struct device *dev);
typedef int (*nau7802_api_reg_read)(const struct device *dev, uint8_t reg, uint8_t *val);
typedef int (*nau7802_api_reg_write)(const struct device *dev, uint8_t reg, uint8_t val);
typedef int (*nau7802_api_read_average)(const struct device *dev, uint32_t n_samples,
					int32_t *out_avg, k_timeout_t timeout);
typedef int (*nau7802_api_capture_async)(const struct device *dev, uint32_t n_samples,
					 nau7802_capture_cb_t cb, void *user_data);
typedef int (*nau7802_api_capture_cancel)(const struct device *dev);

struct nau7802_driver_api {
	nau7802_api_read_raw		read_raw;
	nau7802_api_set_gain		set_gain;
	nau7802_api_set_sample_rate	set_sample_rate;
	nau7802_api_set_channel		set_channel;
	nau7802_api_set_ldo		set_ldo;
	nau7802_api_calibrate		calibrate;
	nau7802_api_power		power;
	nau7802_api_reset		reset;
	nau7802_api_reg_read		reg_read;
	nau7802_api_reg_write		reg_write;
	nau7802_api_read_average	read_average;
	nau7802_api_capture_async	capture_async;
	nau7802_api_capture_cancel	capture_cancel;
};

/* -------------------------------------------------------------------------
 * Inline wrappers
 * ------------------------------------------------------------------------- */

/**
 * @brief Start a conversion and read signed 24-bit ADC counts.
 *
 * Blocking. Uses DRDY GPIO when present in devicetree; otherwise polls
 * PU_CTRL.CR.
 */
static inline int nau7802_read_raw(const struct device *dev, int32_t *out_raw)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->read_raw == NULL) {
		return -ENOTSUP;
	}
	return api->read_raw(dev, out_raw);
}

/** Set PGA gain (CTRL1.PGA). */
static inline int nau7802_set_gain(const struct device *dev, enum nau7802_gain gain)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->set_gain == NULL) {
		return -ENOTSUP;
	}
	return api->set_gain(dev, gain);
}

/** Set ADC conversion rate (CTRL2.CRS). */
static inline int nau7802_set_sample_rate(const struct device *dev, enum nau7802_sps sps)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->set_sample_rate == NULL) {
		return -ENOTSUP;
	}
	return api->set_sample_rate(dev, sps);
}

/** Select analog input channel (CTRL2.CHS). */
static inline int nau7802_set_channel(const struct device *dev, enum nau7802_channel ch)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->set_channel == NULL) {
		return -ENOTSUP;
	}
	return api->set_channel(dev, ch);
}

/**
 * @brief Configure AVDD source and (when @p internal is true) the LDO voltage.
 *
 * @param internal true to power AVDD from the internal LDO (PU_CTRL.AVDDS=1)
 *                 and program CTRL1.VLDO; false to use AVDD pin directly.
 */
static inline int nau7802_set_ldo(const struct device *dev, enum nau7802_ldo ldo, bool internal)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->set_ldo == NULL) {
		return -ENOTSUP;
	}
	return api->set_ldo(dev, ldo, internal);
}

/** Run AFE calibration (CTRL2.CALS) using the given mode. */
static inline int nau7802_calibrate(const struct device *dev, enum nau7802_calmode mode)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->calibrate == NULL) {
		return -ENOTSUP;
	}
	return api->calibrate(dev, mode);
}

/** Power the chip up (PUD+PUA+CS) or down (PUD=PUA=0). */
static inline int nau7802_power(const struct device *dev, bool on)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->power == NULL) {
		return -ENOTSUP;
	}
	return api->power(dev, on);
}

/** Pulse PU_CTRL.RR to reset all registers. The driver re-runs init afterward. */
static inline int nau7802_reset(const struct device *dev)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->reset == NULL) {
		return -ENOTSUP;
	}
	return api->reset(dev);
}

/** Raw register read (datasheet §3 register map). */
static inline int nau7802_reg_read(const struct device *dev, uint8_t reg, uint8_t *val)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->reg_read == NULL) {
		return -ENOTSUP;
	}
	return api->reg_read(dev, reg, val);
}

/** Raw register write (datasheet §3 register map). */
static inline int nau7802_reg_write(const struct device *dev, uint8_t reg, uint8_t val)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->reg_write == NULL) {
		return -ENOTSUP;
	}
	return api->reg_write(dev, reg, val);
}

/**
 * @brief Synchronously collect @p n_samples and return their integer mean.
 *
 * Blocks the calling thread until @p n_samples conversions have been
 * accumulated or @p timeout expires. When the chip's DRDY line is wired
 * via devicetree, the wait is interrupt-driven so the CPU is free to
 * enter idle (Zephyr tickless) between samples; otherwise PU_CTRL.CR is
 * polled.
 *
 * If auto-sleep is enabled (CONFIG_NAU7802_AUTO_SLEEP or the per-instance
 * `nuvoton,auto-sleep` DT property), the chip is powered up + recalibrated
 * before the burst and powered down again after.
 *
 * @param dev        NAU7802 device.
 * @param n_samples  Number of samples to average (must be >= 1).
 * @param out_avg    Output: integer mean in 24-bit signed counts.
 * @param timeout    Overall deadline. Use K_FOREVER to wait indefinitely.
 *
 * @retval 0          Success.
 * @retval -EINVAL    Bad arguments.
 * @retval -EBUSY     A capture is already in progress.
 * @retval -ETIMEDOUT @p timeout elapsed before completion.
 * @retval -ECANCELED Capture was cancelled.
 * @retval other      I/O / chip error from the underlying transfer.
 */
static inline int nau7802_read_average(const struct device *dev, uint32_t n_samples,
				       int32_t *out_avg, k_timeout_t timeout)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->read_average == NULL) {
		return -ENOTSUP;
	}
	return api->read_average(dev, n_samples, out_avg, timeout);
}

/**
 * @brief Start an asynchronous capture of @p n_samples; return immediately.
 *
 * Conversions stream from the chip; the driver accumulates them via the
 * DRDY interrupt (when wired) and fires @p cb from the system workqueue
 * when @p n_samples have been collected. Until the callback fires (or
 * @ref nau7802_capture_cancel is called) the calling thread can sleep.
 *
 * Only one async capture may be in flight per device at a time.
 *
 * @param dev        NAU7802 device.
 * @param n_samples  Number of samples to accumulate (must be >= 1).
 * @param cb         Completion callback (mandatory).
 * @param user_data  Opaque pointer passed back to @p cb.
 *
 * @retval 0       Capture started; @p cb will fire on completion.
 * @retval -EINVAL Bad arguments.
 * @retval -EBUSY  A capture is already in progress.
 * @retval other   Bus / chip error setting up the burst.
 */
static inline int nau7802_capture_async(const struct device *dev, uint32_t n_samples,
					nau7802_capture_cb_t cb, void *user_data)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->capture_async == NULL) {
		return -ENOTSUP;
	}
	return api->capture_async(dev, n_samples, cb, user_data);
}

/**
 * @brief Cancel an in-flight asynchronous capture.
 *
 * If a capture is active the completion callback is invoked with
 * `result_err == -ECANCELED` and whatever samples have been collected
 * so far (the average is still computed for diagnostic value).
 *
 * @retval 0       No-op (no capture active) or cancellation queued.
 * @retval other   Bus error while cleaning up.
 */
static inline int nau7802_capture_cancel(const struct device *dev)
{
	const struct nau7802_driver_api *api = dev->api;

	if (api == NULL || api->capture_cancel == NULL) {
		return -ENOTSUP;
	}
	return api->capture_cancel(dev);
}

#ifdef __cplusplus
}
#endif

/** @} */

#endif /* ZEPHYR_INCLUDE_DRIVERS_NAU7802_H_ */
