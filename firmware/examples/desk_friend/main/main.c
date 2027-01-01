// SPDX-License-Identifier: Apache-2.0
// A small friend for the desk: it shows the time and a line that the AI inside the
// iPhone thinks up, or one from the internet if that is not possible,
// and its face shows whether it is online: through the phone, or at home over Wi-Fi.
//
// Unpaired, it shows its setup code: scan it with the iPhone's camera.
// Press BOOT for a new line. Hold it for 5 s to forget the phone.
// Its settings and its Wi-Fi are in the phone app, below its picture.
// Share a link, a text or a picture with it from any app of the phone: it shows them.
// Pictures go away after a minute or with BOOT.
//
// Board: Waveshare ESP32-C6-LCD-1.47.
#include <stdio.h>
#include <stdlib.h>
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
#include "pocketnic_ai.h"
#include "pocketnic_http.h"
#include "pocketnic_time.h"
#include "pocketnic_wifi.h"

#define SETUP_LINK "pocketnic://setup?v=1&name=Pixel&kind=pet&color=2FA8FF"
#define LINE_URL "https://api.github.com/zen"
#define TIME_ZONE "CET-1CEST,M3.5.0,M10.5.0/3"  // until the phone knows better
#define BUTTON GPIO_NUM_9  // BOOT, low while pressed

enum { TICK_MS = 100, HOLD_MS = 5000, TRIES = 3, NEW_LINE_S = 600, AI_PAUSE_S = 3600, FRESH_MS = 60000, PICTURE_MS = 60000, REMIND_MS = 10000, PICTURE_MAX = 20 * 1024 };

// What the phone app shows. The order is the one of SETTINGS.
enum { COLOR, LIGHT, CLOCK_24H, NEW_LINE, REMIND, SETTINGS_COUNT };
static const uint32_t COLORS[] = {0x2FA8FF, 0xFF9500, 0x34C759};
static pocketnic_setting_t settings[SETTINGS_COUNT] = {
    [COLOR] = {.type = POCKETNIC_CHOICE, .group = "Look", .label = "Colour", .options = "Blue|Orange|Green"},
    [LIGHT] = {.type = POCKETNIC_NUMBER, .group = "Look", .label = "Brightness", .value = 100, .min = 10, .max = 100, .step = 5, .unit = "%"},
    [CLOCK_24H] = {.type = POCKETNIC_SWITCH, .group = "Clock", .label = "24-hour time", .value = 1},
    [NEW_LINE] = {.type = POCKETNIC_BUTTON, .group = "What it says", .label = "Another one", .options = "Think"},
    [REMIND] = {.type = POCKETNIC_BUTTON, .group = "Notifications", .label = "Say hello in 10 seconds", .options = "Start"},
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
static volatile TickType_t line_at;  // 0 before the first line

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

// The font has only ASCII, and the AI likes typographic dashes, quotes and dots.
static void make_plain(char *text)
{
    static const struct { const char *from, *to; } SIGNS[] = {{"\u2013", "-"}, {"\u2014", "-"}, {"\u2018", "'"}, {"\u2019", "'"},
                                                              {"\u201C", "\""}, {"\u201D", "\""}, {"\u2026", "..."}};
    for (size_t i = 0; i < sizeof(SIGNS) / sizeof(SIGNS[0]); i++) {
        size_t from = strlen(SIGNS[i].from), to = strlen(SIGNS[i].to);  // never longer than before
        for (char *at = text; (at = strstr(at, SIGNS[i].from)); at += to) {
            memcpy(at, SIGNS[i].to, to);
            memmove(at + to, at + from, strlen(at + from) + 1);
        }
    }
}

// The AI inside the iPhone. It knows nothing but what we tell it.
static bool think_line(void)
{
    static TickType_t busy_since;
    static bool busy;
    pocketnic_status_t s;
    pocketnic_get_status(&s);
    if (!s.up || (busy && xTaskGetTickCount() - busy_since < pdMS_TO_TICKS(AI_PAUSE_S * 1000))) {
        return false;
    }
    char now[32], question[96], text[80];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(now, sizeof(now), "%A, %H:%M", &tm);
    snprintf(question, sizeof(question), "It is %s. Say something to your owner in at most eight words.", now);
    pocketnic_ai_settings_t pixel = {.system_prompt = "You are Pixel, a small and witty robot who lives on a desk. Plain text, no emoji.", .temperature = 1};
    esp_err_t err = pocketnic_ask(question, &pixel, text, sizeof(text), NULL);
    printf("THOUGHT,%s,%s\n", esp_err_to_name(err), text);
    busy = err == ESP_ERR_NOT_FINISHED;  // the iPhone wants a break
    busy_since = xTaskGetTickCount();
    if (err != ESP_OK) {
        return false;
    }
    make_plain(text);
    lvgl_port_lock(0);
    strlcpy(line, text, sizeof(line));
    lvgl_port_unlock();
    return true;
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
        has_time = has_time || time(NULL) > 1735689600;  // the phone may have set it
        if (!has_time) {  // certificates are checked against the date
            esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            esp_netif_sntp_init(&cfg);
            has_time = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(15000)) == ESP_OK;
            esp_netif_sntp_deinit();
            if (!has_time) {
                pocketnic_report(true, "No time from pool.ntp.org");
            }
        }
        bool ok = has_time && (think_line() || fetch_line());
        fetching = false;
        if (ok) {
            line_at = xTaskGetTickCount();
        } else {
            vTaskDelay(pdMS_TO_TICKS(30000));
            xTaskNotifyGive(fetcher);
        }
    }
}

// The phone and Wi-Fi often come up one after the other: one line is enough for both.
static void on_up(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!fetching && (!line_at || xTaskGetTickCount() - line_at > pdMS_TO_TICKS(FRESH_MS))) {
        xTaskNotifyGive(fetcher);
    }
}

static void set_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

// ---- Settings ----

static nvs_handle_t kept;
static volatile bool new_color;
static volatile int remind_in_ms;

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
    if (index == REMIND) {
        remind_in_ms = REMIND_MS;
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

// ---- Things shared from other apps ----

static lv_obj_t *picture;
static lv_image_dsc_t photo;
static volatile int picture_left_ms;

static void hide_picture(void)
{
    lvgl_port_lock(0);
    if (picture) {
        lv_obj_delete(picture);
        lv_image_cache_drop(&photo);
        free((void *)photo.data);
        picture = NULL;
    }
    lvgl_port_unlock();
}

static void show_picture(const pocketnic_shared_t *shared)
{
    hide_picture();
    uint8_t *copy = malloc(shared->image_size);
    if (!copy) {
        pocketnic_report(true, "No memory for the picture");
        return;
    }
    memcpy(copy, shared->image, shared->image_size);
    lvgl_port_lock(0);
    photo = (lv_image_dsc_t){.header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RAW, .w = shared->image_width, .h = shared->image_height},
                             .data = copy, .data_size = shared->image_size};
    picture = lv_image_create(lv_screen_active());
    lv_obj_set_size(picture, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_style_bg_color(picture, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(picture, LV_OPA_COVER, 0);
    lv_image_set_src(picture, &photo);
    lv_image_set_inner_align(picture, LV_IMAGE_ALIGN_CENTER);
    lvgl_port_unlock();
    picture_left_ms = PICTURE_MS;
}

static void on_share(const pocketnic_shared_t *shared)
{
    printf("SHARED,%s,%u\n", shared->image ? "picture" : shared->link ? "link" : "text", (unsigned)shared->image_size);
    if (shared->image) {
        show_picture(shared);
        return;
    }
    hide_picture();
    lvgl_port_lock(0);
    strlcpy(line, shared->text ? shared->text : shared->link, sizeof(line));
    make_plain(line);
    lvgl_port_unlock();
}

static const pocketnic_card_t card = {.name = "Pixel", .kind = "pet", .color = 0x2FA8FF,
                                      .share = {.links = "*", .text = true, .image_width = SCREEN_WIDTH, .image_height = SCREEN_HEIGHT,
                                                .max_size = PICTURE_MAX, .on_share = on_share},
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
    ESP_ERROR_CHECK(pocketnic_time_start(NULL));  // the phone sets the clock
    ESP_ERROR_CHECK(pocketnic_wifi_start());  // the user chooses the network in the app

    gpio_config_t pin = {.pin_bit_mask = 1ULL << BUTTON, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&pin));
    for (int held = 0;; vTaskDelay(pdMS_TO_TICKS(TICK_MS))) {
        show();
        if (picture_left_ms > 0 && (picture_left_ms -= TICK_MS) <= 0) {
            hide_picture();
        }
        if (remind_in_ms > 0 && (remind_in_ms -= TICK_MS) <= 0) {
            pocketnic_notify("Hello! You asked me to say something.");
        }
        if (gpio_get_level(BUTTON) == 0) {
            held += TICK_MS;
            if (held == HOLD_MS) {
                pocketnic_forget_phone();
            }
        } else {
            if (held && held < HOLD_MS) {
                if (picture) {
                    picture_left_ms = 0;
                    hide_picture();
                } else {
                    xTaskNotifyGive(fetcher);
                }
            }
            held = 0;
        }
    }
}
