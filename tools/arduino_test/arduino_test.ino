// Test program for PocketNIC in an Arduino build, driven over the serial port.
//   start | stop | forget | status | reset
//   other [N]     N times: stop, Arduino's own BLE library, start
//   fill          other Bluetooth code stores 4 keys in the shared store, start again
//   store         tries to put a legacy key and a stranger into PocketNIC's store
//   get URL       one HTTPS request
//   wifi SSID<TAB>PASSWORD | wifi off | scan
//   sleep S N 0|1 N deep sleeps of S seconds, 1: with pocketnic_stop() before
//   slept         the results. Leave the port closed meanwhile: opening it can restart the board
#include <BLEDevice.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_sleep.h>
#include <host/ble_hs.h>
#include <pocketnic.h>

static const int MOST = 40;
RTC_DATA_ATTR static int sleepSeconds, sleepsLeft, sleepsDone;
RTC_DATA_ATTR static bool sleepStops;
RTC_DATA_ATTR static int32_t upMs[MOST], getMs[MOST];
static volatile uint32_t upAt;
static uint32_t startAt;

static void onNic(void *, esp_event_base_t, int32_t id, void *) {
  if (id == POCKETNIC_EVENT_UP) upAt = millis();
  Serial.printf("%s,%lu\n", id == POCKETNIC_EVENT_UP ? "UP" : "DOWN", (unsigned long)(millis() - startAt));
}

static void onNet(arduino_event_id_t id) { Serial.printf("NET,%s\n", Network.eventName(id)); }

static esp_err_t start() {
  pocketnic_config_t config = POCKETNIC_CONFIG_DEFAULT();
  config.device_name = "Arduino";
  upAt = 0;
  startAt = millis();
  esp_err_t err = pocketnic_start(&config);
  if (err) Serial.printf("START,%s\n", esp_err_to_name(err));
  return err;
}

static bool waitUp(uint32_t ms) {
  while (!upAt && millis() - startAt < ms) delay(5);
  return upAt;
}

static int get(const char *url) {
  esp_http_client_config_t c = {};
  c.url = url;
  c.crt_bundle_attach = esp_crt_bundle_attach;
  c.timeout_ms = 15000;
  uint32_t t = millis();
  esp_http_client_handle_t h = esp_http_client_init(&c);
  esp_err_t err = esp_http_client_perform(h);
  int status = esp_http_client_get_status_code(h);
  int tls = 0;
  esp_http_client_get_and_clear_last_tls_error(h, &tls, nullptr);
  esp_http_client_cleanup(h);
  Serial.printf("GET,%s,%d,%lu,tls=-0x%x,largest=%u\n", esp_err_to_name(err), status, (unsigned long)(millis() - t), -tls,
                (unsigned)ESP.getMaxAllocHeap());
  return err == ESP_OK ? (int)(millis() - t) : -1;
}

static void status() {
  pocketnic_status_t s;
  pocketnic_get_status(&s);
  esp_netif_dns_info_t dns = {};
  esp_netif_get_dns_info(pocketnic_netif(), ESP_NETIF_DNS_MAIN, &dns);
  esp_netif_t *d = esp_netif_get_default_netif();
  // Whether the DNS server in use is the phone's; a home network's address is not printed.
  const char *whose = !dns.ip.u_addr.ip4.addr ? "none" : dns.ip.u_addr.ip4.addr == s.dns.addr ? "phone" : "other";
  Serial.printf("STATUS,up=%d,paired=%d,encrypted=%d,default=%s,dns=%s,wifi=%d,heap=%u,min=%u\n", s.up, s.paired, s.encrypted,
                d ? esp_netif_get_desc(d) : "none", whose, WiFi.status() == WL_CONNECTED, (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getMinFreeHeap());
}

static struct ble_store_value_sec key(uint8_t n, bool sc) {
  struct ble_store_value_sec v = {};
  v.peer_addr.type = BLE_ADDR_PUBLIC;
  memset(v.peer_addr.val, n, 6);
  v.key_size = 16;
  v.ltk_present = 1;
  memset(v.ltk, n, 16);
  v.sc = sc;
  return v;
}

static bool other(bool fill) {
  bool ok = pocketnic_stop() == ESP_OK && BLEDevice::init("Sticky");
  int keys = -1;
  if (ok) {
    BLEDevice::setMTU(185);
    BLEDevice::createClient();
    BLEDevice::getScan()->start(1);
    for (uint8_t n = 1; fill && n <= 4; n++) {
      struct ble_store_value_sec v = key(n, true);
      ble_store_write_our_sec(&v);
      ble_store_write_peer_sec(&v);
    }
    ble_store_util_count(BLE_STORE_OBJ_TYPE_PEER_SEC, &keys);
    BLEDevice::deinit(false);
  }
  esp_err_t err = start();
  bool up = err == ESP_OK && waitUp(30000);
  Serial.printf("OTHER,%s,shared_keys=%d,up=%ld,heap=%u\n", ok && up ? "ok" : "FAIL", keys, up ? (long)(upAt - startAt) : -1L,
                (unsigned)ESP.getFreeHeap());
  return ok && up;
}

static void store() {
  struct ble_store_value_sec legacy = key(7, false), stranger = key(8, true);
  int before = 0, after = 0;
  ble_store_util_count(BLE_STORE_OBJ_TYPE_PEER_SEC, &before);
  int a = ble_store_write_our_sec(&legacy), b = ble_store_write_peer_sec(&legacy);
  // A stranger is only tried while there is an owner: without one it would become the owner.
  int c = before ? ble_store_write_our_sec(&stranger) : -1, d = before ? ble_store_write_peer_sec(&stranger) : -1;
  int e = ble_store_util_delete_oldest_peer();
  ble_store_util_count(BLE_STORE_OBJ_TYPE_PEER_SEC, &after);
  Serial.printf("STORE,%s,legacy=%d/%d,stranger=%d/%d,oldest=%d,keys=%d->%d\n", a && b && c && d && before == after ? "ok" : "FAIL",
                a, b, c, d, e, before, after);
}

static void nap() {
  if (sleepStops) pocketnic_stop();
  Serial.flush();
  esp_deep_sleep((uint64_t)sleepSeconds * 1000000);
}

static void afterSleep() {
  bool up = waitUp(40000);
  if (sleepsDone < MOST) {
    upMs[sleepsDone] = up ? (int32_t)(upAt - startAt) : -1;
    getMs[sleepsDone] = up ? get("https://api.github.com/zen") : -1;
  }
  sleepsDone++;
  if (--sleepsLeft > 0) nap();
  String result = "SLEEP,stop=" + String(sleepStops) + ",seconds=" + String(sleepSeconds);
  for (int i = 0; i < sleepsDone && i < MOST; i++) result += "," + String(upMs[i]) + "/" + String(getMs[i]);
  Preferences p;
  p.begin("test");
  p.putString("slept", result);
  p.end();
}

static void run(String line) {
  String rest = line.substring(line.indexOf(' ') + 1);
  if (line == "start") start();
  else if (line == "stop") Serial.printf("STOP,%s\n", esp_err_to_name(pocketnic_stop()));
  else if (line == "forget") Serial.printf("FORGET,%s\n", esp_err_to_name(pocketnic_forget_phone()));
  else if (line == "status") status();
  else if (line == "reset") ESP.restart();
  else if (line == "store") store();
  else if (line == "slept") {
    Preferences p;
    p.begin("test");
    Serial.println(p.getString("slept"));
    p.end();
  }
  else if (line == "fill") other(true);
  else if (line.startsWith("other")) {
    int n = max(1L, rest.toInt()), good = 0;
    for (int i = 0; i < n; i++) good += other(false);
    Serial.printf("OTHERS,%d/%d\n", good, n);
  } else if (line.startsWith("get ")) get(rest.c_str());
  else if (line == "scan") {
    Serial.printf("SCAN,%d\n", WiFi.scanNetworks());
    WiFi.scanDelete();
  }
  else if (line == "wifi off") WiFi.disconnect();
  else if (line.startsWith("wifi ")) {
    int tab = rest.indexOf('\t');
    WiFi.begin(rest.substring(0, tab).c_str(), rest.substring(tab + 1).c_str());
  } else if (line.startsWith("sleep ")) {
    int stops = 0;
    sscanf(rest.c_str(), "%d %d %d", &sleepSeconds, &sleepsLeft, &stops);
    sleepStops = stops;
    sleepsDone = 0;
    nap();
  }
}

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);
  Network.onEvent(onNet);
  esp_event_handler_register(POCKETNIC_EVENT, ESP_EVENT_ANY_ID, onNic, nullptr);
  start();
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER && sleepsLeft > 0) afterSleep();
}

void loop() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n') {
      run(line);
      line = "";
    } else {
      line += c;
    }
  }
  delay(5);
}
