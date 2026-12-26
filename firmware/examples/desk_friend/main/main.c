// SPDX-License-Identifier: Apache-2.0
// A small friend for the desk: it shows the time and a line from the internet,
// and its face shows whether it is online. Its only connection is PocketNIC.
//
// Unpaired, it shows its setup code: scan it with the iPhone's camera.
// Press BOOT for a new line. Hold it for 5 s to forget the phone.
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

#define SETUP_LINK "pocketnic://setup?v=1&name=Pixel&kind=pet&color=2FA8FF"
#define LINE_URL "https://api.github.com/zen"
#define TIME_ZONE "CET-1CEST,M3.5.0,M10.5.0/3"
#define BUTTON GPIO_NUM_9  // BOOT, low while pressed

enum { TICK_MS = 100, HOLD_MS = 5000, TRIES = 3, NEW_LINE_S = 600 };

static lv_obj_t *code, *face, *title, *detail;
static TaskHandle_t fetcher;

static void create_page(void)
{
    face = face_create(lv_screen_active(), lv_color_hex(0x2FA8FF));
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
        pocketnic_status_t s;
        pocketnic_get_status(&s);
        if (!s.up) {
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
        strftime(clock, sizeof(clock), "%H:%M", &t);
    }
    int state = !s.paired ? 0 : !s.up ? 1 : fetching ? 2 : 3;
    lvgl_port_lock(0);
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
    screen_start(create_page);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    xTaskCreate(fetch_task, "fetch", 8192, NULL, 5, &fetcher);
    ESP_ERROR_CHECK(esp_event_handler_register(POCKETNIC_EVENT, POCKETNIC_EVENT_UP, on_up, NULL));
    pocketnic_config_t cfg = POCKETNIC_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(pocketnic_start(&cfg));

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
