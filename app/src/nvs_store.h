/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Single shared NVS instance backed by the board "storage" partition. All
 * application persistent data (node id, scale calibration, LoRaWAN keys, ...)
 * lives here under unique 16-bit keys.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* NVS keys (do not renumber once deployed). */
#define NVS_KEY_NODE_ID		1U
#define NVS_KEY_CAL_OFFSET	2U	/* int32_t  raw counts at 0 g */
#define NVS_KEY_CAL_SLOPE_NUM	3U	/* int32_t  numerator   (raw - offset) */
#define NVS_KEY_CAL_SLOPE_DEN	4U	/* int32_t  denominator (grams)        */
#define NVS_KEY_LW_DEV_EUI	5U	/* 8 bytes  */
#define NVS_KEY_LW_JOIN_EUI	6U	/* 8 bytes  */
#define NVS_KEY_LW_APP_KEY	7U	/* 16 bytes */
#define NVS_KEY_LW_SUBBAND	8U	/* uint8_t US915 sub-band (0=all, 1..8) */
#define NVS_KEY_LW_DEV_NONCE	9U	/* uint16_t last DevNonce used for OTAA */

/** Mount the shared NVS instance. Safe to call multiple times. */
int nvs_store_init(void);

/** True once the underlying NVS has been mounted successfully. */
bool nvs_store_ready(void);

/**
 * Read up to @p len bytes for @p key into @p buf. Returns the number of bytes
 * read on success (>=0), -ENOENT if the key is unset, or another negative
 * errno on failure.
 */
ssize_t nvs_store_read(uint16_t key, void *buf, size_t len);

/**
 * Write @p len bytes for @p key. Returns 0 on success, negative errno on
 * failure (including when NVS is not yet mounted).
 */
int nvs_store_write(uint16_t key, const void *buf, size_t len);

/** Delete @p key. Returns 0 on success, negative errno on failure. */
int nvs_store_delete(uint16_t key);
