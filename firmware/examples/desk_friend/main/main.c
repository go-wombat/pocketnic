// SPDX-License-Identifier: Apache-2.0
// A small friend for the desk: it shows the time and a line from the internet,
// and its face shows whether it is online: through the phone, or at home over Wi-Fi.
//
// Unpaired, it shows its setup code: scan it with the iPhone's camera.
// Press BOOT for a new line. Hold it for 5 s to forget the phone.
// Its settings and its Wi-Fi are in the phone app, below its picture.
//
// Board: Waveshare ESP32-C6-LCD-1.47.
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "c6_screen.h"
#include "driver/gpio.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_lvgl_port.h"
#include "esp_netif_sntp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "pocketnic.h"
#include "pocketnic_http.h"
#include "pocketnic_wifi.h"

#define SETUP_LINK "pocketnic://setup?v=1&name=Pixel&kind=pet&color=2FA8FF"
#define LINE_URL "https://api.github.com/zen"
#define TIME_ZONE "CET-1CEST,M3.5.0,M10.5.0/3"
#define BUTTON GPIO_NUM_9  // BOOT, low while pressed

enum { TICK_MS = 100, HOLD_MS = 5000, TRIES = 3, NEW_LINE_S = 600 };

// What the phone app shows. The order is the one of SETTINGS.
enum { COLOR, LIGHT, CLOCK_24H, NEW_LINE, SETTINGS_COUNT };
static const uint32_t COLORS[] = {0x2FA8FF, 0xFF9500, 0x34C759};
static pocketnic_setting_t settings[SETTINGS_COUNT] = {
    [COLOR] = {.type = POCKETNIC_CHOICE, .group = "Look", .label = "Colour", .options = "Blue|Orange|Green"},
    [LIGHT] = {.type = POCKETNIC_NUMBER, .group = "Look", .label = "Brightness", .value = 100, .min = 10, .max = 100, .step = 5, .unit = "%"},
    [CLOCK_24H] = {.type = POCKETNIC_SWITCH, .group = "Clock", .label = "24-hour time", .value = 1},
    [NEW_LINE] = {.type = POCKETNIC_BUTTON, .group = "Line from the internet", .label = "Another one", .options = "Fetch"},
};

static lv_obj_t *code, *face, *title, *detail;
static TaskHandle_t fetcher;

static void create_page(void)
{
    face = face_create(lv_screen_active(), lv_color_hex(COLORS[settings[COLOR].value]));
    code = lv_qrcode_create(lv_screen_active());
    lv_qrcode_set_size(code, 132);
    lv_obj_align(code, LV_ALIGN_TOP_MID, 0, 14);
    lv_obj_set_style_border_color(code, lv_color_white(), 0);  // cameras need the white frame
    lv_obj_set_style_border_width(code, 8, 0);
    lv_qrcode_update(code, SETUP_LINK, strlen(SETUP_LINK));
    title = screen_label(&lv_font_montserrat_28, 164);
    detail = screen_label(&lv_font_montserrat_16, 206);
}

static char line[121] = "";
static volatile bool fetching;

static esp_err_t on_data(esp_http_client_event_t *e)
{
    char *text = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA) {
        size_t have = strlen(text), room = sizeof(line) - 1 - have;
        strncat(text, e->data, (size_t)e->data_len < room ? (size_t)e->data_len : room);
    }
    return ESP_OK;
}

// Over the phone or over Wi-Fi: everything else does not care which one it is.
static bool is_online(void)
{
    pocketnic_status_t s;
    pocketnic_get_status(&s);
    esp_netif_ip_info_t ip = {0};
    esp_netif_t *wifi = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    return s.up || (wifi && esp_netif_is_netif_up(wifi) && esp_netif_get_ip_info(wifi, &ip) == ESP_OK && ip.ip.addr);
}

static bool fetch_line(void)
{
    for (int i = 1; i <= TRIES; i++) {
        char text[sizeof(line)] = "";
        esp_http_client_config_t cfg = {.url = LINE_URL, .crt_bundle_attach = esp_crt_bundle_attach,
                                        .event_handler = on_data, .user_data = text, .timeout_ms = 15000};
        esp_http_client_handle_t client = esp_http_client_init(&cfg);
        esp_err_t err = client ? esp_http_client_perform(client) : ESP_ERR_NO_MEM;
        bool ok = err == ESP_OK && esp_http_client_get_status_code(client) == 200;
        pocketnic_report_http(client, err, i, TRIES);
        esp_http_client_cleanup(client);
        if (ok) {
            lvgl_port_lock(0);
            strlcpy(line, text, sizeof(line));
            lvgl_port_unlock();
            printf("LINE,%s\n", text);
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(1000 * i));
    }
    return false;
}

// Waits for the network or the button, then goes online.
static void fetch_task(void *arg)
{
    bool has_time = false;
    while (true) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(NEW_LINE_S * 1000));
        if (!is_online()) {
            continue;
        }
        fetching = true;
        if (!has_time) {  // certificates are checked against the date
            esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            esp_netif_sntp_init(&cfg);
            has_time = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(15000)) == ESP_OK;
            esp_netif_sntp_deinit();
            if (!has_time) {
                pocketnic_report(true, "No time from pool.ntp.org");
            }
        }
        bool ok = has_time && fetch_line();
        fetching = false;
        if (!ok) {
            vTaskDelay(pdMS_TO_TICKS(30000));
            xTaskNotifyGive(fetcher);
        }
    }
}

static void on_up(void *arg, esp_event_base_t base, int32_t id, void *data) { xTaskNotifyGive(fetcher); }

static void set_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

// ---- Settings ----

static nvs_handle_t kept;
static volatile bool new_color;

static void key_of(size_t index, char key[8]) { snprintf(key, 8, "set%u", (unsigned)index); }

static void load_settings(void)
{
    ESP_ERROR_CHECK(nvs_open("friend", NVS_READWRITE, &kept));
    for (size_t i = 0; i < SETTINGS_COUNT; i++) {
        char key[8];
        key_of(i, key);
        nvs_get_i32(kept, key, &settings[i].value);  // unchanged if there is none yet
    }
}

// The user changed something in the phone app.
static const char *on_change(size_t index, int32_t value)
{
    if (index == NEW_LINE) {
        if (fetching) {
            return "It is already on its way";
        }
        xTaskNotifyGive(fetcher);
        return NULL;
    }
    char key[8];
    key_of(index, key);
    if (nvs_set_i32(kept, key, value) != ESP_OK || nvs_commit(kept) != ESP_OK) {
        return "Could not save it";
    }
    if (index == LIGHT) {
        screen_set_light(value);
    }
    new_color |= index == COLOR;
    printf("SETTING,%u,%ld\n", (unsigned)index, (long)value);
    return NULL;
}

static const pocketnic_card_t card = {.name = "Pixel", .kind = "pet", .color = 0x2FA8FF,
                                      .settings = settings, .settings_count = SETTINGS_COUNT, .on_change = on_change};

static void show(void)
{
    static int shown = -1;
    pocketnic_status_t s;
    pocketnic_get_status(&s);
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    char clock[8] = "Hello";
    if (t.tm_year > 120) {
        strftime(clock, sizeof(clock), settings[CLOCK_24H].value ? "%H:%M" : "%I:%M", &t);
    }
    int state = !s.paired ? 0 : !is_online() ? 1 : fetching ? 2 : 3;
    lvgl_port_lock(0);
    if (new_color) {
        new_color = false;
        face_set_color(lv_color_hex(COLORS[settings[COLOR].value]));
        shown = -1;
    }
    if (state != shown) {
        shown = state;
        lv_obj_set_hidden(code, state != 0);
        lv_obj_set_hidden(face, state == 0);
        face_set_mood(state == 1 ? FACE_ASLEEP : state == 2 ? FACE_BUSY : FACE_HAPPY);
        printf("STATE,%s\n", (const char *[]){"unpaired", "offline", "busy", "online"}[state]);
    }
    set_text(title, state == 0 ? "Scan me" : clock);
    set_text(detail, state == 0 ? "with your iPhone's camera" : state == 1 ? "Looking for your phone" : line);
    lvgl_port_unlock();
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    setenv("TZ", TIME_ZONE, 1);
    tzset();
    load_settings();
    screen_start(create_page);
    screen_set_light(settings[LIGHT].value);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    xTaskCreate(fetch_task, "fetch", 8192, NULL, 5, &fetcher);
    ESP_ERROR_CHECK(esp_event_handler_register(POCKETNIC_EVENT, POCKETNIC_EVENT_UP, on_up, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_up, NULL));
    pocketnic_config_t cfg = POCKETNIC_CONFIG_DEFAULT();
    cfg.card = &card;
    ESP_ERROR_CHECK(pocketnic_start(&cfg));
    ESP_ERROR_CHECK(pocketnic_wifi_start());  // the user chooses the network in the app

    gpio_config_t pin = {.pin_bit_mask = 1ULL << BUTTON, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&pin));
    for (int held = 0;; vTaskDelay(pdMS_TO_TICKS(TICK_MS))) {
        show();
        if (gpio_get_level(BUTTON) == 0) {
            held += TICK_MS;
            if (held == HOLD_MS) {
                pocketnic_forget_phone();
            }
        } else {
            if (held && held < HOLD_MS) {
                xTaskNotifyGive(fetcher);
            }
            held = 0;
        }
    }
}
