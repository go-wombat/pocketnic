// SPDX-License-Identifier: Apache-2.0
// Opens a web page through a paired iPhone every 10 seconds.
// Hold BOOT for 5 seconds to forget the phone and pair again.
#include "driver/gpio.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "pocketnic_http.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "esp_hosted.h"
#endif

// BOOT, low while pressed.
#if CONFIG_IDF_TARGET_ESP32C5
#define BUTTON GPIO_NUM_28
#elif CONFIG_IDF_TARGET_ESP32C6
#define BUTTON GPIO_NUM_9
#elif CONFIG_IDF_TARGET_ESP32P4
#define BUTTON GPIO_NUM_35
#else
#define BUTTON GPIO_NUM_0
#endif

static const char *TAG = "example";

// The device stays with its first phone until someone holding it presses this.
static void check_button(void *arg)
{
    static int held;
    held = gpio_get_level(BUTTON) ? 0 : held + 1;
    if (held == 50) {  // once per press
        ESP_LOGI(TAG, "forget the phone: %s", esp_err_to_name(pocketnic_forget_phone()));
    }
}

static void start_button(void)
{
    gpio_config_t pin = {.pin_bit_mask = 1ULL << BUTTON, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    ESP_ERROR_CHECK(gpio_config(&pin));
    esp_timer_create_args_t args = {.callback = check_button, .name = "button"};
    esp_timer_handle_t timer;
    ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer, 100 * 1000));
}

// Certificates are checked against the real date.
static bool clock_is_set(void)
{
    static bool set;
    if (!set) {
        esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("time.apple.com");
        esp_netif_sntp_init(&cfg);
        set = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000)) == ESP_OK;
        esp_netif_sntp_deinit();
    }
    return set;
}

static void open_page(void)
{
    esp_http_client_config_t cfg = {.url = "https://api.github.com/zen", .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 15000};
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    esp_err_t err = esp_http_client_perform(client);
    ESP_LOGI(TAG, "%s, HTTP status %d", esp_err_to_name(err), esp_http_client_get_status_code(client));
    pocketnic_report_http(client, err, 1, 1);  // a failure shows up in the app's Developer mode
    esp_http_client_cleanup(client);
}

// ESP32-P4 borrows Bluetooth from the ESP32-C6 next to it.
static void start_radio(void)
{
#if CONFIG_IDF_TARGET_ESP32P4
    ESP_ERROR_CHECK(esp_hosted_init());
    ESP_ERROR_CHECK(esp_hosted_connect_to_slave());
    ESP_ERROR_CHECK(esp_hosted_bt_controller_init());
    ESP_ERROR_CHECK(esp_hosted_bt_controller_enable());
#endif
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    start_radio();
    pocketnic_config_t cfg = POCKETNIC_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(pocketnic_start(&cfg));
    start_button();

    while (true) {
        pocketnic_status_t status;
        pocketnic_get_status(&status);
        if (!status.up) {
            ESP_LOGI(TAG, "%s", status.paired ? "waiting for the phone" : "add this device in the PocketNIC app");
        } else if (clock_is_set()) {
            open_page();
        }
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}
