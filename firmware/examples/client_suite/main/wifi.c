// Plain ESP-IDF Wi-Fi station. PocketNIC does not know about it: whichever interface
// is the default one carries new connections.
//
// Copy this into a device that leaves home: it looks for the network less and less
// often while it is away, so that the radio can rest. The phone carries the traffic
// meanwhile. ESP-IDF does not try again by itself.
#include "wifi.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"

static bool wanted;
static int64_t lost_us;  // since when there is no Wi-Fi, 0 while connected
static esp_timer_handle_t retry;

static int pause_s(void)
{
    int64_t away_s = (esp_timer_get_time() - lost_us) / 1000000;
    return away_s < 60 ? 10 : away_s < 600 ? 60 : 300;
}

static void on_retry(void *arg)
{
    if (wanted && lost_us) {
        esp_wifi_connect();
    }
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        printf("WIFI,up\n");
        lost_us = 0;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        lost_us = esp_timer_get_time();
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        printf("WIFI,down,%d\n", ((wifi_event_sta_disconnected_t *)data)->reason);
        if (!wanted) {
            return;
        }
        if (lost_us == 0) {  // it worked until now: try once more at once
            lost_us = esp_timer_get_time();
            esp_wifi_connect();
        } else {
            esp_timer_stop(retry);
            esp_timer_start_once(retry, pause_s() * 1000000ULL);
        }
    }
}

void wifi_on(const char *ssid, const char *password)
{
    static bool ready;
    wifi_off();  // a new name counts at once, without waiting for the next try
    if (!ready) {
        ready = true;
        esp_netif_create_default_wifi_sta();
        ESP_ERROR_CHECK(esp_timer_create(&(esp_timer_create_args_t){.callback = on_retry, .name = "wifi_retry"}, &retry));
        wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
        ESP_ERROR_CHECK(esp_wifi_init(&init));
        ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));  // the password is never saved
        ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL));
        ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL));
    }
    wifi_config_t c = {0};
    strlcpy((char *)c.sta.ssid, ssid, sizeof(c.sta.ssid));
    strlcpy((char *)c.sta.password, password, sizeof(c.sta.password));
    wanted = true;
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_config(WIFI_IF_STA, &c));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_start());
}

void wifi_off(void)
{
    wanted = false;
    if (retry) {
        esp_timer_stop(retry);
        esp_wifi_stop();
    }
}
