# PocketNIC

A network interface for the ESP32-S3 whose internet connection is a phone over Bluetooth LE. Ordinary ESP-IDF code (`esp_http_client`, sockets, SNTP) runs unchanged. TLS ends on the board, so the phone cannot read HTTPS traffic.

> **Early development. Do not use it in a product.** The board pairs with one phone and encrypts the link. This works with an iPhone, and a second device was refused.

This repository holds the ESP32 component and the link protocol. The phone side is a separate app, which is not available yet.

## Use

```c
#include "pocketnic.h"

// After nvs_flash_init(), esp_netif_init() and esp_event_loop_create_default():
pocketnic_config_t cfg = POCKETNIC_CONFIG_DEFAULT();
ESP_ERROR_CHECK(pocketnic_start(&cfg));
// Wait for POCKETNIC_EVENT_UP, then use the network as usual.
```

Requires ESP-IDF 6.0 with NimBLE; see [`sdkconfig.defaults`](firmware/examples/client_suite/sdkconfig.defaults). PSRAM is not needed.

```bash
cd firmware/examples/client_suite
idf.py build flash monitor
```

## Change the phone

The board accepts only the phone it was paired with. In the example, hold the BOOT button for 5 seconds to forget that phone; the next one can then pair. In your own firmware, call `pocketnic_forget_phone()`, and only for someone holding the device.

## Contents

| Path | Contents |
|---|---|
| `firmware/components/pocketnic` | ESP-IDF component |
| `firmware/examples/client_suite` | HTTPS, WebSocket, MQTT and SNTP with Wi-Fi never started |
| `docs/link-protocol.md` | protocol between board and phone |
| `tools/test.sh` | host tests, no hardware needed |
| `tools/net_test.py` | runs checks on a real board over USB |

## Measured on an ESP32-S3

| | |
|---|---|
| Download speed | about 22 KiB/s, not tuned |
| HTTPS request, 6.5 KB, new connection | about 1.2 s; 2.9 s with ECDSA P-384 certificates |
| WebSocket echo, 100 B / 3000 B | 0.2 s / 0.5 s |
| MQTT echo, 100 B / 3000 B | 0.3 s / 0.5 to 0.7 s |
| Free internal RAM, lowest point | 180 KB |

Measured with a Mac as the gateway. Not tested yet: Wi-Fi and Bluetooth together, other ESP32 chips.

## License

Apache-2.0
