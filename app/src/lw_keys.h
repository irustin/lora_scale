/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * NVS-backed LoRaWAN OTAA credentials.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LW_DEV_EUI_LEN	8
#define LW_JOIN_EUI_LEN	8
#define LW_APP_KEY_LEN	16

struct lw_keys {
	uint8_t dev_eui[LW_DEV_EUI_LEN];
	uint8_t join_eui[LW_JOIN_EUI_LEN];
	uint8_t app_key[LW_APP_KEY_LEN];
	uint8_t subband;	/* US915 sub-band 1..8, or 0 == all */
};

/** Load credentials from NVS (zeros if unset). */
int lw_keys_init(void);

/** True iff dev_eui and app_key are non-zero. */
bool lw_keys_have_credentials(void);

/** Read a snapshot of the current keys. */
void lw_keys_get(struct lw_keys *out);

/** Update DevEUI (8 bytes). Persists. */
int lw_keys_set_dev_eui(const uint8_t eui[LW_DEV_EUI_LEN]);

/** Update JoinEUI/AppEUI (8 bytes). Persists. */
int lw_keys_set_join_eui(const uint8_t eui[LW_JOIN_EUI_LEN]);

/** Update AppKey/NwkKey (16 bytes). Persists. */
int lw_keys_set_app_key(const uint8_t key[LW_APP_KEY_LEN]);

/** Update US915 sub-band (0 = all channels, 1..8 = sub-band). Persists. */
int lw_keys_set_subband(uint8_t subband);
