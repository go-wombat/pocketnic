// A Wi-Fi network without internet, to test pocketnic_route.h with a second board.
// Port 80 accepts connections, so a check of 192.168.4.1:80 succeeds.
// Prints "AP,<name>,<password>" every 2 s; the password is new after every restart.
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"

static void accept_all(void *arg)
{
    struct sockaddr_in any = {.sin_family = AF_INET, .sin_port = htons(80)};
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (bind(fd, (struct sockaddr *)&any, sizeof(any)) == 0 && listen(fd, 2) == 0) {
        while (true) {
            close(accept(fd, NULL, NULL));
        }
    }
    printf("cannot listen\n");
    vTaskDelete(NULL);
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    wifi_config_t c = {.ap = {.ssid = "pocketnic-no-internet", .channel = 6, .max_connection = 1,
                              .authmode = WIFI_AUTH_WPA2_PSK}};
    // Only random after the radio has started, so start it once before.
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    snprintf((char *)c.ap.password, sizeof(c.ap.password), "not-used-yet");
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &c));
    ESP_ERROR_CHECK(esp_wifi_start());
    snprintf((char *)c.ap.password, sizeof(c.ap.password), "%08lx%08lx", (unsigned long)esp_random(),
             (unsigned long)esp_random());
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &c));
    xTaskCreate(accept_all, "accept", 3072, NULL, 5, NULL);
    while (true) {
        printf("AP,%s,%s\n", (char *)c.ap.ssid, (char *)c.ap.password);
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
