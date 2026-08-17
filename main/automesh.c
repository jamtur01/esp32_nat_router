/* ESP32 AutoMesh parent discovery and WiFi lifecycle.
 *
 * SPDX-License-Identifier: MIT
 */
#include "automesh.h"

#if CONFIG_REPEATER_MODE

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi_config.h"

#define AUTOMESH_SCAN_RETRY_MS 5000
#define AUTOMESH_TASK_STACK_SIZE 5120
#define AUTOMESH_TASK_PRIORITY 4

static const char *TAG = "AutoMesh";

static portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_configured;
static bool s_active;
static uint8_t s_threshold_db = AUTOMESH_DEFAULT_THRESHOLD_DB;
static automesh_state_t s_state = AUTOMESH_STATE_DISABLED;
static const char *s_inactive_reason = "disabled";
static wifi_config_t s_sta_config;
static wifi_config_t s_ap_config;
static uint8_t s_node_id[3];
static automesh_band_t s_band = AUTOMESH_BAND_ANY;
static automesh_status_t s_parent_status;

static void set_state(automesh_state_t state)
{
    taskENTER_CRITICAL(&s_state_lock);
    s_state = state;
    taskEXIT_CRITICAL(&s_state_lock);
}

static automesh_state_t get_state(void)
{
    taskENTER_CRITICAL(&s_state_lock);
    automesh_state_t state = s_state;
    taskEXIT_CRITICAL(&s_state_lock);
    return state;
}

void automesh_load_config(void)
{
    int enabled = 0;
    int threshold = AUTOMESH_DEFAULT_THRESHOLD_DB;
    get_config_param_int("automesh", &enabled);
    get_config_param_int("am_threshold", &threshold);

    s_configured = enabled != 0;
    s_active = false;
    if (threshold > 0 && threshold <= 127) {
        s_threshold_db = (uint8_t)threshold;
    }
    s_state = s_configured ? AUTOMESH_STATE_INACTIVE : AUTOMESH_STATE_DISABLED;
    s_inactive_reason = s_configured ? "not prepared" : "disabled";
}

bool automesh_prepare(const char *ssid,
                      const char *enterprise_username,
                      const char *static_ip)
{
    s_active = false;
    if (!s_configured) {
        return false;
    }
    if (ssid == NULL || ssid[0] == '\0') {
        s_inactive_reason = "upstream SSID is not configured";
    } else if (enterprise_username != NULL && enterprise_username[0] != '\0') {
        s_inactive_reason = "WPA-Enterprise is not supported in AutoMesh";
    } else if (static_ip != NULL && static_ip[0] != '\0') {
        s_inactive_reason = "AutoMesh requires upstream DHCP";
    } else {
        s_active = true;
        s_inactive_reason = NULL;
        set_state(AUTOMESH_STATE_NEEDS_SCAN);
        ESP_LOGI(TAG, "enabled for SSID '%s', weak-link threshold -%u dBm",
                 ssid, (unsigned)s_threshold_db);
        return true;
    }

    set_state(AUTOMESH_STATE_INACTIVE);
    ESP_LOGE(TAG, "configured but inactive: %s", s_inactive_reason);
    return false;
}

void automesh_runtime_init(const wifi_config_t *sta_config,
                           const wifi_config_t *ap_config,
                           const uint8_t sta_mac[6],
                           automesh_band_t band)
{
    if (!s_active || sta_config == NULL || ap_config == NULL || sta_mac == NULL) {
        return;
    }
    memcpy(&s_sta_config, sta_config, sizeof(s_sta_config));
    memcpy(&s_ap_config, ap_config, sizeof(s_ap_config));
    memcpy(s_node_id, &sta_mac[3], sizeof(s_node_id));
    s_band = band;
}

static void clear_parent_status(void)
{
    taskENTER_CRITICAL(&s_state_lock);
    memset(&s_parent_status, 0, sizeof(s_parent_status));
    taskEXIT_CRITICAL(&s_state_lock);
}

static void update_parent_status(const wifi_ap_record_t *record,
                                 const automesh_parent_t *parent)
{
    taskENTER_CRITICAL(&s_state_lock);
    s_parent_status.node_level = parent->node_level;
    s_parent_status.parent_level = parent->parent_level;
    memcpy(s_parent_status.parent_bssid, record->bssid, 6);
    s_parent_status.parent_rssi = record->rssi;
    s_parent_status.parent_channel = record->primary;
    taskEXIT_CRITICAL(&s_state_lock);
}

static bool scan_for_parent(wifi_ap_record_t *selected, automesh_parent_t *parent)
{
    wifi_scan_config_t scan_config = {
        .ssid = s_sta_config.sta.ssid,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = true,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
    };
    wifi_scan_active = true;
    esp_err_t err = esp_wifi_scan_start(&scan_config, true);
    wifi_scan_active = false;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "parent scan failed: %s", esp_err_to_name(err));
        return false;
    }

    uint16_t count = 0;
    if (esp_wifi_scan_get_ap_num(&count) != ESP_OK || count == 0) {
        esp_wifi_clear_ap_list();
        return false;
    }

    wifi_ap_record_t *records = calloc(count, sizeof(*records));
    automesh_candidate_t *candidates = calloc(count, sizeof(*candidates));
    if (records == NULL || candidates == NULL) {
        free(records);
        free(candidates);
        esp_wifi_clear_ap_list();
        ESP_LOGE(TAG, "cannot allocate %u parent scan records", (unsigned)count);
        return false;
    }

    err = esp_wifi_scan_get_ap_records(&count, records);
    if (err == ESP_OK) {
        for (uint16_t i = 0; i < count; i++) {
            memcpy(candidates[i].bssid, records[i].bssid, 6);
            candidates[i].rssi = records[i].rssi;
            candidates[i].channel = records[i].primary;
        }
    }
    bool found = err == ESP_OK && automesh_select_parent(
        candidates, count, s_threshold_db, s_band, parent);
    if (found) {
        memcpy(selected, &records[parent->candidate_index], sizeof(*selected));
    }
    free(candidates);
    free(records);
    return found;
}

static esp_err_t restart_in_scan_mode(void)
{
    esp_err_t err = esp_wifi_stop();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_STARTED) {
        return err;
    }
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_config(WIFI_IF_STA, &s_sta_config);
    if (err != ESP_OK) {
        return err;
    }
    return esp_wifi_start();
}

static esp_err_t activate_parent(const wifi_ap_record_t *record,
                                 const automesh_parent_t *parent)
{
    wifi_config_t sta_config = s_sta_config;
    wifi_config_t ap_config = s_ap_config;
    uint8_t ap_bssid[6];
    if (!automesh_encode_bssid(parent->node_level, s_node_id, ap_bssid)) {
        return ESP_ERR_INVALID_ARG;
    }

    memcpy(sta_config.sta.bssid, record->bssid, 6);
    sta_config.sta.bssid_set = true;
    sta_config.sta.channel = record->primary;
    ap_config.ap.channel = record->primary;

    esp_err_t err = esp_wifi_stop();
    if (err == ESP_OK) err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_STA, &sta_config);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &ap_config);
    if (err == ESP_OK) err = esp_wifi_set_mac(WIFI_IF_AP, ap_bssid);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot configure selected parent: %s", esp_err_to_name(err));
        return err;
    }

    update_parent_status(record, parent);
    set_state(AUTOMESH_STATE_CONNECTING);
    ESP_LOGI(TAG,
             "selected parent " MACSTR " level %u, RSSI %d dBm, channel %u; node level %u",
             MAC2STR(record->bssid), (unsigned)parent->parent_level, record->rssi,
             (unsigned)record->primary, (unsigned)parent->node_level);
    return esp_wifi_start();
}

static void automesh_scan_task(void *argument)
{
    (void)argument;

    while (get_state() == AUTOMESH_STATE_SCANNING) {
        esp_err_t err = restart_in_scan_mode();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "cannot enter scan mode: %s", esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(AUTOMESH_SCAN_RETRY_MS));
            continue;
        }
        wifi_ap_record_t selected = {0};
        automesh_parent_t parent = {0};
        if (!scan_for_parent(&selected, &parent)) {
            ESP_LOGW(TAG, "no eligible parent for '%s'; retrying", s_sta_config.sta.ssid);
            vTaskDelay(pdMS_TO_TICKS(AUTOMESH_SCAN_RETRY_MS));
            continue;
        }
        err = activate_parent(&selected, &parent);
        if (err == ESP_OK) {
            vTaskDelete(NULL);
            return;
        }
        clear_parent_status();
        set_state(AUTOMESH_STATE_SCANNING);
        vTaskDelay(pdMS_TO_TICKS(AUTOMESH_SCAN_RETRY_MS));
    }
    vTaskDelete(NULL);
}

static bool start_parent_scan(void)
{
    taskENTER_CRITICAL(&s_state_lock);
    if (s_state != AUTOMESH_STATE_NEEDS_SCAN) {
        taskEXIT_CRITICAL(&s_state_lock);
        return false;
    }
    s_state = AUTOMESH_STATE_SCANNING;
    taskEXIT_CRITICAL(&s_state_lock);

    BaseType_t created = xTaskCreate(automesh_scan_task, "automesh_scan",
                                     AUTOMESH_TASK_STACK_SIZE, NULL,
                                     AUTOMESH_TASK_PRIORITY, NULL);
    if (created != pdPASS) {
        taskENTER_CRITICAL(&s_state_lock);
        s_active = false;
        s_inactive_reason = "cannot create parent scan task";
        s_state = AUTOMESH_STATE_INACTIVE;
        taskEXIT_CRITICAL(&s_state_lock);
        ESP_LOGE(TAG, "cannot create parent scan task");
        return false;
    }
    return true;
}

bool automesh_connect(void)
{
    if (!s_active) {
        return false;
    }
    automesh_state_t state = get_state();
    if (state == AUTOMESH_STATE_NEEDS_SCAN) {
        return start_parent_scan();
    } else if (state == AUTOMESH_STATE_CONNECTING || state == AUTOMESH_STATE_OPERATIONAL) {
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "parent connection attempt failed: %s", esp_err_to_name(err));
        }
    }
    return true;
}

bool automesh_handle_disconnected(void)
{
    if (!s_active) {
        return true;
    }
    automesh_state_t state = get_state();
    if (state == AUTOMESH_STATE_SCANNING || state == AUTOMESH_STATE_NEEDS_SCAN) {
        return false;
    }

    ESP_LOGW(TAG, "parent connection lost; disabling AP and selecting a new parent");
    clear_parent_status();
    set_state(AUTOMESH_STATE_NEEDS_SCAN);
    return !start_parent_scan();
}

void automesh_handle_got_ip(void)
{
    if (!s_active) {
        return;
    }
    taskENTER_CRITICAL(&s_state_lock);
    if (s_state != AUTOMESH_STATE_CONNECTING) {
        taskEXIT_CRITICAL(&s_state_lock);
        return;
    }
    s_state = AUTOMESH_STATE_OPERATIONAL;
    uint8_t node_level = s_parent_status.node_level;
    taskEXIT_CRITICAL(&s_state_lock);
    ESP_LOGI(TAG, "node level %u is operational", (unsigned)node_level);
}

bool automesh_is_active(void)
{
    return s_active;
}

void automesh_get_status(automesh_status_t *status)
{
    if (status == NULL) {
        return;
    }
    taskENTER_CRITICAL(&s_state_lock);
    memcpy(status, &s_parent_status, sizeof(*status));
    status->configured = s_configured;
    status->active = s_active;
    status->state = s_state;
    status->threshold_db = s_threshold_db;
    status->inactive_reason = s_inactive_reason;
    taskEXIT_CRITICAL(&s_state_lock);
}

const char *automesh_state_name(automesh_state_t state)
{
    switch (state) {
        case AUTOMESH_STATE_DISABLED: return "disabled";
        case AUTOMESH_STATE_INACTIVE: return "inactive";
        case AUTOMESH_STATE_NEEDS_SCAN: return "waiting to scan";
        case AUTOMESH_STATE_SCANNING: return "scanning";
        case AUTOMESH_STATE_CONNECTING: return "connecting";
        case AUTOMESH_STATE_OPERATIONAL: return "operational";
        default: return "unknown";
    }
}

#endif
