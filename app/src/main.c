/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Periodic NAU7802 load-cell samples on the board I2C bus (Heltec
 * HTIT-WB32LA_V3 / WiFi LoRa 32 V3: GPIO17 SDA, GPIO18 SCL), transmitted over
 * LoRa (SX1262). See:
 * https://resource.heltec.cn/download/WiFi_LoRa_32_V3/HTIT-WB32LA_V3(Rev1.1).pdf
 *
 * Adjust frequency, spreading factor, and regional band in lora_apply_config().
 */

#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/lora.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>

#include "nau7802.h"

LOG_MODULE_REGISTER(lora_scale, LOG_LEVEL_INF);

#define NAU7802_I2C_ADDR 0x2a

struct __packed scale_packet {
	uint8_t magic;
	uint8_t version;
	uint32_t seq_be;
	int32_t adc_raw_be;
};

static const struct i2c_dt_spec nau7802_bus = {
	.bus = DEVICE_DT_GET(DT_NODELABEL(i2c0)),
	.addr = NAU7802_I2C_ADDR,
};

static int lora_apply_config(const struct device *lora)
{
	struct lora_modem_config cfg = {
		/* Sub-GHz ISM — set to your regulatory plan (e.g. 868 MHz EU, 915 MHz US). */
		.frequency = 915000000,
		.bandwidth = BW_125_KHZ,
		.datarate = SF_7,
		.coding_rate = CR_4_5,
		.preamble_len = 8,
		.tx_power = 14,
		.tx = true,
		.iq_inverted = false,
		.public_network = false,
		.packet_crc_disable = false,
		.cad = {
			.mode = LORA_CAD_MODE_NONE,
			.symbol_num = LORA_CAD_SYMB_1,
			.detection_peak = 0,
			.detection_minimum = 0,
		},
	};

	return lora_config(lora, &cfg);
}

int main(void)
{
	const struct device *lora = DEVICE_DT_GET(DT_ALIAS(lora0));
	struct scale_packet pkt = {
		.magic = 0x53,
		.version = 1,
	};
	uint32_t seq = 0;
	int ret;

	if (!device_is_ready(nau7802_bus.bus)) {
		LOG_ERR("I2C bus not ready");
		return 0;
	}

	ret = nau7802_init(&nau7802_bus);
	if (ret != 0) {
		LOG_ERR("NAU7802 init failed: %d", ret);
		return 0;
	}

	if (!device_is_ready(lora)) {
		LOG_ERR("LoRa device not ready");
		return 0;
	}

	ret = lora_apply_config(lora);
	if (ret != 0) {
		LOG_ERR("LoRa config failed: %d", ret);
		return 0;
	}

	LOG_INF("HTIT-WB32LA_V3 (WiFi LoRa 32 V3): NAU7802 on I2C0 @ 0x%02x",
		NAU7802_I2C_ADDR);

	while (1) {
		int32_t raw;

		ret = nau7802_read_raw(&nau7802_bus, &raw);
		if (ret != 0) {
			LOG_WRN("NAU7802 read failed: %d", ret);
		} else {
			seq++;
			pkt.seq_be = sys_cpu_to_be32(seq);
			pkt.adc_raw_be = (int32_t)sys_cpu_to_be32((uint32_t)raw);

			ret = lora_send(lora, (uint8_t *)&pkt, sizeof(pkt));
			if (ret < 0) {
				LOG_WRN("LoRa send failed: %d", ret);
			} else {
				LOG_INF("seq=%u raw=%d", (unsigned int)seq, raw);
			}
		}

		k_sleep(K_SECONDS(5));
	}

	return 0;
}
