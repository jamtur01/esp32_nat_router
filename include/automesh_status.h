/* Shared AutoMesh status API.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include "sdkconfig.h"

#if CONFIG_REPEATER_MODE

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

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

/** Copy a consistent diagnostic snapshot. */
void automesh_get_status(automesh_status_t *status);

/** Return a stable display name for an AutoMesh state. */
const char *automesh_state_name(automesh_state_t state);

#ifdef __cplusplus
}
#endif

#endif
