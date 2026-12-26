// Stock WebSocket and MQTT clients over PocketNIC. Each test opens a connection,
// sends messages one by one and checks that every one comes back unchanged. It
// then stays silent for `hold_s` seconds and repeats on the same connection.
#include "realtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "mqtt_client.h"
#include "pocketnic.h"

enum { OPEN = 1, ECHO = 2, LOST = 4, MAX = 4096, WAIT_MS = 20000 };

static struct {
    EventGroupHandle_t ev;
    char *sent, *got;
    size_t len, have;
    unsigned drops;
} t;

static void collect(const char *data, size_t n, size_t offset, size_t total)
{
    if (total != t.len || offset + n > t.len) {
        return;  // greeting or other traffic, not our echo
    }
    memcpy(t.got + offset, data, n);
    t.have = offset == 0 ? n : t.have + n;
    if (t.have == total && memcmp(t.sent, t.got, total) == 0) {
        xEventGroupSetBits(t.ev, ECHO);
    }
}

static bool begin(unsigned size)
{
    t.len = size < 8 ? 8 : size > MAX ? MAX : size;
    t.have = t.drops = 0;
    t.ev = xEventGroupCreate();
    t.sent = malloc(t.len);
    t.got = malloc(t.len);
    return t.ev && t.sent && t.got;
}

static void finish(void)
{
    vEventGroupDelete(t.ev);
    free(t.sent);
    free(t.got);
}

typedef bool (*send_t)(void *client);

static void run(const char *name, void *client, send_t send, unsigned count, unsigned hold_s, int64_t start)
{
    bool open = xEventGroupWaitBits(t.ev, OPEN, false, true, pdMS_TO_TICKS(WAIT_MS)) & OPEN;
    int64_t opened = esp_timer_get_time();
    unsigned ok = 0, tried = 0;
    int64_t sum = 0, worst = 0;
    for (int round = 0; open && round < (hold_s ? 2 : 1); round++) {
        if (round) {
            vTaskDelay(pdMS_TO_TICKS(hold_s * 1000));
        }
        for (unsigned i = 0; i < count; i++) {
            for (size_t k = 0; k < t.len; k++) {
                t.sent[k] = 'a' + esp_random() % 26;
            }
            xEventGroupClearBits(t.ev, ECHO);
            int64_t s = esp_timer_get_time();
            tried++;
            if (send(client) && xEventGroupWaitBits(t.ev, ECHO, false, true, pdMS_TO_TICKS(WAIT_MS)) & ECHO) {
                int64_t d = esp_timer_get_time() - s;
                ok++;
                sum += d;
                worst = d > worst ? d : worst;
            }
        }
    }
    if (!open) {
        pocketnic_report(true, "%s: could not connect", name);
    } else if (ok < tried || t.drops) {
        pocketnic_report(true, "%s: %u of %u messages came back unchanged, connection lost %u times", name, ok, tried, t.drops);
    }
    // NAME,result,ok/tried,bytes,open_ms,average_ms,worst_ms,disconnects
    printf("%s,%s,%u/%u,%u,%lld,%lld,%lld,%u\n", name, open && ok == tried && !t.drops ? "ESP_OK" : "FAILED", ok, tried,
           (unsigned)t.len, (opened - start) / 1000, ok ? sum / ok / 1000 : -1, worst / 1000, t.drops);
}

// ---- WebSocket ------------------------------------------------------------------

static void on_ws(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_websocket_event_data_t *e = data;
    if (id == WEBSOCKET_EVENT_CONNECTED) {
        xEventGroupSetBits(t.ev, OPEN);
    } else if (id == WEBSOCKET_EVENT_DISCONNECTED) {
        t.drops++;
    } else if (id == WEBSOCKET_EVENT_DATA && (e->op_code == 1 || e->op_code == 0) && e->data_len > 0) {
        collect(e->data_ptr, e->data_len, e->payload_offset, e->payload_len);
    }
}

static bool ws_send(void *c)
{
    return esp_websocket_client_send_text(c, t.sent, t.len, pdMS_TO_TICKS(WAIT_MS)) == (int)t.len;
}

void ws_test(const char *url, unsigned count, unsigned size, unsigned hold_s)
{
    esp_websocket_client_config_t cfg = {.uri = url, .crt_bundle_attach = esp_crt_bundle_attach, .task_stack = 6144,
                                         .network_timeout_ms = 15000, .disable_auto_reconnect = true};
    int64_t start = esp_timer_get_time();
    esp_websocket_client_handle_t c = begin(size) ? esp_websocket_client_init(&cfg) : NULL;
    if (c && esp_websocket_register_events(c, WEBSOCKET_EVENT_ANY, on_ws, NULL) == ESP_OK &&
        esp_websocket_client_start(c) == ESP_OK) {
        run("WS", c, ws_send, count, hold_s, start);
    } else {
        printf("WS,FAILED,0/0,0,-1,-1,-1,0\n");
    }
    esp_websocket_client_destroy(c);
    finish();
}

// ---- MQTT ------------------------------------------------------------------------

static char topic[40];

static void on_mqtt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = data;
    if (id == MQTT_EVENT_CONNECTED) {
        esp_mqtt_client_subscribe(e->client, topic, 1);
    } else if (id == MQTT_EVENT_SUBSCRIBED) {
        xEventGroupSetBits(t.ev, OPEN);
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        t.drops++;
    } else if (id == MQTT_EVENT_DATA) {
        collect(e->data, e->data_len, e->current_data_offset, e->total_data_len);
    }
}

static bool mqtt_send(void *c) { return esp_mqtt_client_publish(c, topic, t.sent, t.len, 1, 0) >= 0; }

void mqtt_test(const char *url, unsigned count, unsigned size, unsigned hold_s)
{
    snprintf(topic, sizeof(topic), "echo-test/%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
    esp_mqtt_client_config_t cfg = {.broker.address.uri = url,
                                    .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,
                                    .network.disable_auto_reconnect = true, .session.keepalive = 60};
    int64_t start = esp_timer_get_time();
    esp_mqtt_client_handle_t c = begin(size) ? esp_mqtt_client_init(&cfg) : NULL;
    if (c && esp_mqtt_client_register_event(c, ESP_EVENT_ANY_ID, on_mqtt, NULL) == ESP_OK &&
        esp_mqtt_client_start(c) == ESP_OK) {
        run("MQTT", c, mqtt_send, count, hold_s, start);
    } else {
        printf("MQTT,FAILED,0/0,0,-1,-1,-1,0\n");
    }
    esp_mqtt_client_destroy(c);
    finish();
}

// Someone else speaks first: subscribe, then only wait. Ends with the first message.
static void on_listen(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = data;
    if (id == MQTT_EVENT_CONNECTED) {
        esp_mqtt_client_subscribe(e->client, topic, 1);
    } else if (id == MQTT_EVENT_SUBSCRIBED) {
        printf("LISTENING,%s\n", topic);
        xEventGroupSetBits(t.ev, OPEN);
    } else if (id == MQTT_EVENT_DATA) {
        printf("MESSAGE,%.*s\n", e->data_len, e->data);
        xEventGroupSetBits(t.ev, ECHO);
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        xEventGroupSetBits(t.ev, LOST);
    }
}

void mqtt_listen(const char *url, unsigned keepalive_s)
{
    snprintf(topic, sizeof(topic), "echo-test/%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
    esp_mqtt_client_config_t cfg = {.broker.address.uri = url,
                                    .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,
                                    .network.disable_auto_reconnect = true, .session.keepalive = keepalive_s,
                                    .session.disable_keepalive = !keepalive_s};
    int64_t start = esp_timer_get_time();
    esp_mqtt_client_handle_t c = begin(8) ? esp_mqtt_client_init(&cfg) : NULL;
    EventBits_t bits = 0;
    if (c && esp_mqtt_client_register_event(c, ESP_EVENT_ANY_ID, on_listen, NULL) == ESP_OK &&
        esp_mqtt_client_start(c) == ESP_OK) {
        bits = xEventGroupWaitBits(t.ev, ECHO | LOST, false, false, portMAX_DELAY);
    }
    // LISTEN,result,seconds
    printf("LISTEN,%s,%lld\n", bits & ECHO ? "ESP_OK" : bits & OPEN ? "LOST" : "FAILED",
           (esp_timer_get_time() - start) / 1000000);
    esp_mqtt_client_destroy(c);
    finish();
}
