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
- answers and chats from the AI inside the iPhone, speech to text and text to speech, without a server or an API key, see [Use the iPhone's AI and voice](docs/questions.md)
- your own settings page in the app, without writing an app, see [Settings in the app](docs/settings.md)
- notifications from your device on the phone, without a server, see [Notifications](docs/notifications.md)
- temperature, humidity or anything else your device measures, shown in the app, see [Sensors](docs/sensors.md)
- Wi-Fi setup in the app, for devices without a screen, see [Wi-Fi](docs/wifi.md)
- HTTPS, secure WebSocket (WSS), MQTT over TLS, and SNTP
- stays online all night
- a locked phone: requests go through even after 15 minutes of silence
- reconnecting by itself after the board restarts
- one owner: the board pairs with one phone and refuses others

AI, voice, notifications, sensors, Wi-Fi setup and the clock are optional: what you do not call is not built into your firmware.

## Privacy

HTTPS, WSS and MQTT over TLS are encrypted between your board and the server. The phone passes the data on but cannot read it. It can see which servers the board talks to, and it can read anything you send without TLS.

The Bluetooth connection is encrypted as well:

- The board belongs to the first phone that pairs with it and refuses every other phone until its owner resets it. Older, weaker pairing methods are refused.
- The board carries data only over an encrypted connection to that phone.
- Do the very first pairing in a place you trust. It has no code to compare, so an attacker right next to you could interfere at that moment.
- `CONFIG_POCKETNIC_INSECURE_NO_PAIRING` turns this protection off for automated tests. Never use it in a product.

## Add it to your project

You need ESP-IDF 6.0, or 5.5.5 and newer, and an ESP32-S3, C5 or C6. PSRAM is not needed. For an ESP32-P4 or Arduino, see [Use the driver](docs/driver.md#esp32-p4).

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
   # For HTTPS to Google, Cloudflare, OpenAI and others. Together with
   # CONFIG_MBEDTLS_HAVE_TIME_DATE it needs ESP-IDF 6.0.3 or later.
   CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY=y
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

Set the clock before your first TLS connection if you check certificate dates: let the [phone set it](docs/clock.md), or use SNTP as in the [example](firmware/examples/client_suite/main/main.c).

## Documentation

| | |
|---|---|
| [Use the driver](docs/driver.md) | open connections, battery, errors, changing the phone, ESP32-P4, Arduino |
| [Use the iPhone's AI and voice](docs/questions.md) | ask the language model of the phone, keep chats, understand speech, speak |
| [Settings in the app](docs/settings.md) | give your device a name, a look, a battery level and its own settings page, without writing an app |
| [Share from the phone](docs/sharing.md) | receive links, texts and pictures from the share menu of any app |
| [Wi-Fi](docs/wifi.md) | use Wi-Fi and the phone together, let the user choose the network in the app |
| [Notifications](docs/notifications.md) | show a notification on the phone, without a server |
| [Sensors](docs/sensors.md) | show what your device measures in the app |
| [Clock](docs/clock.md) | the phone sets the time and the time zone |
| [Switch your project from Wi-Fi](docs/switch-from-wifi.md) | what to change in a Wi-Fi project |

## Voice chat with AI

OpenAI's voice library for ESP32, [openai-live-esp32](https://github.com/openai/openai-live-esp32), works through PocketNIC.

1. Use [this copy](https://github.com/inlanger/openai-live-esp32/tree/fix/default-network-interface) of the library. The original supports only Wi-Fi until OpenAI accepts [our fix](https://github.com/openai/openai-live-esp32/pull/69).
2. Call `live_esp32_start()` after `POCKETNIC_EVENT_UP`.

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
- A locked phone loses open connections after about 10 quiet seconds, see [Keep a connection open](docs/driver.md#keep-a-connection-open).

## Do you make hardware?

We're happy to team up with makers of wearables and other devices, from the first prototype to the product in the shop. [Let's talk](https://pocketnic.dev/#partners).

## In this repository

| Path | Contents |
|---|---|
| [`firmware/components/pocketnic`](firmware/components/pocketnic) | the ESP-IDF component, also an Arduino library |
| [`examples/https_request`](firmware/components/pocketnic/examples/https_request) in it | the smallest complete program |
| [`firmware/examples/client_suite`](firmware/examples/client_suite) | the example above |
| [`firmware/examples/desk_friend`](firmware/examples/desk_friend) | a device with a face, settings and Wi-Fi in the app |
| [`docs`](docs) | the documentation |
| `tools/test.sh` | tests that run without a board |
| `tools/net_test.py` | checks a real board over USB |
| `tools/soak_test.py` | long runs: random requests, leaving and coming back |
| `tools/arduino_test` | test program for Arduino builds |
| `tools/test_ap` | turns a second board into Wi-Fi without internet |

## License

The code in this repository: [Apache-2.0](LICENSE). The iPhone app is a separate product and is not open source.

PocketNIC is a name of Go Wombat OÜ. The licence does not cover the name or the logo. You may say that your device works with PocketNIC, but do not use the name or the logo for your own app or product.
