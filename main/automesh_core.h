/* Pure AutoMesh BSSID and parent-selection logic.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUTOMESH_BSSID_PREFIX_0 0x24
#define AUTOMESH_BSSID_PREFIX_1 0x24
#define AUTOMESH_MAX_LEVEL 254

typedef enum {
    AUTOMESH_BAND_ANY = 0,
    AUTOMESH_BAND_2G,
    AUTOMESH_BAND_5G,
} automesh_band_t;

typedef struct {
    uint8_t bssid[6];
    int8_t rssi;
    uint8_t channel;
} automesh_candidate_t;

typedef struct {
    size_t candidate_index;
    uint8_t parent_level;
    uint8_t path_score;
    uint8_t node_level;
} automesh_parent_t;

/** Decode the level advertised in an AutoMesh BSSID. */
bool automesh_decode_level(const uint8_t bssid[6], uint8_t *level);

/** Build an AutoMesh AP BSSID from a level and stable three-byte node ID. */
bool automesh_encode_bssid(uint8_t level, const uint8_t node_id[3], uint8_t bssid[6]);

/** Select the lowest-cost parent, breaking equal-cost ties by RSSI. */
bool automesh_select_parent(const automesh_candidate_t *candidates,
                            size_t candidate_count,
                            uint8_t weak_threshold_db,
                            automesh_band_t band,
                            automesh_parent_t *parent);

#ifdef __cplusplus
}
#endif
