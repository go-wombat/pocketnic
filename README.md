# PocketNIC

![Your ESP32 gadget stays online when you leave home. No Wi-Fi around? It uses the iPhone in your pocket.](docs/banner.png)

**Wi-Fi stays home. Your gadget doesn't.**

PocketNIC puts your ESP32 online through the iPhone in your pocket. In the car, on the train, up a mountain: if your phone is online, so is your gadget. Your HTTPS, WebSocket and MQTT code stays as it is, and at home the gadget can keep using Wi-Fi.

1. [Add PocketNIC](#add-it-to-your-project) to your ESP32 project.
2. Get the [iPhone app](https://testflight.apple.com/join/XjnvETvM) (free beta) and pair it once.
3. Put the phone in your pocket and go.

**[pocketnic.dev](https://pocketnic.dev)**: see how it works.

## Why not just use the hotspot?

| Where | With Wi-Fi | With PocketNIC |
|---|---|---|
| In the car | Wireless CarPlay takes the iPhone's Wi-Fi, so the hotspot has to go | Runs over Bluetooth and leaves CarPlay alone |
| In your pocket | Lock the iPhone, and its hotspot soon hides | Works with the phone locked |
| In a hotel or on a train | The Wi-Fi wants a tap on "I agree" | Goes through your phone, nothing to accept |
| At a friend's place | New Wi-Fi, new password | Pairs once, never asks for a password |

No SIM card and no server of ours in between.

**New for ESP32.** Chips like the ESP32-S3, C5 and C6 cannot use a phone's Bluetooth hotspot, because their radio does not support it. Other projects stop halfway: you write the phone app yourself, or rewrite your requests for their library. PocketNIC is the whole thing, a driver for the board and an app for the iPhone. It is the first to put these chips online through an iPhone, locked in your pocket, with the code you already have.

```text
your code -> lwIP -> PocketNIC == encrypted Bluetooth LE ==> phone -> internet
```

> **Your board needs the iPhone app to go online.** It is in open beta: [join on TestFlight](https://testflight.apple.com/join/XjnvETvM). Places are limited for now.

## What works

- live voice chat with AI, see [below](#voice-chat-with-ai)
- HTTPS, secure WebSocket (WSS), MQTT over TLS, and SNTP
- stays online all night
- a locked phone: requests go through even after 15 minutes of silence
- reconnecting by itself after the board restarts
- one owner: the board pairs with one phone and refuses others

## Privacy

HTTPS, WSS and MQTT over TLS are encrypted between your board and the server. The phone passes the data on but cannot read it. It can see which servers the board talks to, and it can read anything you send without TLS.

The Bluetooth connection is encrypted as well:

- The board belongs to the first phone that pairs with it and refuses every other phone until its owner resets it. Older, weaker pairing methods are refused.
- The board carries data only over an encrypted connection to that phone.
- Do the very first pairing in a place you trust. It has no code to compare, so an attacker right next to you could interfere at that moment.
- `CONFIG_POCKETNIC_INSECURE_NO_PAIRING` turns this protection off for automated tests. Never use it in a product.

## Add it to your project

You need ESP-IDF 6.0, or 5.5.5 and newer, and an ESP32-S3, C5 or C6. PSRAM is not needed. For an ESP32-P4, see [below](#esp32-p4).

1. In `main/idf_component.yml`:

   ```yaml
   dependencies:
     pocketnic:
       git: https://github.com/go-wombat/pocketnic.git
       path: firmware/components/pocketnic
   ```

2. In `sdkconfig.defaults`:

   ```ini
   CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y
   CONFIG_BT_ENABLED=y
   CONFIG_BT_BLUEDROID_ENABLED=n
   CONFIG_BT_NIMBLE_ENABLED=y
   CONFIG_BT_NIMBLE_NVS_PERSIST=y
   CONFIG_BT_NIMBLE_SM_LEGACY=n
   ```

3. In your code:

   ```c
   #include "esp_event.h"
   #include "esp_netif.h"
   #include "nvs_flash.h"
   #include "pocketnic.h"

   static void on_up(void *arg, esp_event_base_t base, int32_t id, void *data)
   {
       // Online. Tell your own task to start its requests; do not block here.
   }

   void app_main(void)
   {
       ESP_ERROR_CHECK(nvs_flash_init());
       ESP_ERROR_CHECK(esp_netif_init());
       ESP_ERROR_CHECK(esp_event_loop_create_default());
       ESP_ERROR_CHECK(esp_event_handler_register(POCKETNIC_EVENT, POCKETNIC_EVENT_UP, on_up, NULL));

       pocketnic_config_t cfg = POCKETNIC_CONFIG_DEFAULT();
       ESP_ERROR_CHECK(pocketnic_start(&cfg));
   }
   ```

Set the clock with SNTP before your first TLS connection if you check certificate dates. The [example](firmware/examples/client_suite/main/main.c) shows how.

### ESP32-P4

The ESP32-P4 has no radio of its own. On most boards an ESP32-C6 sits next to it, and PocketNIC uses the C6's Bluetooth through Espressif's [ESP-Hosted](https://github.com/espressif/esp-hosted-mcu). Tested on the Waveshare ESP32-P4-WIFI6-Touch-LCD-4B with ESP-IDF 6.0.2.

1. The C6 needs the ESP-Hosted firmware with Bluetooth, in the same version as in your project. We used 2.12.11.
2. Copy [`sdkconfig.defaults.esp32p4`](firmware/components/pocketnic/examples/https_request/sdkconfig.defaults.esp32p4) into your project, and the two `espressif/` dependencies from the example's [`idf_component.yml`](firmware/components/pocketnic/examples/https_request/main/idf_component.yml).
3. Start the C6's Bluetooth before PocketNIC:

   ```c
   #include "esp_hosted.h"

   ESP_ERROR_CHECK(esp_hosted_init());
   ESP_ERROR_CHECK(esp_hosted_connect_to_slave());
   ESP_ERROR_CHECK(esp_hosted_bt_controller_init());
   ESP_ERROR_CHECK(esp_hosted_bt_controller_enable());
   ESP_ERROR_CHECK(pocketnic_start(&cfg));
   ```

**Use ESP-IDF 5.5.6, 6.0.3, 6.1.1 or newer if you can.** Versions 5.5.5, 6.0.2 and 6.1 have [a bug](https://github.com/espressif/esp-idf/issues/19002) that computes a wrong pairing key on the ESP32-P4, and the iPhone says "Cannot Add Accessory". On these versions PocketNIC turns on `CONFIG_BT_NIMBLE_CRYPTO_STACK_MBEDTLS`, which avoids it for all Bluetooth code in your project. The encryption stays the same.

### Arduino

You need the ESP32 core 3.3 and an ESP32-S3 or C5. Copy the folder [`firmware/components/pocketnic`](firmware/components/pocketnic) into your Arduino `libraries` folder as `PocketNIC`, then open **File > Examples > PocketNIC > Basic**. Choose a partition scheme with at least 2 MB for the program, such as **Huge APP**.

Wi-Fi in the same sketch works as usual. The core has a single DNS server for all connections, and `WiFi.begin()` clears it on every attempt. PocketNIC puts the right one back within a second.

Already have a project on Wi-Fi? See [Switch your project from Wi-Fi](docs/switch-from-wifi.md).

## Voice chat with AI

OpenAI's voice library for ESP32, [openai-live-esp32](https://github.com/openai/openai-live-esp32), works through PocketNIC. We tested it with a live conversation.

1. Use [this copy](https://github.com/inlanger/openai-live-esp32/tree/fix/default-network-interface) of the library. The original supports only Wi-Fi until OpenAI accepts [our fix](https://github.com/openai/openai-live-esp32/pull/69).
2. In `sdkconfig.defaults`, add the line below. Without it the board rejects OpenAI's certificate.

   ```ini
   CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY=y
   ```

3. Call `live_esp32_start()` after `POCKETNIC_EVENT_UP`.

## Keep a connection open

When the phone is locked and there is no traffic for about 10 seconds, iOS pauses the app. Open connections are then lost. This is how to deal with it:

- **Requests from the board** are not affected. They wake the app.
- **To receive messages at any time**, set a short keep-alive. For MQTT, use 16 seconds or less:

  ```c
  esp_mqtt_client_config_t cfg = { .session.keepalive = 15, /* ... */ };
  ```

  This costs battery on both sides.
- **If a delay is fine**, connect, ask for news and disconnect. That needs the least energy.

## Save battery

While there is no traffic, the board answers the phone about once a second. It can sleep in between: on the ESP32-S3 it was asleep for 92% of the quiet time. Sleep is off by default. To switch it on:

1. Copy the lines of [`sdkconfig.sleep`](firmware/examples/client_suite/sdkconfig.sleep) into your `sdkconfig.defaults`, then delete `sdkconfig` so that they are used. This also drops settings you made only in `menuconfig`, so note those first.
2. Allow light sleep in your code, before `pocketnic_start()`:

   ```c
   #include "esp_pm.h"  // needs esp_pm in your REQUIRES

   esp_pm_config_t pm = {
       .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
       .min_freq_mhz = CONFIG_XTAL_FREQ,
       .light_sleep_enable = true,
   };
   ESP_ERROR_CHECK(esp_pm_configure(&pm));
   ```

- Sleep with a phone connected is tested on the ESP32-S3.
- A board with a 32 kHz crystal sleeps deeper. Choose that crystal as the Bluetooth clock instead of the main one.
- The USB port can disappear while the board sleeps. Reset the board to get it back.
- If your device has nothing to do for longer, call `pocketnic_stop()` and use deep sleep. After waking up, it is back online in about a second.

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

**Coming home.** ESP-IDF does not look for a lost Wi-Fi network by itself; your code calls `esp_wifi_connect()` again. Do that with growing pauses, or the radio never rests while the device is away. [`wifi.c`](firmware/examples/client_suite/main/wifi.c) in the example is ready to copy:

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

## Try the example

```bash
git clone https://github.com/go-wombat/pocketnic.git
cd pocketnic/firmware/examples/client_suite
idf.py set-target esp32s3
idf.py build flash monitor
```

For an ESP32-C5, use `set-target esp32c5`. The S3 settings are for a board with 16 MB of flash; change `CONFIG_ESPTOOLPY_FLASHSIZE` for others. Type a command in the monitor:

| Command | What it does |
|---|---|
| `status` | shows connection, pairing and memory |
| `sntp time.apple.com` | sets the clock; run it first |
| `get https://api.github.com/zen` | makes an HTTPS request |
| `ws wss://echo.websocket.org/ 10 64 0` | sends 10 WebSocket messages of 64 bytes and checks the replies |
| `mqtt mqtts://broker.emqx.io:8883 10 64 0` | does the same over MQTT |
| `post https://postman-echo.com/post 1000` | sends 1000 bytes and checks that they arrived |
| `listen mqtts://broker.emqx.io:8883 15` | waits for an MQTT message from someone else |
| `away 20` | restarts with the radio off for 20 seconds |
| `route api.github.com 443 30` | leaves Wi-Fi when it cannot reach this server |
| `stop`, `start` | switches PocketNIC and Bluetooth off and on |
| `forget` | forgets the paired phone |

## Name, look and settings in the app

Your device can tell the app what it is and which settings it has. The app draws the settings, so you need no app and no web page of your own. Everything is optional.

```c
static pocketnic_setting_t settings[] = {
    {.type = POCKETNIC_CHOICE, .label = "Face", .group = "Look", .options = "Cat|Dog|Robot"},
    {.type = POCKETNIC_NUMBER, .label = "Brightness", .group = "Look", .value = 60, .min = 0, .max = 100, .step = 5, .unit = "%"},
    {.type = POCKETNIC_SWITCH, .label = "Sound", .value = 1},
    {.type = POCKETNIC_BUTTON, .label = "Find it", .options = "Beep"},
};

static const char *on_change(size_t index, int32_t value)
{
    if (index == 1 && value > 30 && battery_is_low()) {
        return "Battery is low";  // the app shows this, and the old value stays
    }
    apply_and_save(index, value);
    return NULL;
}

static const pocketnic_card_t card = {
    .name = "Mochi", .maker = "Tiny Pets Lab", .kind = "pet", .color = 0xFF9500,
    .settings = settings, .settings_count = 4, .on_change = on_change,
};

pocketnic_config_t config = POCKETNIC_CONFIG_DEFAULT();
config.card = &card;
pocketnic_start(&config);
```

- `kind` picks the drawing: `pet`, `keychain`, `watch`, `display` or `sensor`.
- PocketNIC keeps `settings[].value` up to date, but does not store it. Save it in `on_change` and load it before `pocketnic_start()`.
- If a value changes on the device itself, call `pocketnic_set_value(index, value)`.
- Up to 32 settings. Keep labels under 32 characters. All of it together may take 2 KB; if it does not fit, `pocketnic_start()` returns an error.
- `on_change` runs in PocketNIC's own task. Be quick there, and give long work to a task of yours.

## Let people choose their Wi-Fi in the app

For a device without a screen or keys. One line, and the app shows a "Wi-Fi" row in the settings of your device:

```c
#include "pocketnic_wifi.h"

ESP_ERROR_CHECK(pocketnic_wifi_start());
```

The device sends the networks it sees, the user picks one and types the password. In the EU, on iOS 26.5 or later, the iPhone can also hand over its own networks, without a password.

- This is optional. Without the call the app shows no Wi-Fi, and none of this code is in your program.
- Do not call it if your program manages Wi-Fi itself.
- A new network is stored only after it has worked. Up to 4 are kept.
- The passwords are in NVS. They are only secret if you turn on NVS or flash encryption.
- Away from home the device looks for its networks less and less often, down to every 5 minutes.
- Set `CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF=y`, as in [Use Wi-Fi and the phone together](#use-wi-fi-and-the-phone-together).

## See errors without a cable

The app has a Developer mode with a live log. PocketNIC reports Bluetooth trouble, damaged or lost packets, and crashes by itself. Add one line to see failed requests, HTTP errors and retries:

```c
#include "pocketnic_http.h"  // needs esp_http_client in your REQUIRES

for (int i = 1; i <= 3; i++) {
    esp_err_t err = esp_http_client_perform(client);
    bool ok = err == ESP_OK && esp_http_client_get_status_code(client) < 400;
    pocketnic_report_http(client, err, i, 3);
    if (ok) break;
}
```

The log then shows lines such as `api.example.com: HTTP error 503, attempt 2 of 3`. Use `pocketnic_report()` for anything else:

```c
pocketnic_report(true, "Downloaded file is damaged: wrong checksum");
```

- Reports wait while the phone is away. The newest 12 are kept.
- Only the paired phone gets them, over the encrypted connection.
- Request reports contain the server name, never the path, because a path can hold secrets. In your own reports, leave out passwords, tokens and personal data.
- ESP-IDF does not always tell why a certificate was rejected. The report then lists the possible reasons.

## Use Bluetooth for something else

PocketNIC needs Bluetooth for itself while it runs. Stop it when your device wants to talk to a sensor, a keyboard or another gadget, and start it again afterwards:

```c
pocketnic_stop();   // Bluetooth is yours now
// ... your own Bluetooth code, including its shutdown ...
pocketnic_start(&cfg);
```

This also works in turns with Arduino's `BLEDevice`. The phone's key has its own place in flash, so keys that your code stores or deletes do not affect it.

The phone stays paired and reconnects by itself. Connections through the phone end when you stop, Wi-Fi keeps working. `stop` also saves energy when the device needs no internet for a while.

## Change the phone

The board stays with the first phone it paired with. To pair another one, hold the **BOOT** button for 5 seconds while one of the examples is running.

In your own firmware, call `pocketnic_forget_phone()`. Every device needs this, for example as a button: without it, a device removed from the app cannot be added again until its flash is erased. Offer it only to someone holding the device.

## Speed

| | |
|---|---|
| 76 KB download, new HTTPS connection | 1.9 to 2.3 s |
| Small HTTPS request, new connection | 2.3 to 2.9 s |
| WebSocket echo, 64 bytes | 0.15 to 0.3 s |
| MQTT echo, 64 bytes | 0.15 to 0.35 s |
| Free internal RAM, lowest point in the example | about 180 KB |

Most of a small request is the TLS setup, so keep a connection open if you send often.

## Limits

- IPv4 only on the board. Connections start from the board; nothing can connect to it from outside.
- Servers on the phone's local network cannot be reached.
- If the Bluetooth connection drops, open connections close. Your code has to connect again.
- A locked phone loses open connections after about 10 quiet seconds, see [above](#keep-a-connection-open).

## Do you make hardware?

We're happy to team up with makers of wearables and other devices, from the first prototype to the product in the shop. [Let's talk](https://pocketnic.dev/#partners).

## In this repository

| Path | Contents |
|---|---|
| [`firmware/components/pocketnic`](firmware/components/pocketnic) | the ESP-IDF component, also an Arduino library |
| [`examples/https_request`](firmware/components/pocketnic/examples/https_request) in it | the smallest complete program |
| [`firmware/examples/client_suite`](firmware/examples/client_suite) | the example above |
| [`docs/switch-from-wifi.md`](docs/switch-from-wifi.md) | what to change in a Wi-Fi project, and which libraries work |
| `tools/test.sh` | tests that run without a board |
| `tools/net_test.py` | checks a real board over USB |
| `tools/soak_test.py` | long runs: random requests, leaving and coming back |
| `tools/arduino_test` | test program for Arduino builds |
| `tools/test_ap` | turns a second board into Wi-Fi without internet |

## License

The code in this repository: [Apache-2.0](LICENSE). The iPhone app is a separate product and is not open source.

PocketNIC is a name of Go Wombat OÜ. The licence does not cover the name or the logo. You may say that your device works with PocketNIC, but do not use the name or the logo for your own app or product.
