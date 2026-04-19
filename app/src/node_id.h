/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Persistent 32-bit node identity in the board "storage" flash partition (NVS).
 */

#pragma once

#include <stdint.h>

/** Mount NVS and load node id (default 0 if unset). */
int node_id_init(void);

uint32_t node_id_get(void);

/** Persist @p id and update the cached value. */
int node_id_set(uint32_t id);
