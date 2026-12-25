# PocketNIC

A network interface for the ESP32-S3 whose internet connection is a phone over Bluetooth LE. Ordinary ESP-IDF code (`esp_http_client`, sockets, SNTP) runs unchanged. TLS ends on the board, so the phone cannot read HTTPS traffic.

> **Early development. The Bluetooth link has no pairing or encryption yet:** any nearby device can connect to the board. Do not use it in a product.

This repository holds the ESP32 component and the link protocol. The phone side is a separate app, which is not available yet.

## Use

```c
#include "pocketnic.h"

// After nvs_flash_init(), esp_netif_init() and esp_event_loop_create_default():
pocketnic_config_t cfg = POCKETNIC_CONFIG_DEFAULT();
ESP_ERROR_CHECK(pocketnic_start(&cfg));
// Wait for POCKETNIC_EVENT_UP, then use the network as usual.
```

Requires ESP-IDF 6.0 with NimBLE; see [`sdkconfig.defaults`](firmware/examples/https_over_ble/sdkconfig.defaults). PSRAM is not needed.

```bash
cd firmware/examples/https_over_ble
idf.py build flash monitor
```

## Contents

| Path | Contents |
|---|---|
| `firmware/components/pocketnic` | ESP-IDF component |
| `firmware/examples/https_over_ble` | HTTPS and SNTP with Wi-Fi never started |
| `docs/link-protocol.md` | protocol between board and phone |
| `tools/test.sh` | host tests, no hardware needed |
| `tools/net_test.py` | runs checks on a real board over USB |

## Measured on an ESP32-S3

| | |
|---|---|
| Download speed | about 22 KiB/s, not tuned |
| HTTPS request, 6.5 KB, new connection | 1.2 to 2.1 s |
| Free internal RAM, lowest point during TLS | 196 KB |

Not tested yet: WebSocket and MQTT clients, Wi-Fi and Bluetooth together, other ESP32 chips.

## License

Apache-2.0
