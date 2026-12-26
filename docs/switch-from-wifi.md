# Switch your project from Wi-Fi

Your HTTP, WebSocket, MQTT, SNTP and socket code stays as it is. Only the network start changes.

## What changes

```diff
  ESP_ERROR_CHECK(nvs_flash_init());
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
- esp_netif_create_default_wifi_sta();
- wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
- ESP_ERROR_CHECK(esp_wifi_init(&init));
- ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_online, NULL));
- ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi));
- ESP_ERROR_CHECK(esp_wifi_start());
+ ESP_ERROR_CHECK(esp_event_handler_register(POCKETNIC_EVENT, POCKETNIC_EVENT_UP, on_online, NULL));
+ pocketnic_config_t cfg = POCKETNIC_CONFIG_DEFAULT();
+ ESP_ERROR_CHECK(pocketnic_start(&cfg));
```

To keep Wi-Fi as well, only add the `+` lines. Also add the dependency and the settings from the [README](../README.md#add-it-to-your-project).

## What to check in your code

| If your code | then |
|---|---|
| waits for a Wi-Fi event before its first request | wait for `POCKETNIC_EVENT_UP` too |
| calls `esp_wifi_sta_get_ap_info()` to see if it is online | ask `esp_netif_get_default_netif()` instead |
| binds sockets to the Wi-Fi interface | remove that, or it never uses the phone |
| keeps MQTT or a WebSocket open | use a [short keep-alive](../README.md#keep-a-connection-open) and let it reconnect |
| repeats a failed write | make sure the server can recognise a repeat; an error does not mean that nothing arrived |
| accepts connections, uses mDNS or talks to devices at home | this does not work through the phone |

"Interface up" means that the phone is connected and has a network. It does not mean that your server answers, so keep handling errors.

## Tested libraries

On real boards, ESP-IDF 6.0.2, unmodified released libraries, encrypted link to an iPhone with iOS 27.3. "-" means not tested.

| Library | Through the phone | Phone locked, 15 min of silence before | After the board restarted | Wi-Fi with internet |
|---|---|---|---|---|
| `esp_http_client` (IDF 6.0.2), GET and POST | yes | yes, GET | yes | yes |
| `esp_websocket_client` 1.9.0 | yes | yes, new connection | yes | yes |
| `espressif/mqtt` 1.2.0 | yes | yes, new connection | yes | yes |
| SNTP (lwIP) | yes | - | yes | - |

Arduino: not tested.
