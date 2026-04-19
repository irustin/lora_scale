/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "node_id.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>

#include "nvs_store.h"

static uint32_t cached_id;
static struct k_mutex lock;
static bool ready;

int node_id_init(void)
{
	uint32_t v = 0U;
	ssize_t rc;

	k_mutex_init(&lock);

	rc = nvs_store_init();
	if (rc != 0) {
		return (int)rc;
	}

	rc = nvs_store_read(NVS_KEY_NODE_ID, &v, sizeof(v));
	if (rc == (ssize_t)sizeof(v)) {
		cached_id = v;
	} else {
		cached_id = 0U;
	}

	ready = true;
	return 0;
}

uint32_t node_id_get(void)
{
	uint32_t v;

	k_mutex_lock(&lock, K_FOREVER);
	v = cached_id;
	k_mutex_unlock(&lock);
	return v;
}

int node_id_set(uint32_t id)
{
	int rc;

	if (!ready) {
		return -ENODEV;
	}

	k_mutex_lock(&lock, K_FOREVER);
	rc = nvs_store_write(NVS_KEY_NODE_ID, &id, sizeof(id));
	if (rc == 0) {
		cached_id = id;
	}
	k_mutex_unlock(&lock);
	return rc;
}
