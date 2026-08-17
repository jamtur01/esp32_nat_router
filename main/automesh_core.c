/* Pure AutoMesh BSSID and parent-selection logic.
 *
 * SPDX-License-Identifier: MIT
 */
#include "automesh_core.h"

#include <string.h>

typedef struct {
    bool valid;
    uint8_t parent_level;
    uint8_t path_score;
} evaluated_candidate_t;

bool automesh_decode_level(const uint8_t bssid[6], uint8_t *level)
{
    if (bssid == NULL || level == NULL) {
        return false;
    }
    if (bssid[0] != AUTOMESH_BSSID_PREFIX_0 || bssid[1] != AUTOMESH_BSSID_PREFIX_1) {
        return false;
    }
    *level = bssid[2];
    return true;
}

bool automesh_encode_bssid(uint8_t level, const uint8_t node_id[3], uint8_t bssid[6])
{
    if (level == 0 || level > AUTOMESH_MAX_LEVEL || node_id == NULL || bssid == NULL) {
        return false;
    }
    bssid[0] = AUTOMESH_BSSID_PREFIX_0;
    bssid[1] = AUTOMESH_BSSID_PREFIX_1;
    bssid[2] = level;
    memcpy(&bssid[3], node_id, 3);
    return true;
}

static bool candidate_matches_band(const automesh_candidate_t *candidate,
                                   automesh_band_t band)
{
    if (band == AUTOMESH_BAND_ANY) {
        return true;
    }
    bool is_5g = candidate->channel > 14;
    return band == AUTOMESH_BAND_5G ? is_5g : !is_5g;
}

static evaluated_candidate_t evaluate_candidate(const automesh_candidate_t *candidate,
                                                uint8_t weak_threshold_db)
{
    evaluated_candidate_t evaluated = {0};
    uint8_t level = 0;
    bool is_mesh_node = automesh_decode_level(candidate->bssid, &level);
    if (is_mesh_node && (level == 0 || level >= AUTOMESH_MAX_LEVEL)) {
        return evaluated;
    }

    uint16_t score = is_mesh_node ? level : 0;
    if ((int16_t)candidate->rssi < -(int16_t)weak_threshold_db) {
        score++;
    }
    if (score >= AUTOMESH_MAX_LEVEL) {
        return evaluated;
    }

    evaluated.valid = true;
    evaluated.parent_level = is_mesh_node ? level : 0;
    evaluated.path_score = (uint8_t)score;
    return evaluated;
}

static bool has_eligible_preferred_candidate(const automesh_candidate_t *candidates,
                                             size_t candidate_count,
                                             uint8_t weak_threshold_db,
                                             automesh_band_t band)
{
    if (band == AUTOMESH_BAND_ANY) {
        return false;
    }
    for (size_t i = 0; i < candidate_count; i++) {
        evaluated_candidate_t evaluated = evaluate_candidate(&candidates[i], weak_threshold_db);
        if (evaluated.valid && candidate_matches_band(&candidates[i], band)) {
            return true;
        }
    }
    return false;
}

static bool candidate_is_better(const automesh_candidate_t *candidate,
                                const evaluated_candidate_t *evaluated,
                                const automesh_candidate_t *best,
                                const automesh_parent_t *parent)
{
    if (best == NULL) {
        return true;
    }
    if (evaluated->path_score != parent->path_score) {
        return evaluated->path_score < parent->path_score;
    }
    return candidate->rssi > best->rssi;
}

bool automesh_select_parent(const automesh_candidate_t *candidates,
                            size_t candidate_count,
                            uint8_t weak_threshold_db,
                            automesh_band_t band,
                            automesh_parent_t *parent)
{
    if (candidates == NULL || candidate_count == 0 || parent == NULL ||
        weak_threshold_db == 0 || weak_threshold_db > 127) {
        return false;
    }

    bool require_preferred = has_eligible_preferred_candidate(
        candidates, candidate_count, weak_threshold_db, band);
    const automesh_candidate_t *best = NULL;

    for (size_t i = 0; i < candidate_count; i++) {
        if (require_preferred && !candidate_matches_band(&candidates[i], band)) {
            continue;
        }
        evaluated_candidate_t evaluated = evaluate_candidate(&candidates[i], weak_threshold_db);
        if (!evaluated.valid || !candidate_is_better(&candidates[i], &evaluated, best, parent)) {
            continue;
        }
        best = &candidates[i];
        parent->candidate_index = i;
        parent->parent_level = evaluated.parent_level;
        parent->path_score = evaluated.path_score;
        parent->node_level = evaluated.path_score + 1;
    }
    return best != NULL;
}
