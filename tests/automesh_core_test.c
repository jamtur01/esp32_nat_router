#include "automesh_core.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static automesh_candidate_t candidate(const uint8_t bssid[6], int8_t rssi, uint8_t channel)
{
    automesh_candidate_t value = {
        .rssi = rssi,
        .channel = channel,
    };
    memcpy(value.bssid, bssid, sizeof(value.bssid));
    return value;
}

static void test_bssid_encoding(void)
{
    const uint8_t node_id[3] = {0xaa, 0xbb, 0xcc};
    uint8_t bssid[6] = {0};
    uint8_t level = 0;

    assert(automesh_encode_bssid(7, node_id, bssid));
    assert(memcmp(bssid, (uint8_t[]){0x24, 0x24, 0x07, 0xaa, 0xbb, 0xcc}, 6) == 0);
    assert(automesh_decode_level(bssid, &level));
    assert(level == 7);
    assert(!automesh_encode_bssid(0, node_id, bssid));
    assert(!automesh_encode_bssid(255, node_id, bssid));
    assert(!automesh_encode_bssid(1, NULL, bssid));
    assert(!automesh_decode_level((uint8_t[]){0x10, 0x24, 1, 0, 0, 0}, &level));
    assert(!automesh_decode_level(bssid, NULL));
}

static void test_shortest_path_wins(void)
{
    const uint8_t root[6] = {0x10, 0, 0, 0, 0, 1};
    const uint8_t node[6] = {0x24, 0x24, 1, 0, 0, 2};
    automesh_candidate_t candidates[] = {
        candidate(root, -70, 6),
        candidate(node, -40, 6),
    };
    automesh_parent_t parent = {0};

    assert(automesh_select_parent(candidates, 2, 85, AUTOMESH_BAND_ANY, &parent));
    assert(parent.candidate_index == 0);
    assert(parent.parent_level == 0);
    assert(parent.node_level == 1);
}

static void test_weak_link_penalty_and_rssi_tie_break(void)
{
    const uint8_t weak_root[6] = {0x10, 0, 0, 0, 0, 1};
    const uint8_t node[6] = {0x24, 0x24, 1, 0, 0, 2};
    automesh_candidate_t candidates[] = {
        candidate(weak_root, -90, 6),
        candidate(node, -55, 6),
    };
    automesh_parent_t parent = {0};

    assert(automesh_select_parent(candidates, 2, 85, AUTOMESH_BAND_ANY, &parent));
    assert(parent.candidate_index == 1);
    assert(parent.path_score == 1);
    assert(parent.node_level == 2);
}

static void test_reference_threshold_example(void)
{
    const uint8_t weak_level_one[6] = {0x24, 0x24, 1, 0, 0, 1};
    const uint8_t strong_level_two[6] = {0x24, 0x24, 2, 0, 0, 2};
    automesh_candidate_t candidates[] = {
        candidate(weak_level_one, -88, 6),
        candidate(strong_level_two, -60, 6),
    };
    automesh_parent_t parent = {0};

    assert(automesh_select_parent(candidates, 2, 85, AUTOMESH_BAND_ANY, &parent));
    assert(parent.candidate_index == 1);
    assert(parent.path_score == 2);
    assert(parent.node_level == 3);
}

static void test_threshold_boundary(void)
{
    const uint8_t root[6] = {0x10, 0, 0, 0, 0, 1};
    const uint8_t node[6] = {0x24, 0x24, 1, 0, 0, 2};
    automesh_candidate_t candidates[] = {
        candidate(root, -85, 6),
        candidate(node, -40, 6),
    };
    automesh_parent_t parent = {0};

    assert(automesh_select_parent(candidates, 2, 85, AUTOMESH_BAND_ANY, &parent));
    assert(parent.candidate_index == 0);
    candidates[0].rssi = -86;
    assert(automesh_select_parent(candidates, 2, 85, AUTOMESH_BAND_ANY, &parent));
    assert(parent.candidate_index == 1);
}

static void test_band_preference_and_fallback(void)
{
    const uint8_t root_2g[6] = {0x10, 0, 0, 0, 0, 1};
    const uint8_t node_5g[6] = {0x24, 0x24, 2, 0, 0, 2};
    automesh_candidate_t candidates[] = {
        candidate(root_2g, -30, 6),
        candidate(node_5g, -70, 36),
    };
    automesh_parent_t parent = {0};

    assert(automesh_select_parent(candidates, 2, 85, AUTOMESH_BAND_5G, &parent));
    assert(parent.candidate_index == 1);

    assert(automesh_select_parent(candidates, 1, 85, AUTOMESH_BAND_5G, &parent));
    assert(parent.candidate_index == 0);
}

static void test_invalid_candidates(void)
{
    const uint8_t invalid_level[6] = {0x24, 0x24, 0, 0, 0, 1};
    const uint8_t maximum_level[6] = {0x24, 0x24, 254, 0, 0, 2};
    automesh_candidate_t candidates[] = {
        candidate(invalid_level, -20, 6),
        candidate(maximum_level, -20, 6),
    };
    automesh_parent_t parent = {0};

    assert(!automesh_select_parent(candidates, 2, 85, AUTOMESH_BAND_ANY, &parent));
    assert(!automesh_select_parent(NULL, 0, 85, AUTOMESH_BAND_ANY, &parent));
    assert(!automesh_select_parent(candidates, 2, 0, AUTOMESH_BAND_ANY, &parent));
    assert(!automesh_select_parent(candidates, 2, 128, AUTOMESH_BAND_ANY, &parent));
    assert(!automesh_select_parent(candidates, 2, 85, AUTOMESH_BAND_ANY, NULL));
}

int main(void)
{
    test_bssid_encoding();
    test_shortest_path_wins();
    test_weak_link_penalty_and_rssi_tie_break();
    test_reference_threshold_example();
    test_threshold_boundary();
    test_band_preference_and_fallback();
    test_invalid_candidates();
    puts("automesh_core_test: PASS");
    return 0;
}
