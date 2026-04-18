/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Register sequencing derived from SparkFun's NAU7802 Arduino library
 * (NAU7802_PU_CTRL / CTRL1 / CTRL2 layout and power-up order).
 */

#include "nau7802.h"

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>

#define NAU7802_REG_PU_CTRL	0x00U
#define NAU7802_REG_CTRL1	0x01U
#define NAU7802_REG_CTRL2	0x02U
#define NAU7802_REG_ADC	0x15U
#define NAU7802_REG_PGA	0x1BU
#define NAU7802_REG_PGA_PWR	0x1CU
#define NAU7802_REG_ADCO_B2	0x12U

/* PU_CTRL (SparkFun enum bit indices). */
#define PU_CTRL_RR	BIT(0)
#define PU_CTRL_PUD	BIT(1)
#define PU_CTRL_PUA	BIT(2)
#define PU_CTRL_PUR	BIT(3)
#define PU_CTRL_CS	BIT(4)
#define PU_CTRL_CR	BIT(5)
#define PU_CTRL_AVDDS	BIT(7)

#define NAU7802_GAIN_128	0x07U
#define NAU7802_LDO_3V3	0x04U
#define NAU7802_SPS_80		0x03U

static int write_reg(const struct i2c_dt_spec *bus, uint8_t reg, uint8_t val)
{
	return i2c_reg_write_byte_dt(bus, reg, val);
}

static int read_reg(const struct i2c_dt_spec *bus, uint8_t reg, uint8_t *val)
{
	return i2c_reg_read_byte_dt(bus, reg, val);
}

static int modify_reg(const struct i2c_dt_spec *bus, uint8_t reg, uint8_t mask, uint8_t set)
{
	uint8_t v;
	int ret = read_reg(bus, reg, &v);

	if (ret != 0) {
		return ret;
	}
	v = (uint8_t)((v & (uint8_t)~mask) | (set & mask));
	return write_reg(bus, reg, v);
}

int nau7802_init(const struct i2c_dt_spec *bus)
{
	uint8_t tmp;
	int ret;

	if (!device_is_ready(bus->bus)) {
		return -ENODEV;
	}

	/* reset() */
	ret = modify_reg(bus, NAU7802_REG_PU_CTRL, PU_CTRL_RR, PU_CTRL_RR);
	if (ret != 0) {
		return ret;
	}
	k_msleep(1);
	ret = modify_reg(bus, NAU7802_REG_PU_CTRL, PU_CTRL_RR, 0);
	if (ret != 0) {
		return ret;
	}

	/* powerUp(): digital + analog, wait for PUR, then CS */
	ret = modify_reg(bus, NAU7802_REG_PU_CTRL, PU_CTRL_PUD, PU_CTRL_PUD);
	if (ret != 0) {
		return ret;
	}
	ret = modify_reg(bus, NAU7802_REG_PU_CTRL, PU_CTRL_PUA, PU_CTRL_PUA);
	if (ret != 0) {
		return ret;
	}

	for (int n = 0; n < 100; n++) {
		ret = read_reg(bus, NAU7802_REG_PU_CTRL, &tmp);
		if (ret != 0) {
			return ret;
		}
		if ((tmp & PU_CTRL_PUR) != 0U) {
			break;
		}
		k_msleep(1);
	}

	ret = modify_reg(bus, NAU7802_REG_PU_CTRL, PU_CTRL_CS, PU_CTRL_CS);
	if (ret != 0) {
		return ret;
	}

	/* setLDO(3V3) + enable AVDD LDO */
	ret = modify_reg(bus, NAU7802_REG_CTRL1, (uint8_t)(0x07U << 3),
			 (uint8_t)(NAU7802_LDO_3V3 << 3));
	if (ret != 0) {
		return ret;
	}
	ret = modify_reg(bus, NAU7802_REG_PU_CTRL, PU_CTRL_AVDDS, PU_CTRL_AVDDS);
	if (ret != 0) {
		return ret;
	}

	/* setGain(128): CTRL1[2:0] */
	ret = modify_reg(bus, NAU7802_REG_CTRL1, 0x07U, NAU7802_GAIN_128);
	if (ret != 0) {
		return ret;
	}

	/* setSampleRate(80): CTRL2[6:4] CRS */
	ret = modify_reg(bus, NAU7802_REG_CTRL2, (uint8_t)(0x07U << 4U),
			 (uint8_t)(NAU7802_SPS_80 << 4U));
	if (ret != 0) {
		return ret;
	}

	/* CLK_CHP bits per SparkFun begin() */
	ret = read_reg(bus, NAU7802_REG_ADC, &tmp);
	if (ret != 0) {
		return ret;
	}
	ret = write_reg(bus, NAU7802_REG_ADC, (uint8_t)(tmp | 0x30U));
	if (ret != 0) {
		return ret;
	}

	/* PGA 330pF cap enable */
	ret = modify_reg(bus, NAU7802_REG_PGA_PWR, BIT(7), BIT(7));
	if (ret != 0) {
		return ret;
	}

	/* Clear LDOMODE in PGA for better accuracy */
	ret = modify_reg(bus, NAU7802_REG_PGA, BIT(6), 0);
	if (ret != 0) {
		return ret;
	}

	k_msleep(250);

	/* calibrateAFE(INTERNAL): CTRL2 CALMOD=0, set CALS bit 2 */
	ret = modify_reg(bus, NAU7802_REG_CTRL2, (uint8_t)0x03U, 0);
	if (ret != 0) {
		return ret;
	}
	ret = modify_reg(bus, NAU7802_REG_CTRL2, BIT(2), BIT(2));
	if (ret != 0) {
		return ret;
	}

	for (int n = 0; n < 1000; n++) {
		ret = read_reg(bus, NAU7802_REG_CTRL2, &tmp);
		if (ret != 0) {
			return ret;
		}
		if ((tmp & BIT(2)) == 0U) {
			break;
		}
		k_msleep(1);
	}

	if ((tmp & BIT(3)) != 0U) {
		return -EIO; /* CAL_ERR */
	}

	return 0;
}

int nau7802_read_raw(const struct i2c_dt_spec *bus, int32_t *out_raw)
{
	uint8_t msb, mid, lsb;
	uint32_t uval;
	int ret;

	if (out_raw == NULL) {
		return -EINVAL;
	}

	/* Ensure a conversion is started (CS); wait until CR indicates data ready. */
	ret = modify_reg(bus, NAU7802_REG_PU_CTRL, PU_CTRL_CS, PU_CTRL_CS);
	if (ret != 0) {
		return ret;
	}

	for (int n = 0; n < 500; n++) {
		uint8_t pu;

		ret = read_reg(bus, NAU7802_REG_PU_CTRL, &pu);
		if (ret != 0) {
			return ret;
		}
		if ((pu & PU_CTRL_CR) != 0U) {
			break;
		}
		k_msleep(1);
	}

	ret = read_reg(bus, NAU7802_REG_ADCO_B2, &msb);
	if (ret != 0) {
		return ret;
	}
	ret = read_reg(bus, NAU7802_REG_ADCO_B2 + 1U, &mid);
	if (ret != 0) {
		return ret;
	}
	ret = read_reg(bus, NAU7802_REG_ADCO_B2 + 2U, &lsb);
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
