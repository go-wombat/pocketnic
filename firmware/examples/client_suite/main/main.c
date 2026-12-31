// Ordinary ESP-IDF network code. The clients never ask which interface they use.
// Wi-Fi stays off until the "wifi" command, so by default the phone is the only path.
//
// Console: "sntp <host>", "get <url>", "status", "forget",
//          "ws <url> <count> <bytes> <hold_s>", "mqtt <url> <count> <bytes> <hold_s>".
//          "retry <times> <url>", "check <fnv1a> <url>", "report <text>",
//          "post <url> <bytes>" (the server must echo the body),
//          "listen <mqtt url> <keepalive_s>" (waits for a message sent by someone else),
//          "bg <ws or mqtt command>" (runs it while the next commands go on),
//          "away <s>" (restarts and keeps the radio off that long, like leaving the room),
//          "hear <language> <text>" (the phone speaks it, and has to understand its own voice),
//          "wifi <name>\t<password>", "wifi off", "route <host> <port> <interval_s>".
// Failures also go to the phone app, see pocketnic_report().
// Holding BOOT for 5 s does the same as "forget".

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_pm.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "pocketnic.h"
#include "pocketnic_route.h"
#include "pocketnic_voice.h"
#include "realtime.h"
#include "wifi.h"
#if CONFIG_IDF_TARGET_ESP32C5
#include "soc/pcr_reg.h"
#include "soc/soc.h"
#endif

// BOOT, low while pressed.
#if CONFIG_IDF_TARGET_ESP32C5
#define BUTTON GPIO_NUM_28
#elif CONFIG_IDF_TARGET_ESP32C6
#define BUTTON GPIO_NUM_9
#else
#define BUTTON GPIO_NUM_0
#endif
#define BUTTON_POLL_MS 100
#define BUTTON_HOLD_MS 5000

// FNV-1a over the body, to compare with the same download made elsewhere.
static uint32_t hash;
static size_t body;
static int64_t first_byte_us;

static esp_err_t on_http(esp_http_client_event_t *e)
{
    if (e->event_id == HTTP_EVENT_ON_DATA) {
        if (!body) {
            first_byte_us = esp_timer_get_time();
        }
        for (int i = 0; i < e->data_len; i++) {
            hash = (hash ^ ((uint8_t *)e->data)[i]) * 16777619u;
        }
        body += e->data_len;
    }
    return ESP_OK;
}

static bool get(const char *url, unsigned attempt, unsigned attempts)
{
    hash = 2166136261u;
    body = 0;
    esp_http_client_config_t cfg = {
        .url = url, .crt_bundle_attach = esp_crt_bundle_attach, .event_handler = on_http, .timeout_ms = 30000};
    int64_t start = esp_timer_get_time();
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    esp_err_t err = c ? esp_http_client_perform(c) : ESP_ERR_NO_MEM;
    int64_t end = esp_timer_get_time();
    // The same as pocketnic_report_http(), but the test also prints the codes.
    int tls = 0, flags = 0, http = c ? esp_http_client_get_status_code(c) : 0;
    esp_err_t cause = c ? esp_http_client_get_and_clear_last_tls_error(c, &tls, &flags) : ESP_OK;
    pocketnic_report_request(&(pocketnic_request_t){
        .url = url, .err = err == ESP_ERR_HTTP_CONNECT && cause != ESP_OK && cause != ESP_FAIL ? cause : err,
        .status = http, .tls_error = tls, .cert_flags = flags, .attempt = attempt, .attempts = attempts});
    // GET,result,http_status,bytes,fnv1a,first_byte_ms,total_ms,tls_error,cert_flags
    printf("GET,%s,%d,%u,%08" PRIx32 ",%lld,%lld,-0x%x,0x%x\n", esp_err_to_name(err),
           http, (unsigned)body, hash,
           body ? (first_byte_us - start) / 1000 : -1, (end - start) / 1000, tls, flags);
    esp_http_client_cleanup(c);
    return err == ESP_OK && http < 400;
}

static void retry(const char *url, unsigned times)
{
    for (unsigned i = 1; i <= times && !get(url, i, times); i++) {
        vTaskDelay(pdMS_TO_TICKS(i < times ? 500 * i : 0));  // wait longer each time
    }
}

// Sends a unique body and looks for its ID in the answer.
static char answer[256], id[24];
static size_t matched;

static esp_err_t on_post(esp_http_client_event_t *e)
{
    // The answer can be larger than memory, so compare while it streams in.
    for (int i = 0; e->event_id == HTTP_EVENT_ON_DATA && i < e->data_len && id[matched]; i++) {
        char c = ((char *)e->data)[i];
        matched = c == id[matched] ? matched + 1 : c == id[0];
    }
    return ESP_OK;
}

static void post(const char *url, unsigned size)
{
    snprintf(id, sizeof(id), "#%08" PRIx32 "%08" PRIx32, esp_random(), esp_random());
    matched = 0;
    memset(answer, 'x', sizeof(answer));
    esp_http_client_config_t cfg = {.url = url, .crt_bundle_attach = esp_crt_bundle_attach, .event_handler = on_post,
                                    .timeout_ms = 30000, .method = HTTP_METHOD_POST};
    int64_t start = esp_timer_get_time();
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    esp_http_client_set_header(c, "Content-Type", "text/plain");
    size = size < strlen(id) ? strlen(id) : size;
    esp_err_t err = esp_http_client_open(c, size);
    // The ID goes last, so finding it proves that the whole body arrived.
    for (size_t left = size - strlen(id); err == ESP_OK && left;) {
        size_t n = left < sizeof(answer) ? left : sizeof(answer);
        int sent = esp_http_client_write(c, answer, n);
        err = sent > 0 ? ESP_OK : ESP_FAIL;
        left -= sent > 0 ? sent : 0;
    }
    if (err == ESP_OK && esp_http_client_write(c, id, strlen(id)) != (int)strlen(id)) {
        err = ESP_FAIL;
    }
    if (err == ESP_OK) {
        err = esp_http_client_fetch_headers(c) < 0 ? ESP_FAIL : ESP_OK;
    }
    int http = esp_http_client_get_status_code(c), len = 0;
    if (err == ESP_OK) {
        esp_http_client_flush_response(c, &len);
    }
    if (err == ESP_OK && (http != 200 || id[matched])) {
        err = ESP_ERR_INVALID_RESPONSE;
    }
    // POST,result,http_status,bytes_sent,total_ms
    printf("POST,%s,%d,%u,%lld\n", esp_err_to_name(err), http, size, (esp_timer_get_time() - start) / 1000);
    esp_http_client_cleanup(c);
}

static void check(const char *url, uint32_t expected)
{
    if (get(url, 1, 1) && hash != expected) {
        pocketnic_report(true, "Downloaded data is damaged: checksum %08" PRIx32 ", expected %08" PRIx32, hash, expected);
    }
}

static void sntp(const char *host)
{
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(host);
    int64_t start = esp_timer_get_time();
    esp_err_t err = esp_netif_sntp_init(&cfg);
    if (err == ESP_OK) {
        err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(15000));
    }
    time_t now = time(NULL);
    printf("SNTP,%s,%lld,%lld\n", esp_err_to_name(err), (long long)now, (esp_timer_get_time() - start) / 1000);
    esp_netif_sntp_deinit();
}

static void status(void)
{
    pocketnic_status_t s;
    pocketnic_get_status(&s);
    esp_netif_t *d = esp_netif_get_default_netif();
    printf("STATUS,up=%d,paired=%d,encrypted=%d,default=%s,att=%u,interval_us=%u,heap=%u,min_heap=%u,largest=%u\n", s.up, s.paired, s.encrypted,
           d ? esp_netif_get_desc(d) : "none", s.att_payload, s.conn_interval_us_div_1250 * 1250,
           heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    printf("LINK,tx=%" PRIu32 "/%" PRIu32 ",rx=%" PRIu32 "/%" PRIu32 ",gaps=%" PRIu32 ",dups=%" PRIu32 ",bad=%" PRIu32
           "/%" PRIu32 ",sessions=%" PRIu32 ",faults=%" PRIu32 ",blocked=%" PRIu32 "/%" PRIu32 ",drops=%" PRIu32 "/%" PRIu32
           "/%" PRIu32 "/%" PRIu32 "\n",
           s.link.tx_packets, s.link.tx_fragments, s.link.rx_packets, s.link.rx_fragments, s.link.rx_gaps,
           s.link.rx_duplicates, s.link.rx_bad_packets, s.link.rx_bad_pdus, s.link.sessions, s.link.faults,
           s.link.tx_blocked_credit, s.link.tx_blocked_radio, s.tx_queue_full, s.tx_foreign_source, s.rx_queue_full,
           s.rx_no_memory);
}

static bool realtime(const char *line)
{
    static char url[280];
    unsigned count, size, hold;
    if (sscanf(line, "ws %279s %u %u %u", url, &count, &size, &hold) == 4) {
        ws_test(url, count, size, hold);
    } else if (sscanf(line, "mqtt %279s %u %u %u", url, &count, &size, &hold) == 4) {
        mqtt_test(url, count, size, hold);
    } else if (sscanf(line, "listen %279s %u", url, &hold) == 2) {
        mqtt_listen(url, hold);
    } else {
        return false;
    }
    return true;
}

static void background(void *arg)
{
    static char line[300];
    strlcpy(line, arg, sizeof(line));
    xTaskNotifyGive(xTaskGetHandle("main"));
    realtime(line);
    vTaskDelete(NULL);
}

typedef struct {
    int16_t *samples;
    size_t size, len, at;
} sound_t;

static esp_err_t keep(const int16_t *samples, size_t count, void *context)
{
    sound_t *s = context;
    size_t n = count < s->size - s->len ? count : s->size - s->len;
    memcpy(s->samples + s->len, samples, n * sizeof(*samples));
    s->len += n;
    return ESP_OK;
}

static size_t record(int16_t *samples, size_t count, void *context)
{
    sound_t *s = context;
    size_t n = count < s->len - s->at ? count : s->len - s->at;
    memcpy(samples, s->samples + s->at, n * sizeof(*samples));
    s->at += n;
    return n;
}

static void hear(const char *language, const char *text)
{
    sound_t s = {.size = 48000};  // 3 s
    s.samples = malloc(s.size * sizeof(int16_t));
    if (!s.samples) {
        printf("HEAR,ESP_ERR_NO_MEM\n");
        return;
    }
    const pocketnic_voice_t voice = {.language = language};
    const pocketnic_listen_t settings = {.language = language};
    char heard[200] = "";
    esp_err_t err = pocketnic_say(text, &voice, keep, &s);
    int64_t start = esp_timer_get_time();
    err = err ? err : pocketnic_listen(&settings, record, &s, heard, sizeof(heard));
    // samples, ms from the first of them to the text
    printf("HEAR,%s,%u,%lld,%s\n", esp_err_to_name(err), (unsigned)s.len, (esp_timer_get_time() - start) / 1000, heard);
    free(s.samples);
}

static void wifi(char *arg)
{
    arg[strcspn(arg, "\r\n")] = 0;
    char *password = strchr(arg, '\t');
    if (strcmp(arg, "off") == 0) {
        wifi_off();
    } else if (password) {
        *password++ = 0;
        wifi_on(arg, password);
        memset(password, 0, strlen(password));
    }
}

// Survives a restart, but holds noise after power-on, hence the mark.
#define AWAY_MARK 0x41574159
static RTC_NOINIT_ATTR uint32_t away_mark, away_s;
static int64_t radio_on_us;

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    int64_t now = esp_timer_get_time();
    // UP or DOWN, ms since the start, ms since the radio was switched on
    printf("%s,%lld,%lld\n", id == POCKETNIC_EVENT_UP ? "UP" : "DOWN", now / 1000, (now - radio_on_us) / 1000);
}

static void forget(void)
{
    printf("FORGET,%s\n", esp_err_to_name(pocketnic_forget_phone()));
}

// Runs in the timer task, so it works while a request blocks the console.
static void on_button_poll(void *arg)
{
    static int held_ms;
    if (gpio_get_level(BUTTON)) {
        held_ms = 0;
    } else if (held_ms < BUTTON_HOLD_MS && (held_ms += BUTTON_POLL_MS) == BUTTON_HOLD_MS) {
        forget();  // once per press
    }
}

static void start_button(void)
{
    gpio_config_t pin = {.pin_bit_mask = 1ULL << BUTTON, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&pin));
    esp_timer_create_args_t args = {.callback = on_button_poll, .name = "button", .skip_unhandled_events = true};
    esp_timer_handle_t timer;
    ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer, BUTTON_POLL_MS * 1000));
}

void app_main(void)
{
#if CONFIG_IDF_TARGET_ESP32C5
    // With the console on USB, ESP-IDF 6.0.2 switches UART0's clock off. A reset over USB
    // keeps it off, and the chip's ROM then waits for UART0 forever.
    REG_SET_BIT(PCR_UART0_SCLK_CONF_REG, PCR_UART0_SCLK_EN);
#endif
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    usb_serial_jtag_driver_config_t usb = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    usb_serial_jtag_vfs_use_driver();

#if CONFIG_PM_ENABLE  // built with sdkconfig.sleep
    esp_pm_config_t pm = {.max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, .min_freq_mhz = CONFIG_XTAL_FREQ, .light_sleep_enable = true};
    ESP_ERROR_CHECK(esp_pm_configure(&pm));
#endif

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_event_handler_register(POCKETNIC_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    if (away_mark == AWAY_MARK) {
        away_mark = 0;
        vTaskDelay(pdMS_TO_TICKS(away_s * 1000));
    }
    radio_on_us = esp_timer_get_time();
    pocketnic_config_t cfg = POCKETNIC_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(pocketnic_start(&cfg));
    start_button();

    static char line[300], arg[280], language[16];
    unsigned count, size;
    while (true) {
        if (!fgets(line, sizeof(line), stdin)) {
            clearerr(stdin);
            vTaskDelay(pdMS_TO_TICKS(50));
        } else if (sscanf(line, "get %279s", arg) == 1) {
            get(arg, 1, 1);
        } else if (sscanf(line, "retry %u %279s", &count, arg) == 2) {
            retry(arg, count);
        } else if (sscanf(line, "check %x %279s", &count, arg) == 2) {
            check(arg, count);
        } else if (sscanf(line, "report %279[^\r\n]", arg) == 1) {
            pocketnic_report(true, "%s", arg);
        } else if (sscanf(line, "hear %15s %279[^\r\n]", language, arg) == 2) {
            hear(language, arg);
        } else if (sscanf(line, "sntp %279s", arg) == 1) {
            sntp(arg);
        } else if (sscanf(line, "post %279s %u", arg, &size) == 2) {
            post(arg, size);
        } else if (strncmp(line, "bg ", 3) == 0) {
            if (xTaskCreate(background, "background", 6144, line + 3, 1, NULL) == pdPASS) {
                ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            }
        } else if (sscanf(line, "away %u", &count) == 1) {
            away_s = count;
            away_mark = AWAY_MARK;
            esp_restart();
        } else if (strncmp(line, "wifi ", 5) == 0) {
            wifi(line + 5);
        } else if (sscanf(line, "route %279s %u %u", arg, &count, &size) == 3) {
            pocketnic_route_config_t route = POCKETNIC_ROUTE_CONFIG(arg, count);
            route.interval_s = size;
            printf("ROUTE,%s\n", esp_err_to_name(pocketnic_route_start(&route)));
        } else if (realtime(line)) {
        } else if (strncmp(line, "forget", 6) == 0) {
            forget();
        } else if (strncmp(line, "stop", 4) == 0) {
            int64_t start = esp_timer_get_time();
            err = pocketnic_stop();
            printf("STOP,%s,%lld,%u\n", esp_err_to_name(err), (esp_timer_get_time() - start) / 1000,
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        } else if (strncmp(line, "start", 5) == 0) {
            radio_on_us = esp_timer_get_time();
            printf("START,%s\n", esp_err_to_name(pocketnic_start(&cfg)));
        } else if (strncmp(line, "status", 6) == 0) {
            status();
        }
    }
}
