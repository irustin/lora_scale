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

/**
 * Return the next OTAA DevNonce to use, and persist it to NVS.
 *
 * LoRaWAN 1.0.4+ / 1.1 (what ChirpStack advertises by default) require
 * DevNonce to be monotonically increasing across all join attempts for the
 * lifetime of the device. We keep the last-issued value in NVS so the
 * counter survives reboots and resume-from-deep-sleep.
 *
 * Wraps from 0xFFFF back to 1 (0 is reserved in some server
 * implementations). Returns 0 on success, negative errno on failure.
 * On success @p out contains the nonce to pass to lorawan_join().
 */
int lw_keys_next_dev_nonce(uint16_t *out);

/**
 * Read the last DevNonce used (0 if never used / freshly provisioned).
 * Does not advance the counter.
 */
uint16_t lw_keys_peek_dev_nonce(void);

/** Reset the DevNonce counter back to 0. Use after "Flush OTAA device nonces"
 * on the network server, or when moving the device to a new server. */
int lw_keys_reset_dev_nonce(void);
