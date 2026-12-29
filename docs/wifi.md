# Wi-Fi

Your device can use Wi-Fi at home and the phone everywhere else.

## Use Wi-Fi and the phone together

```mermaid
flowchart TD
    A[Your code opens a connection] --> B{Wi-Fi connected?}
    B -- yes --> C{Internet check passed?<br/>optional, see below}
    C -- yes, or check not used --> W[Wi-Fi router] --> I((Internet))
    B -- no --> D{Paired phone nearby<br/>and online?}
    C -- no --> D
    D -- yes --> P[Phone over Bluetooth] --> I
    D -- no --> E[The connection fails,<br/>your code tries again later]
```

Start Wi-Fi as usual. New connections use Wi-Fi while it is up and the phone otherwise. In `sdkconfig.defaults`, add:

```ini
CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF=y
```

**Coming home.** ESP-IDF does not look for a lost Wi-Fi network by itself; your code calls `esp_wifi_connect()` again. Do that with growing pauses, or the radio never rests while the device is away. [`wifi.c`](../firmware/examples/client_suite/main/wifi.c) in the example is ready to copy:

| Without Wi-Fi for | Pause between searches |
|---|---|
| up to 1 minute | 10 seconds |
| up to 10 minutes | 1 minute |
| longer | 5 minutes |

So a device that comes home is back on Wi-Fi within about 5 minutes, and uses the phone until then.

**Wi-Fi without internet.** ESP-IDF does not notice Wi-Fi that is connected but has no internet. To leave such a network, name a server that your device needs anyway:

```c
#include "pocketnic_route.h"

pocketnic_route_config_t route = POCKETNIC_ROUTE_CONFIG("api.example.com", 443);
ESP_ERROR_CHECK(pocketnic_route_start(&route));
```

The board then opens a connection to that server now and then. After 3 failures in a row, which takes about 25 seconds, it uses the phone, and it goes back when Wi-Fi works again. Connections that are already open do not move.

## Let the user choose the network in the app

For a device without a screen or keys. One line, and the app shows a "Wi-Fi" row on the page of your device:

> Not in the TestFlight app yet. It comes with the next version.

```c
#include "pocketnic_wifi.h"

ESP_ERROR_CHECK(pocketnic_wifi_start());
```

The user sees the networks around the device, picks one and types the password.

- Without this call the app shows no Wi-Fi, and none of this code is in your program.
- Do not call it if your program manages Wi-Fi itself.
- A new network is stored only after it has worked. Up to 4 are kept.
- The passwords are in NVS. They are only secret if you turn on NVS or flash encryption.
- Away from home the device looks for its networks less and less often, down to every 5 minutes.
- Set `CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF=y`, as [above](#use-wi-fi-and-the-phone-together).
