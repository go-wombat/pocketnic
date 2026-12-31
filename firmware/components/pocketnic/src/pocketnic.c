// SPDX-License-Identifier: Apache-2.0
// The worker task around pnic_link, and the public API.
//
// Three contexts meet here. The NimBLE host task (radio.c) and lwIP (netif.c) only
// copy data into queues. The worker task owns the link state and does everything else,
// except calling the device's own functions (program.c).
#include "pocketnic.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/param.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "pnic_battery.h"
#include "pnic_card.h"
#include "pnic_extra.h"
#include "pnic_health.h"
#include "pnic_memory.h"
#include "pnic_netif.h"
#include "pnic_pace.h"
#include "pnic_program.h"
#include "pnic_radio.h"
#include "pnic_report.h"
#include "pnic_share.h"
#include "pnic_worker.h"

ESP_EVENT_DEFINE_BASE(POCKETNIC_EVENT);

static const char *TAG = "pocketnic";

enum {
    WINDOW = 32,        // fragments the phone may have outstanding
    RX_QUEUE = (WINDOW + 8) * (PNIC_PDU_MAX + 1 + 4),  // window, plus room for control
    RX_RESERVE = 64,    // kept free for connection events
    RADIO_RETRY_MS = 5,
    LOSS_REPORT_MS = 5000,    // at most one report about lost packets in this time
    CREDIT_WAIT_MS = 2000,    // longer than the phone's slowest answer
    MESSAGE_RETRY_MS = 3000,  // longer than the slowest answer of an idle phone
};

static struct {
    TaskHandle_t worker;
    MessageBufferHandle_t rx;
    SemaphoreHandle_t parked;  // the worker no longer uses BLE
    pnic_link_t link;
    pace_t pace;  // worker task only
    uint8_t reassembly[PNIC_IP_MTU], sending[PNIC_IP_MTU], message[128];
    uint32_t message_since;
    bool radio_busy;
    atomic_uint_fast32_t rx_full;
    atomic_bool hurry;
} s;

// ---- Inbox -----------------------------------------------------------------------

void pnic_worker_wake(void)
{
    if (s.worker) {
        xTaskNotifyGive(s.worker);
    }
}

void pnic_worker_hurry(void)
{
    atomic_store(&s.hurry, true);
    pnic_worker_wake();
}

bool pnic_worker_post(const uint8_t *item, size_t len)
{
    bool data = item[0] == ITEM_PDU;
    if ((data && xMessageBufferSpacesAvailable(s.rx) < len + 4 + RX_RESERVE) || xMessageBufferSend(s.rx, item, len, 0) != len) {
        if (data) {
            atomic_fetch_add(&s.rx_full, 1);
        }
        return false;
    }
    pnic_worker_wake();
    return true;
}

// ---- Connection timing -------------------------------------------------------------

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void adjust_timing(void)
{
    if (!s.link.up) {
        return;
    }
    pace_ask_t ask = pnic_pace_poll(&s.pace, now_ms(), pnic_radio_is_slow());
    if (ask != PACE_KEEP && !pnic_radio_ask(ask == PACE_FAST)) {
        pnic_pace_answer(&s.pace, now_ms(), pnic_radio_is_slow());
    }
}

// ---- Optional parts ---------------------------------------------------------------------

static const pnic_extra_t *_Atomic extras[12];  // more than there are parts: grep pnic_extra_add
#define EXTRAS (sizeof(extras) / sizeof(extras[0]))

void pnic_extra_add(const pnic_extra_t *e)
{
    size_t i;
    for (i = 0; i < EXTRAS; i++) {
        const pnic_extra_t *none = NULL;
        if (atomic_load(&extras[i]) == e) {
            break;
        }
        if (!atomic_load(&extras[i])) {
            e->session();
            if (atomic_compare_exchange_strong(&extras[i], &none, e) || none == e) {
                break;
            }
        }
    }
    if (i == EXTRAS) {
        ESP_LOGE(TAG, "too many optional parts, make `extras` larger");
    }
    if (s.worker) {
        pnic_worker_wake();
    }
}

bool pnic_extra_call(void)
{
    for (size_t i = 0; i < EXTRAS; i++) {
        const pnic_extra_t *e = atomic_load(&extras[i]);
        if (e && e->call && e->call()) {
            return true;
        }
    }
    return false;
}

// ---- Link callbacks ------------------------------------------------------------------

static bool link_send(void *ctx, const uint8_t *pdu, size_t len)
{
    s.radio_busy = !pnic_radio_send(pdu, len);
    return !s.radio_busy;
}

static void link_packet(void *ctx, const uint8_t *ip, size_t len)
{
    pnic_pace_packet(&s.pace, now_ms());
    pnic_netif_receive(ip, len);
}

static void link_state(void *ctx, bool up, const pnic_config_t *c, int reason)
{
    pnic_pace_start(&s.pace, now_ms());
    pnic_radio_session_changed();
    static uint32_t described;
    if (up && c->session != described) {  // not for a change of the phone's network
        described = c->session;
        pnic_card_session();
        pnic_battery_session();
        pnic_program_wake();
        for (size_t i = 0; i < EXTRAS; i++) {
            const pnic_extra_t *e = atomic_load(&extras[i]);
            if (e) {
                e->session();
            }
        }
    }
    ESP_LOGI(TAG, "session %s, phone %s, reason %d", up ? "up" : "down", c->upstream ? "online" : "offline", reason);
    if (up && c->upstream) {
        pnic_netif_up(c);
    } else {
        pnic_netif_down();
    }
}

static void link_message(void *ctx, const uint8_t *data, size_t len)
{
    pnic_pace_packet(&s.pace, now_ms());  // somebody is using the settings: answer quickly
    pnic_card_receive(data, len);
    for (size_t i = 0; i < EXTRAS; i++) {
        const pnic_extra_t *e = atomic_load(&extras[i]);
        if (e) {
            e->receive(data, len);
        }
    }
    pnic_program_wake();
}

// Repeats a message that got no answer. Returns true while one is under way.
static bool watch_message(void)
{
    static uint8_t seq;
    const pnic_message_t *m = &s.link.message;
    if (pnic_message_idle(m)) {
        return false;
    }
    if (!m->tx_waiting || m->tx_seq != seq) {
        seq = m->tx_seq;
        s.message_since = now_ms();
    } else if (now_ms() - s.message_since >= MESSAGE_RETRY_MS) {
        s.message_since = now_ms();
        pnic_message_retry(&s.link.message);
        pnic_link_poll(&s.link);
    }
    return true;
}

// Asks for credit that does not come. Returns true while a packet waits for it.
static bool watch_credit(void)
{
    static bool waits;
    static uint16_t sent;
    static uint32_t since;
    if (!pnic_link_is_blocked(&s.link)) {
        return waits = false;
    }
    if (!waits || sent != s.link.tx_index) {
        waits = true;
        sent = s.link.tx_index;
        since = now_ms();
    } else if (now_ms() - since >= CREDIT_WAIT_MS) {
        since = now_ms();
        pnic_link_probe(&s.link);
        pnic_link_poll(&s.link);
    }
    return true;
}

// ---- Worker task -----------------------------------------------------------------------

// Tells the app about packets that did not make it. TCP repairs this by itself, but
// it costs time. Returns true if there is something to report later.
static bool report_losses(void)
{
    static uint32_t damaged, crowded, no_memory;
    static TickType_t last;
    const pnic_stats_t *k = &s.link.stats;
    uint32_t d = k->rx_gaps + k->rx_bad_packets, c = atomic_load(&s.rx_full), m = pnic_netif_no_memory();
    if (d == damaged && c == crowded && m == no_memory) {
        return false;
    }
    if (last && xTaskGetTickCount() - last < pdMS_TO_TICKS(LOSS_REPORT_MS)) {
        return true;
    }
    last = xTaskGetTickCount();
    if (m != no_memory) {
        pocketnic_report(true, "Not enough memory: %" PRIu32 " packets from the phone dropped", m - no_memory);
    }
    if (d != damaged || c != crowded) {
        pocketnic_report(true, "Damaged or incomplete data from the phone %" PRIu32 " times%s", d - damaged,
                         c != crowded ? ", the device was too busy" : "");
    }
    damaged = d;
    crowded = c;
    no_memory = m;
    return false;
}

// Handles one PDU or connection event. Returns false if there is none.
static bool receive_one(void)
{
    static uint8_t item[1 + PNIC_PDU_MAX];
    size_t n = xMessageBufferReceive(s.rx, item, sizeof(item), 0);
    if (!n) {
        return false;
    }
    switch (item[0]) {
    case ITEM_PDU: pnic_link_receive(&s.link, item + 1, n - 1); break;
    case ITEM_OPEN: pnic_link_connected(&s.link, item[1]); break;
    case ITEM_ATT: pnic_link_set_pdu_max(&s.link, item[1]); break;
    case ITEM_TIMING: pnic_pace_answer(&s.pace, now_ms(), pnic_radio_is_slow()); break;
    case ITEM_CLOSED: pnic_link_disconnected(&s.link); break;
    case ITEM_STOPPED:
        pnic_link_disconnected(&s.link);  // without a link this task makes no BLE calls
        xSemaphoreGive(s.parked);
        break;
    }
    return true;
}

// A DNS question or a new TCP connection, as opposed to a keep-alive.
static bool opens_something(const uint8_t *ip, size_t len)
{
    size_t header = (ip[0] & 0x0f) * 4;
    if (len < header + 14) {
        return false;
    }
    const uint8_t *p = ip + header;
    return (ip[9] == 6 && (p[13] & 0x02)) || (ip[9] == 17 && p[2] == 0 && p[3] == 53);
}

// Hands the next IP packet to the link if it is free. Returns true if one went out.
static bool send_one(void)
{
    if (!pnic_netif_is_up() || !pnic_link_tx_idle(&s.link)) {
        return false;
    }
    size_t len = pnic_netif_next(s.sending, sizeof(s.sending));
    if (len) {
        (opens_something(s.sending, len) ? pnic_pace_open : pnic_pace_packet)(&s.pace, now_ms());
    }
    return len && pnic_link_transmit(&s.link, s.sending, len);
}

static void worker(void *arg)
{
    bool losses = false, follow_dns = false, message = false;
    while (true) {
        bool waiting = pnic_radio_connected() && !s.link.up, unseen = pnic_radio_unseen();
        uint32_t quiet = s.link.up ? pnic_pace_wait(&s.pace, now_ms(), pnic_radio_is_slow()) : PACE_FOREVER;
        TickType_t wait = quiet == PACE_FOREVER ? portMAX_DELAY : pdMS_TO_TICKS(quiet) + 1;
        if (waiting || unseen || losses || follow_dns || message) {
            wait = MIN(wait, pdMS_TO_TICKS(1000));
        }
        ulTaskNotifyTake(pdTRUE, s.radio_busy ? pdMS_TO_TICKS(RADIO_RETRY_MS) + 1 : wait);
        if (waiting && !s.link.up) {
            pnic_radio_drop_silent_phone();
        }
        if (unseen) {
            pnic_radio_be_seen();
        }
        s.radio_busy = false;
        bool more;
        do {
            if (atomic_exchange(&s.hurry, false)) {
                pnic_pace_open(&s.pace, now_ms());
            }
            if (pnic_share_moved()) {
                pnic_pace_open(&s.pace, now_ms());
                pnic_program_wake();
            }
            more = receive_one();
            more |= send_one();
            if (pnic_card_send(&s.link)) {
                more = true;
                pnic_program_wake();  // it may have waited for this
            }
            more |= pnic_battery_send(&s.link);
            // In turn, so that one with a lot to say does not keep the others waiting.
            static size_t first;
            for (size_t i = 0, start = first; i < EXTRAS; i++) {
                const pnic_extra_t *e = atomic_load(&extras[(start + i) % EXTRAS]);
                if (e && e->send(&s.link)) {
                    more = true;
                    first = (start + i + 1) % EXTRAS;
                }
            }
            pnic_link_poll(&s.link);
            // Between packets, so that a report never delays one that is already going out.
            if (pnic_link_tx_idle(&s.link)) {
                more |= pnic_report_send(&s.link);
            }
        } while (more && !s.radio_busy);
        adjust_timing();
        losses = report_losses();
        follow_dns = pnic_netif_follow_dns();
        message = watch_message();
        message |= watch_credit();
        // A packet may still be waiting while credit or the radio blocks us; the
        // next CREDIT or the retry timer brings us back here.
    }
}

// ---- Public API --------------------------------------------------------------------

// Everything that is not Bluetooth. Created once and kept, so that a stop cannot pull
// the interface or a queue away from another task.
static esp_err_t prepare(void)
{
    static const pnic_ops_t OPS = {.send = link_send, .packet = link_packet, .state = link_state,
                                   .message = link_message};
    static StaticMessageBuffer_t rx;
    s.rx = s.rx ? s.rx : pnic_message_buffer(RX_QUEUE, &rx);
    s.parked = s.parked ? s.parked : xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(s.rx && s.parked, ESP_ERR_NO_MEM, TAG, "no memory for queues");
    pnic_link_init(&s.link, &OPS, NULL, s.reassembly, sizeof(s.reassembly), WINDOW);
    pnic_message_init(&s.link.message, s.message, sizeof(s.message));
    ESP_RETURN_ON_FALSE(xTaskCreate(worker, "pocketnic", 5120, NULL, 19, &s.worker) == pdPASS, ESP_ERR_NO_MEM, TAG,
                        "cannot create the task");
    pnic_health_start();
    if (pnic_report_init(s.worker)) {
        pnic_report_restart();
    } else {
        ESP_LOGW(TAG, "no memory for reports, going on without");
    }
    return ESP_OK;
}

// Start, stop and forget may come from different tasks, such as a button and a menu.
static atomic_flag busy = ATOMIC_FLAG_INIT;

static esp_err_t start(const pocketnic_config_t *config)
{
    ESP_RETURN_ON_FALSE(!pnic_radio_running(), ESP_ERR_INVALID_STATE, TAG, "already started");
    ESP_RETURN_ON_FALSE(config && config->device_name && strlen(config->device_name) <= 8, ESP_ERR_INVALID_ARG, TAG,
                        "device name is missing or longer than 8 bytes");
    // Nothing uses the card now: without a radio there is no session.
    ESP_RETURN_ON_FALSE(pnic_card_init(config->card), ESP_ERR_INVALID_ARG, TAG,
                        "card: a label, option or limit is missing or wrong, or it is too long");
    ESP_RETURN_ON_FALSE(pnic_program_start(config->card), ESP_ERR_NO_MEM, TAG, "no memory for the card's functions");
    pnic_share_init(config->card ? &config->card->share : NULL);
    ESP_RETURN_ON_ERROR(pnic_netif_init(config->route_prio), TAG, "interface");
    if (!s.worker) {
        ESP_RETURN_ON_ERROR(prepare(), TAG, "start");
    }
    return pnic_radio_start(config->device_name);
}

static esp_err_t stop(void)
{
    ESP_RETURN_ON_FALSE(pnic_radio_running(), ESP_ERR_INVALID_STATE, TAG, "not running");
    // It would wait for itself.
    ESP_RETURN_ON_FALSE(!pnic_program_is_caller(), ESP_ERR_INVALID_STATE, TAG, "cannot stop inside on_change, on_share or on_zone");
    ESP_RETURN_ON_ERROR(pnic_radio_halt(), TAG, "stop");
    // The host task is gone, so this task may write to the queue now. The worker must
    // have left BLE before its memory is freed.
    const uint8_t item = ITEM_STOPPED;
    while (!pnic_worker_post(&item, sizeof(item))) {
        pnic_worker_wake();
        vTaskDelay(1);
    }
    xSemaphoreTake(s.parked, portMAX_DELAY);
    pnic_program_finish();  // afterwards the card may go away
    return pnic_radio_free();
}

esp_err_t pocketnic_start(const pocketnic_config_t *config)
{
    ESP_RETURN_ON_FALSE(!atomic_flag_test_and_set(&busy), ESP_ERR_INVALID_STATE, TAG, "busy");
    esp_err_t err = start(config);
    atomic_flag_clear(&busy);
    return err;
}

esp_err_t pocketnic_stop(void)
{
    ESP_RETURN_ON_FALSE(!atomic_flag_test_and_set(&busy), ESP_ERR_INVALID_STATE, TAG, "busy");
    esp_err_t err = stop();
    atomic_flag_clear(&busy);
    return err;
}

esp_err_t pocketnic_forget_phone(void)
{
    ESP_RETURN_ON_FALSE(!atomic_flag_test_and_set(&busy), ESP_ERR_INVALID_STATE, TAG, "busy");
    esp_err_t err = pnic_radio_forget();
    atomic_flag_clear(&busy);
    return err;
}

void pocketnic_set_value(size_t index, int32_t value)
{
    if (pnic_card_set_value(index, value) && s.worker) {
        pnic_worker_wake();
    }
}

void pocketnic_set_battery(int percent, bool charging)
{
    if (pnic_battery_set(percent, charging, now_ms())) {
        pnic_worker_wake();
    }
}

void pocketnic_get_status(pocketnic_status_t *out)
{
    // Counters are read without a lock: each is one aligned word.
    *out = (pocketnic_status_t){.link = s.link.stats, .rx_queue_full = atomic_load(&s.rx_full), .att_payload = s.link.pdu_max,
                                .connected = s.link.connected};
    pnic_netif_status(out);
    pnic_radio_status(out);
}
