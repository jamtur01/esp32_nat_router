/* AutoMesh runtime and persisted configuration.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include "sdkconfig.h"

#if CONFIG_REPEATER_MODE

#include "automesh_core.h"
#include "automesh_status.h"
#include "esp_err.h"
#include "esp_wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUTOMESH_DEFAULT_THRESHOLD_DB 85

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

#ifdef __cplusplus
}
#endif

#endif
