# Use the driver

First [add PocketNIC to your project](../README.md#add-it-to-your-project). This page is about everything after that.

- [Keep a connection open](#keep-a-connection-open)
- [Save battery](#save-battery)
- [See errors without a cable](#see-errors-without-a-cable)
- [Change the phone](#change-the-phone)
- [Use Bluetooth for something else](#use-bluetooth-for-something-else)
- [ESP32-P4](#esp32-p4)
- [Arduino](#arduino)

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

1. Copy the lines of [`sdkconfig.sleep`](../firmware/examples/client_suite/sdkconfig.sleep) into your `sdkconfig.defaults`, then delete `sdkconfig` so that they are used. This also drops settings you made only in `menuconfig`, so note those first.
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

## Change the phone

The board stays with the first phone it paired with. To pair another one, hold the **BOOT** button for 5 seconds while one of the examples is running.

In your own firmware, call `pocketnic_forget_phone()`. Every device needs this, for example as a button: without it, a device removed from the app cannot be added again until its flash is erased. Offer it only to someone holding the device.

## Use Bluetooth for something else

PocketNIC needs Bluetooth for itself while it runs. Stop it when your device wants to talk to a sensor, a keyboard or another gadget, and start it again afterwards:

```c
pocketnic_stop();   // Bluetooth is yours now
// ... your own Bluetooth code, including its shutdown ...
pocketnic_start(&cfg);
```

This also works in turns with Arduino's `BLEDevice`. The phone's key has its own place in flash, so keys that your code stores or deletes do not affect it.

The phone stays paired and reconnects by itself. Connections through the phone end when you stop, Wi-Fi keeps working. `stop` also saves energy when the device needs no internet for a while.

## ESP32-P4

The ESP32-P4 has no radio of its own. On most boards an ESP32-C6 sits next to it, and PocketNIC uses the C6's Bluetooth through Espressif's [ESP-Hosted](https://github.com/espressif/esp-hosted-mcu). Tested on the Waveshare ESP32-P4-WIFI6-Touch-LCD-4B with ESP-IDF 6.0.2.

1. The C6 needs the ESP-Hosted firmware with Bluetooth, in the same version as in your project. We used 2.12.11.
2. Copy [`sdkconfig.defaults.esp32p4`](../firmware/components/pocketnic/examples/https_request/sdkconfig.defaults.esp32p4) into your project, and the two `espressif/` dependencies from the example's [`idf_component.yml`](../firmware/components/pocketnic/examples/https_request/main/idf_component.yml).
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

## Arduino

You need the ESP32 core 3.3 and an ESP32-S3 or C5. Copy the folder [`firmware/components/pocketnic`](../firmware/components/pocketnic) into your Arduino `libraries` folder as `PocketNIC`, then open **File > Examples > PocketNIC > Basic**. Choose a partition scheme with at least 2 MB for the program, such as **Huge APP**.

Wi-Fi in the same sketch works as usual. The core has a single DNS server for all connections, and `WiFi.begin()` clears it on every attempt. PocketNIC puts the right one back within a second.
