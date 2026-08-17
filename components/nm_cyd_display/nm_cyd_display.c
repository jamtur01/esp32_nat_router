#include "nm_cyd_display.h"

#if defined(CONFIG_NM_CYD_C5_DISPLAY)

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#if CONFIG_REPEATER_MODE
#include "automesh_status.h"
#endif
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "font5x7.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/ip4_addr.h"
#include "router_config.h"
#include "wifi_config.h"

#define LCD_HOST SPI2_HOST
#define LCD_WIDTH 320
#define LCD_HEIGHT 240
#define LCD_TRANSFER_ROWS 4
#define LCD_TRANSFER_PIXELS (LCD_WIDTH * LCD_TRANSFER_ROWS)

#define PIN_LCD_SCLK 6
#define PIN_LCD_MISO 2
#define PIN_LCD_MOSI 7
#define PIN_LCD_CS 23
#define PIN_LCD_DC 24
#define PIN_LCD_RESET -1
#define PIN_LCD_BACKLIGHT 25
#define PIN_TOUCH_CS 1
#define PIN_SD_CS 10

#define COLOR_BACKGROUND 0x0861
#define COLOR_PANEL 0x10C3
#define COLOR_BORDER 0x2965
#define COLOR_PRIMARY 0x2EFB
#define COLOR_TEXT 0xFFFF
#define COLOR_MUTED 0xA534
#define COLOR_GOOD 0x47E8
#define COLOR_BAD 0xF986

typedef struct {
    uint16_t foreground;
    uint16_t background;
    uint8_t scale;
} text_style_t;

static const char *TAG = "nm_cyd_display";
static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_panel_io;
static SemaphoreHandle_t s_transfer_done;
static uint16_t *s_transfer_buffer;
static bool s_spi_initialized;

static bool color_transfer_done(
    esp_lcd_panel_io_handle_t panel_io,
    esp_lcd_panel_io_event_data_t *event_data,
    void *user_context)
{
    (void)panel_io;
    (void)event_data;
    (void)user_context;

    BaseType_t task_woken = pdFALSE;
    xSemaphoreGiveFromISR(s_transfer_done, &task_woken);
    return task_woken == pdTRUE;
}

static esp_err_t draw_buffer(int x, int y, int width, int height)
{
    (void)xSemaphoreTake(s_transfer_done, 0);

    esp_err_t error = esp_lcd_panel_draw_bitmap(
        s_panel, x, y, x + width, y + height, s_transfer_buffer);
    if (error != ESP_OK) {
        return error;
    }

    if (xSemaphoreTake(s_transfer_done, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

static esp_err_t draw_rectangle(int x, int y, int width, int height, uint16_t color)
{
    int rows_remaining = height;
    int draw_y = y;

    while (rows_remaining > 0) {
        int rows = rows_remaining < LCD_TRANSFER_ROWS
            ? rows_remaining
            : LCD_TRANSFER_ROWS;
        size_t pixel_count = (size_t)width * (size_t)rows;
        for (size_t index = 0; index < pixel_count; index++) {
            s_transfer_buffer[index] = color;
        }

        esp_err_t error = draw_buffer(x, draw_y, width, rows);
        if (error != ESP_OK) {
            return error;
        }
        draw_y += rows;
        rows_remaining -= rows;
    }
    return ESP_OK;
}

static esp_err_t draw_glyph(int x, int y, char character, text_style_t style)
{
    if (character < 0x20 || character > 0x7E) {
        character = '?';
    }

    const int width = 6 * style.scale;
    const int height = 8 * style.scale;
    const uint8_t *glyph = &font5x7[(character - 0x20) * 5];

    for (int pixel_y = 0; pixel_y < height; pixel_y++) {
        int glyph_y = pixel_y / style.scale;
        for (int pixel_x = 0; pixel_x < width; pixel_x++) {
            int glyph_x = pixel_x / style.scale;
            bool set = glyph_x < 5 && glyph_y < 7
                && (glyph[glyph_x] & (1U << glyph_y)) != 0;
            s_transfer_buffer[pixel_y * width + pixel_x] = set
                ? style.foreground
                : style.background;
        }
    }
    return draw_buffer(x, y, width, height);
}

static esp_err_t draw_text(int x, int y, const char *text, text_style_t style)
{
    int cursor_x = x;
    int advance = 6 * style.scale;

    for (size_t index = 0; text[index] != '\0'; index++) {
        if (cursor_x + advance > LCD_WIDTH) {
            break;
        }
        esp_err_t error = draw_glyph(cursor_x, y, text[index], style);
        if (error != ESP_OK) {
            return error;
        }
        cursor_x += advance;
    }
    return ESP_OK;
}

static void truncate_text(
    char *output,
    size_t output_size,
    const char *input,
    size_t max_chars)
{
    if (output_size == 0) {
        return;
    }
    if (input == NULL || input[0] == '\0') {
        strlcpy(output, "Not configured", output_size);
        return;
    }
    if (strlen(input) <= max_chars) {
        strlcpy(output, input, output_size);
        return;
    }

    size_t copy_count = max_chars > 3 ? max_chars - 3 : 0;
    snprintf(output, output_size, "%.*s...", (int)copy_count, input);
}

static void format_ip(char *output, size_t output_size, uint32_t address)
{
    if (address == 0) {
        strlcpy(output, "No IP", output_size);
        return;
    }

    ip4_addr_t ip = {.addr = address};
    snprintf(output, output_size, IPSTR, IP2STR(&ip));
}

static void format_bytes(char *output, size_t output_size, uint64_t bytes)
{
    static const char *const suffixes[] = {"B", "KB", "MB", "GB"};
    uint64_t unit = 1;
    size_t suffix = 0;

    while (bytes / unit >= 1024 && suffix < 3) {
        unit *= 1024;
        suffix++;
    }

    uint64_t whole = bytes / unit;
    uint64_t decimal = ((bytes % unit) * 10) / unit;
    snprintf(output, output_size, "%" PRIu64 ".%" PRIu64 " %s",
             whole, decimal, suffixes[suffix]);
}

static esp_err_t draw_panel(int y, int height)
{
    esp_err_t error = draw_rectangle(8, y, 304, height, COLOR_PANEL);
    if (error != ESP_OK) {
        return error;
    }
    error = draw_rectangle(8, y, 304, 1, COLOR_BORDER);
    if (error != ESP_OK) {
        return error;
    }
    return draw_rectangle(8, y + height - 1, 304, 1, COLOR_BORDER);
}

static esp_err_t render_static_content(void)
{
    const text_style_t title = {COLOR_TEXT, COLOR_BACKGROUND, 2};
    const text_style_t label = {COLOR_PRIMARY, COLOR_PANEL, 1};

    esp_err_t error = draw_rectangle(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BACKGROUND);
    if (error != ESP_OK) {
        return error;
    }
    if ((error = draw_text(12, 10, "ESP32 WIFI REPEATER", title)) != ESP_OK) {
        return error;
    }
    if ((error = draw_panel(42, 70)) != ESP_OK
        || (error = draw_panel(120, 70)) != ESP_OK) {
        return error;
    }
    if ((error = draw_text(16, 49, "UPLINK", label)) != ESP_OK
        || (error = draw_text(16, 127, "ACCESS POINT", label)) != ESP_OK) {
        return error;
    }
    return ESP_OK;
}

static esp_err_t render_uplink(void)
{
    const text_style_t value = {COLOR_TEXT, COLOR_PANEL, 2};
    const text_style_t detail = {COLOR_MUTED, COLOR_PANEL, 1};
    char name[25];
    char line[51];
    char ip[20];
    wifi_ap_record_t access_point;

    truncate_text(name, sizeof(name), ssid, 24);
    bool connected = ap_connect
        && esp_wifi_sta_get_ap_info(&access_point) == ESP_OK;
    format_ip(ip, sizeof(ip), my_ip);
    if (connected) {
        snprintf(line, sizeof(line), "%s  %d dBm", ip, access_point.rssi);
    } else if (ssid == NULL || ssid[0] == '\0') {
        strlcpy(line, "Use the web UI or set_sta command", sizeof(line));
    } else {
        snprintf(line, sizeof(line), "Disconnected  %s", ip);
    }

    esp_err_t error = draw_rectangle(16, 63, 288, 42, COLOR_PANEL);
    if (error != ESP_OK) {
        return error;
    }
    if ((error = draw_text(16, 64, name, value)) != ESP_OK) {
        return error;
    }
    return draw_text(16, 91, line, detail);
}

static esp_err_t render_access_point(void)
{
    const text_style_t value = {COLOR_TEXT, COLOR_PANEL, 2};
    const text_style_t detail = {COLOR_MUTED, COLOR_PANEL, 1};
    char name[25];
    char line[51];
    char ip[20];

    const char *active_ssid = effective_ap_ssid != NULL
        ? effective_ap_ssid
        : ap_ssid;
    truncate_text(name, sizeof(name), active_ssid, 24);
    format_ip(ip, sizeof(ip), my_ap_ip);
    snprintf(line, sizeof(line), "%s  Clients %u", ip, (unsigned)connect_count);

    esp_err_t error = draw_rectangle(16, 141, 288, 42, COLOR_PANEL);
    if (error != ESP_OK) {
        return error;
    }
    if ((error = draw_text(16, 142, name, value)) != ESP_OK) {
        return error;
    }
    return draw_text(16, 169, line, detail);
}

static esp_err_t render_footer(void)
{
    const text_style_t footer = {COLOR_MUTED, COLOR_BACKGROUND, 1};
    char sent[32];
    char received[32];
    char line[80];

    format_bytes(sent, sizeof(sent), get_sta_bytes_sent());
    format_bytes(received, sizeof(received), get_sta_bytes_received());
    snprintf(line, sizeof(line), "UP %s  DOWN %s", sent, received);

    esp_err_t error = draw_rectangle(12, 201, 296, 10, COLOR_BACKGROUND);
    if (error != ESP_OK) {
        return error;
    }
    return draw_text(12, 201, line, footer);
}

static esp_err_t render_automesh(void)
{
    const text_style_t footer = {COLOR_MUTED, COLOR_BACKGROUND, 1};
    char line[51];

#if CONFIG_REPEATER_MODE
    automesh_status_t status = {0};
    automesh_get_status(&status);
    if (!status.configured) {
        strlcpy(line, "AUTOMESH OFF", sizeof(line));
    } else if (status.state == AUTOMESH_STATE_OPERATIONAL) {
        snprintf(line, sizeof(line), "AUTOMESH L%u > L%u  %d dBm  CH %u",
                 status.node_level, status.parent_level,
                 status.parent_rssi, status.parent_channel);
    } else {
        snprintf(line, sizeof(line), "AUTOMESH %s",
                 automesh_state_name(status.state));
    }
#else
    strlcpy(line, "AUTOMESH REQUIRES REPEATER MODE", sizeof(line));
#endif

    esp_err_t error = draw_rectangle(12, 221, 296, 10, COLOR_BACKGROUND);
    if (error != ESP_OK) {
        return error;
    }
    return draw_text(12, 221, line, footer);
}

static esp_err_t render_status(void)
{
    uint16_t status_color = ap_connect ? COLOR_GOOD : COLOR_BAD;
    esp_err_t error = draw_rectangle(294, 12, 12, 12, status_color);
    if (error != ESP_OK) {
        return error;
    }
    if ((error = render_uplink()) != ESP_OK
        || (error = render_access_point()) != ESP_OK) {
        return error;
    }
    if ((error = render_footer()) != ESP_OK) {
        return error;
    }
    return render_automesh();
}

static esp_err_t configure_shared_bus_pins(void)
{
    gpio_config_t chip_selects = {
        .pin_bit_mask = (1ULL << PIN_TOUCH_CS) | (1ULL << PIN_SD_CS),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t error = gpio_config(&chip_selects);
    if (error != ESP_OK) {
        return error;
    }
    gpio_set_level(PIN_TOUCH_CS, 1);
    gpio_set_level(PIN_SD_CS, 1);

    gpio_config_t backlight = {
        .pin_bit_mask = 1ULL << PIN_LCD_BACKLIGHT,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    error = gpio_config(&backlight);
    if (error == ESP_OK) {
        gpio_set_level(PIN_LCD_BACKLIGHT, 0);
    }
    return error;
}

static esp_err_t initialize_spi(void)
{
    spi_bus_config_t bus = {
        .mosi_io_num = PIN_LCD_MOSI,
        .miso_io_num = PIN_LCD_MISO,
        .sclk_io_num = PIN_LCD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_TRANSFER_PIXELS * sizeof(uint16_t),
    };
    esp_err_t error = spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO);
    if (error == ESP_OK) {
        s_spi_initialized = true;
    }
    return error;
}

static esp_err_t initialize_panel_io(void)
{
    esp_lcd_panel_io_spi_config_t panel_io = {
        .cs_gpio_num = PIN_LCD_CS,
        .dc_gpio_num = PIN_LCD_DC,
        .spi_mode = 3,
        .pclk_hz = 20 * 1000 * 1000,
        .trans_queue_depth = 1,
        .on_color_trans_done = color_transfer_done,
        .user_ctx = NULL,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    return esp_lcd_new_panel_io_spi(
        (esp_lcd_spi_bus_handle_t)LCD_HOST, &panel_io, &s_panel_io);
}

static esp_err_t initialize_panel(void)
{
    esp_lcd_panel_dev_config_t panel = {
        .reset_gpio_num = PIN_LCD_RESET,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .data_endian = LCD_RGB_DATA_ENDIAN_LITTLE,
        .bits_per_pixel = 16,
    };
    esp_err_t error = esp_lcd_new_panel_st7789(s_panel_io, &panel, &s_panel);
    if (error != ESP_OK) {
        return error;
    }
    if ((error = esp_lcd_panel_reset(s_panel)) != ESP_OK
        || (error = esp_lcd_panel_init(s_panel)) != ESP_OK
        || (error = esp_lcd_panel_invert_color(s_panel, false)) != ESP_OK
        || (error = esp_lcd_panel_swap_xy(s_panel, true)) != ESP_OK
        || (error = esp_lcd_panel_mirror(s_panel, true, false)) != ESP_OK) {
        return error;
    }
    return esp_lcd_panel_disp_on_off(s_panel, true);
}

static esp_err_t initialize_hardware(void)
{
    s_transfer_done = xSemaphoreCreateBinary();
    if (s_transfer_done == NULL) {
        return ESP_ERR_NO_MEM;
    }
    s_transfer_buffer = heap_caps_malloc(
        LCD_TRANSFER_PIXELS * sizeof(uint16_t),
        MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (s_transfer_buffer == NULL) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t error = configure_shared_bus_pins();
    if (error != ESP_OK) {
        return error;
    }
    if ((error = initialize_spi()) != ESP_OK
        || (error = initialize_panel_io()) != ESP_OK) {
        return error;
    }
    return initialize_panel();
}

static void cleanup_hardware(void)
{
    gpio_set_level(PIN_LCD_BACKLIGHT, 0);
    if (s_panel != NULL) {
        esp_lcd_panel_del(s_panel);
        s_panel = NULL;
    }
    if (s_panel_io != NULL) {
        esp_lcd_panel_io_del(s_panel_io);
        s_panel_io = NULL;
    }
    if (s_spi_initialized) {
        spi_bus_free(LCD_HOST);
        s_spi_initialized = false;
    }
    if (s_transfer_buffer != NULL) {
        heap_caps_free(s_transfer_buffer);
        s_transfer_buffer = NULL;
    }
    if (s_transfer_done != NULL) {
        vSemaphoreDelete(s_transfer_done);
        s_transfer_done = NULL;
    }
}

static void display_task(void *argument)
{
    (void)argument;
    esp_err_t error = initialize_hardware();
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Display initialization failed: %s", esp_err_to_name(error));
        cleanup_hardware();
        vTaskDelete(NULL);
        return;
    }

    error = render_static_content();
    if (error == ESP_OK) {
        error = render_status();
    }
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Initial display render failed: %s", esp_err_to_name(error));
        cleanup_hardware();
        vTaskDelete(NULL);
        return;
    }

    gpio_set_level(PIN_LCD_BACKLIGHT, 1);
    ESP_LOGI(TAG, "NM-CYD-C5 status display ready");

    unsigned refresh_count = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        if (++refresh_count == 15) {
            resync_connect_count();
            refresh_count = 0;
        }
        error = render_status();
        if (error != ESP_OK) {
            ESP_LOGE(TAG, "Display update failed: %s", esp_err_to_name(error));
            break;
        }
    }

    cleanup_hardware();
    vTaskDelete(NULL);
}

void nm_cyd_display_init(void)
{
    BaseType_t created = xTaskCreate(
        display_task, "nm_cyd_display", 4096, NULL, 2, NULL);
    if (created != pdPASS) {
        ESP_LOGE(TAG, "Failed to create display task");
    }
}

#endif
