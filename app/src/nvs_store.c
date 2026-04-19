/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "nvs_store.h"

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/kernel.h>
#include <zephyr/kvss/nvs.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>

LOG_MODULE_REGISTER(nvs_store, LOG_LEVEL_INF);

#define NVS_PARTITION		storage_partition
#define NVS_PARTITION_DEVICE	PARTITION_DEVICE(NVS_PARTITION)
#define NVS_PARTITION_OFFSET	PARTITION_OFFSET(NVS_PARTITION)

static struct nvs_fs g_fs;
static struct k_mutex g_lock;
static bool g_ready;

int nvs_store_init(void)
{
	const struct device *flash;
	struct flash_pages_info info;
	int rc;

	if (g_ready) {
		return 0;
	}

	k_mutex_init(&g_lock);

	flash = NVS_PARTITION_DEVICE;
	if (!device_is_ready(flash)) {
		LOG_ERR("storage flash device not ready");
		return -ENODEV;
	}

	g_fs.flash_device = flash;
	g_fs.offset = NVS_PARTITION_OFFSET;

	rc = flash_get_page_info_by_offs(g_fs.flash_device, g_fs.offset, &info);
	if (rc != 0) {
		LOG_ERR("flash_get_page_info_by_offs: %d", rc);
		return rc;
	}

	g_fs.sector_size = info.size;
	g_fs.sector_count = 4U;

	rc = nvs_mount(&g_fs);
	if (rc != 0) {
		LOG_ERR("nvs_mount: %d", rc);
		return rc;
	}

	g_ready = true;
	LOG_INF("NVS mounted: %u sectors of %u bytes",
		(unsigned int)g_fs.sector_count, (unsigned int)g_fs.sector_size);
	return 0;
}

bool nvs_store_ready(void)
{
	return g_ready;
}

ssize_t nvs_store_read(uint16_t key, void *buf, size_t len)
{
	ssize_t rc;

	if (!g_ready) {
		return -ENODEV;
	}

	k_mutex_lock(&g_lock, K_FOREVER);
	rc = nvs_read(&g_fs, key, buf, len);
	k_mutex_unlock(&g_lock);
	return rc;
}

int nvs_store_write(uint16_t key, const void *buf, size_t len)
{
	ssize_t rc;

	if (!g_ready) {
		return -ENODEV;
	}

	k_mutex_lock(&g_lock, K_FOREVER);
	rc = nvs_write(&g_fs, key, buf, len);
	k_mutex_unlock(&g_lock);
	return (rc < 0) ? (int)rc : 0;
}

int nvs_store_delete(uint16_t key)
{
	int rc;

	if (!g_ready) {
		return -ENODEV;
	}

	k_mutex_lock(&g_lock, K_FOREVER);
	rc = nvs_delete(&g_fs, key);
	k_mutex_unlock(&g_lock);
	return rc;
}
