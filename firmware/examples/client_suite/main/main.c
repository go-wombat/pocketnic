// Ordinary ESP-IDF network code whose only path to the internet is PocketNIC.
// Wi-Fi is never started, so nothing here can work by accident.
//
// Console: "sntp <host>", "get <url>", "status", "forget",
//          "ws <url> <count> <bytes> <hold_s>", "mqtt <url> <count> <bytes> <hold_s>".
//          "retry <times> <url>", "check <fnv1a> <url>", "report <text>".
// Failures also go to the phone app, see pocketnic_report().
// Holding BOOT for 5 s does the same as "forget".

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "pocketnic.h"
#include "realtime.h"

#define BUTTON GPIO_NUM_0  // BOOT, low while pressed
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

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    printf("%s,%lld\n", id == POCKETNIC_EVENT_UP ? "UP" : "DOWN", esp_timer_get_time() / 1000);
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
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    usb_serial_jtag_driver_config_t usb = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    usb_serial_jtag_vfs_use_driver();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_event_handler_register(POCKETNIC_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    pocketnic_config_t cfg = POCKETNIC_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(pocketnic_start(&cfg));
    start_button();

    static char line[300], arg[280];
    unsigned count, size, hold;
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
        } else if (sscanf(line, "sntp %279s", arg) == 1) {
            sntp(arg);
        } else if (sscanf(line, "ws %279s %u %u %u", arg, &count, &size, &hold) == 4) {
            ws_test(arg, count, size, hold);
        } else if (sscanf(line, "mqtt %279s %u %u %u", arg, &count, &size, &hold) == 4) {
            mqtt_test(arg, count, size, hold);
        } else if (strncmp(line, "forget", 6) == 0) {
            forget();
        } else if (strncmp(line, "status", 6) == 0) {
            status();
        }
    }
}
