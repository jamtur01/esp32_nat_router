#include "sdkconfig.h"

#if CONFIG_REPEATER_MODE

#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include "esp_console.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "argtable3/argtable3.h"
#include "automesh.h"
#include "fdb.h"
#include "dhcp_xid_map.h"
#include "repeater_config.h"
#include "cmd_repeater.h"
#include "wifi_config.h"

static struct {
    struct arg_str *sub;
    struct arg_end *end;
} s_repeater_args;

static struct {
    struct arg_str *action;
    struct arg_int *value;
    struct arg_end *end;
} s_automesh_args;

static void print_fdb(void) {
    fdb_snapshot_entry_t ents[REPEATER_FDB_SIZE];
    int n = fdb_snapshot(ents, REPEATER_FDB_SIZE);
    printf("FDB (%d entries):\n", n);
    printf("  %-15s  %-17s  %s\n", "IP", "MAC", "TTL(s)");
    for (int i = 0; i < n; i++) {
        uint8_t *ipb = (uint8_t *)&ents[i].ip;
        printf("  %3u.%3u.%3u.%3u  %02x:%02x:%02x:%02x:%02x:%02x  %" PRId32 "\n",
               ipb[0], ipb[1], ipb[2], ipb[3],
               ents[i].mac[0], ents[i].mac[1], ents[i].mac[2],
               ents[i].mac[3], ents[i].mac[4], ents[i].mac[5],
               ents[i].ttl_remaining);
    }
}

static void print_xid(void) {
    dhcp_xid_snapshot_entry_t ents[REPEATER_XID_MAP_SIZE];
    int n = dhcp_xid_map_snapshot(ents, REPEATER_XID_MAP_SIZE);
    printf("DHCP XID map (%d entries):\n", n);
    printf("  %-10s  %-17s  %s\n", "XID", "CHADDR", "TTL(s)");
    for (int i = 0; i < n; i++) {
        printf("  0x%08" PRIx32 "  %02x:%02x:%02x:%02x:%02x:%02x  %" PRId32 "\n",
               ents[i].xid,
               ents[i].chaddr[0], ents[i].chaddr[1], ents[i].chaddr[2],
               ents[i].chaddr[3], ents[i].chaddr[4], ents[i].chaddr[5],
               ents[i].ttl_remaining);
    }
}

static int repeater_cmd(int argc, char **argv) {
    int nerrors = arg_parse(argc, argv, (void **)&s_repeater_args);
    if (nerrors != 0) {
        arg_print_errors(stderr, s_repeater_args.end, argv[0]);
        return 1;
    }
    const char *sub = (s_repeater_args.sub->count > 0) ? s_repeater_args.sub->sval[0] : "show";
    if (strcmp(sub, "show") == 0) {
        printf("Mode: L2 bridge (CONFIG_REPEATER_MODE=y)\n");
        print_fdb();
        print_xid();
    } else if (strcmp(sub, "fdb") == 0) {
        print_fdb();
    } else if (strcmp(sub, "xid") == 0) {
        print_xid();
    } else if (strcmp(sub, "clear") == 0) {
        fdb_clear();
        printf("FDB cleared.\n");
    } else {
        printf("Usage: repeater [show|fdb|xid|clear]\n");
        return 1;
    }
    return 0;
}

static void print_automesh_status(void)
{
    automesh_status_t status;
    automesh_get_status(&status);
    printf("AutoMesh: %s\n", status.configured ? "enabled" : "disabled");
    printf("State: %s\n", automesh_state_name(status.state));
    printf("Weak-link threshold: -%u dBm\n", (unsigned)status.threshold_db);
    if (status.inactive_reason != NULL) {
        printf("Inactive reason: %s\n", status.inactive_reason);
    }
    if (status.node_level == 0) {
        return;
    }
    printf("Node level: %u\n", (unsigned)status.node_level);
    printf("Parent: " MACSTR " (level %u, %d dBm, channel %u)\n",
           MAC2STR(status.parent_bssid), (unsigned)status.parent_level,
           status.parent_rssi, (unsigned)status.parent_channel);
}

static int automesh_cmd(int argc, char **argv)
{
    int errors = arg_parse(argc, argv, (void **)&s_automesh_args);
    if (errors != 0) {
        arg_print_errors(stderr, s_automesh_args.end, argv[0]);
        return 1;
    }
    const char *action = s_automesh_args.action->count > 0
        ? s_automesh_args.action->sval[0]
        : "show";
    if (strcmp(action, "show") == 0) {
        print_automesh_status();
        return 0;
    }
    if (strcmp(action, "enable") == 0 || strcmp(action, "disable") == 0) {
        int enabled = strcmp(action, "enable") == 0;
        esp_err_t err = set_config_param_int("automesh", enabled);
        if (err != ESP_OK) {
            printf("Failed to save AutoMesh setting: %s\n", esp_err_to_name(err));
            return 1;
        }
        printf("AutoMesh %s; restart required.\n", enabled ? "enabled" : "disabled");
        return 0;
    }
    if (strcmp(action, "threshold") == 0) {
        int value = s_automesh_args.value->count == 0
            ? 0
            : s_automesh_args.value->ival[0];
        if (value < 1 || value > 127) {
            printf("Usage: automesh threshold <1-127>\n");
            return 1;
        }
        esp_err_t err = set_config_param_int("am_threshold", value);
        if (err != ESP_OK) {
            printf("Failed to save AutoMesh threshold: %s\n", esp_err_to_name(err));
            return 1;
        }
        printf("AutoMesh weak-link threshold set to -%d dBm; restart required.\n", value);
        return 0;
    }
    printf("Usage: automesh [show|enable|disable|threshold <1-127>]\n");
    return 1;
}

static void register_automesh_cli(void)
{
    s_automesh_args.action = arg_str0(NULL, NULL, "<action>",
                                      "show, enable, disable, or threshold");
    s_automesh_args.value = arg_int0(NULL, NULL, "<value>",
                                     "RSSI magnitude for threshold (1-127)");
    s_automesh_args.end = arg_end(2);
    const esp_console_cmd_t command = {
        .command = "automesh",
        .help = "Configure automatic repeater parent selection",
        .hint = NULL,
        .func = &automesh_cmd,
        .argtable = &s_automesh_args,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&command));
}

void register_repeater_cli(void) {
    s_repeater_args.sub = arg_str0(NULL, NULL, "<show|fdb|xid|clear>",
                                   "Subcommand (default: show)");
    s_repeater_args.end = arg_end(2);
    const esp_console_cmd_t cmd = {
        .command = "repeater",
        .help = "L2 repeater state: show|fdb|xid|clear",
        .hint = NULL,
        .func = &repeater_cmd,
        .argtable = &s_repeater_args,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
    register_automesh_cli();
}

#endif
