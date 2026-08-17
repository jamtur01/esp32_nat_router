/* AutoMesh runtime and persisted configuration.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include "sdkconfig.h"

#if CONFIG_REPEATER_MODE

#include <stdbool.h>
#include <stdint.h>

#include "automesh_core.h"
#include "esp_err.h"
#include "esp_wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUTOMESH_DEFAULT_THRESHOLD_DB 85

typedef enum {
    AUTOMESH_STATE_DISABLED = 0,
    AUTOMESH_STATE_INACTIVE,
    AUTOMESH_STATE_NEEDS_SCAN,
    AUTOMESH_STATE_SCANNING,
    AUTOMESH_STATE_CONNECTING,
    AUTOMESH_STATE_OPERATIONAL,
} automesh_state_t;

typedef struct {
    bool configured;
    bool active;
    automesh_state_t state;
    uint8_t threshold_db;
    uint8_t node_level;
    uint8_t parent_level;
    uint8_t parent_bssid[6];
    int8_t parent_rssi;
    uint8_t parent_channel;
    const char *inactive_reason;
} automesh_status_t;

/** Load the persisted AutoMesh enable flag and RSSI threshold. */
void automesh_load_config(void);

/** Validate the loaded configuration and decide whether AutoMesh can run. */
bool automesh_prepare(const char *ssid,
                      const char *enterprise_username,
                      const char *static_ip);

/** Copy the WiFi configurations needed when a parent is selected. */
void automesh_runtime_init(const wifi_config_t *sta_config,
                           const wifi_config_t *ap_config,
                           const uint8_t sta_mac[6],
                           automesh_band_t band);

/** Start a parent scan or connect to the selected parent. */
bool automesh_connect(void);

/** Reconfigure after uplink loss; return true only when normal backoff should run. */
bool automesh_handle_disconnected(void);

/** Mark the selected parent operational after DHCP succeeds. */
void automesh_handle_got_ip(void);

/** Return whether AutoMesh is active for this boot. */
bool automesh_is_active(void);

/** Copy a consistent diagnostic snapshot. */
void automesh_get_status(automesh_status_t *status);

/** Return a stable display name for an AutoMesh state. */
const char *automesh_state_name(automesh_state_t state);

#ifdef __cplusplus
}
#endif

#endif
