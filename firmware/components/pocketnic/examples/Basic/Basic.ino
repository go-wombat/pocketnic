// Opens a web page through a paired iPhone. The PocketNIC app does the pairing.
#include <HTTPClient.h>
#include <Network.h>
#include <pocketnic.h>

// The certificates that come with the ESP32 core.
extern const uint8_t bundleStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t bundleEnd[] asm("_binary_x509_crt_bundle_end");

void setup() {
  Serial.begin(115200);
  Network.begin();
  pocketnic_config_t config = POCKETNIC_CONFIG_DEFAULT();
  config.device_name = "MyPet";  // at most 8 bytes
  ESP_ERROR_CHECK(pocketnic_start(&config));
}

void loop() {
  pocketnic_status_t status;
  pocketnic_get_status(&status);
  if (status.up) {
    // Certificates are checked against the real date.
    if (time(nullptr) < 1700000000) {
      configTime(0, 0, "time.apple.com");
      for (int i = 0; i < 50 && time(nullptr) < 1700000000; i++) delay(100);
    }
    NetworkClientSecure client;
    client.setCACertBundle(bundleStart, bundleEnd - bundleStart);
    HTTPClient http;
    http.begin(client, "https://api.github.com/zen");
    int code = http.GET();
    Serial.printf("%d %s\n", code, code > 0 ? http.getString().c_str() : http.errorToString(code).c_str());
  }
  delay(10000);
}
