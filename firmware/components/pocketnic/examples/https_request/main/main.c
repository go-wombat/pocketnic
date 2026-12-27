// SPDX-License-Identifier: Apache-2.0
// Opens a web page through a paired iPhone every 10 seconds.
#include <time.h>

#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "pocketnic_http.h"

static const char *TAG = "example";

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

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    pocketnic_config_t cfg = POCKETNIC_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(pocketnic_start(&cfg));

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
