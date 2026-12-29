# PocketNIC

Your ESP32 goes online through the iPhone in your pocket when there is no Wi-Fi. It adds a network interface over Bluetooth LE, so your HTTPS, WebSocket and MQTT code stays as it is.

You need the PocketNIC app on the iPhone, which is **coming soon to the App Store**, and an ESP32-S3, C5 or C6. An ESP32-P4 works too, with [a few more steps](https://github.com/go-wombat/pocketnic/blob/main/docs/driver.md#esp32-p4).

```c
#include "pocketnic.h"

// After nvs_flash_init(), esp_netif_init() and esp_event_loop_create_default():
pocketnic_config_t cfg = POCKETNIC_CONFIG_DEFAULT();
ESP_ERROR_CHECK(pocketnic_start(&cfg));
// POCKETNIC_EVENT_UP: online. Sockets now use the phone if there is nothing better.
```

In `sdkconfig.defaults`:

```ini
CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y
CONFIG_BT_ENABLED=y
CONFIG_BT_BLUEDROID_ENABLED=n
CONFIG_BT_NIMBLE_ENABLED=y
CONFIG_BT_NIMBLE_NVS_PERSIST=y
CONFIG_BT_NIMBLE_SM_LEGACY=n
# With Wi-Fi as well:
CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF=y
```

- **Change the phone:** the device stays with the first phone that pairs with it. Give it a button that calls `pocketnic_forget_phone()`, as the examples do. Without one, only erasing the flash helps.
- **Examples:** `examples/https_request` for ESP-IDF, `examples/Basic` for Arduino.
- **Everything else**, such as Wi-Fi and phone together, open connections, privacy and limits: [the project's page](https://github.com/go-wombat/pocketnic#readme).
