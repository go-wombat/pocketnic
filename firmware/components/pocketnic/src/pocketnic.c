// SPDX-License-Identifier: Apache-2.0
// ESP-NETIF driver and BLE transport around pnic_link.
//
// Three contexts meet here. The NimBLE host task and lwIP only copy data into
// queues. A worker task owns the link state and does everything else.
//
// Security: the board belongs to the first phone that pairs with it (LE Secure
// Connections). From then on it refuses to pair with anyone else, and it carries
// data only over a link encrypted with that phone's stored key.
#include "pocketnic.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/param.h>

#include "esp_check.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_netif_net_stack.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "lwip/esp_netif_net_stack.h"
#include "lwip/pbuf.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "pnic_owner.h"
#include "pnic_pace.h"
#include "pnic_report.h"

#if CONFIG_POCKETNIC_INSECURE_NO_PAIRING
#define SECURE 0
#else
#define SECURE 1
#if !CONFIG_BT_NIMBLE_SM_SC || !CONFIG_BT_NIMBLE_NVS_PERSIST
#error "PocketNIC needs CONFIG_BT_NIMBLE_SM_SC=y and CONFIG_BT_NIMBLE_NVS_PERSIST=y"
#endif
#endif

#if ARDUINO && __has_include("esp32-hal-alloc-ble-mem.h")
#include "esp32-hal-alloc-ble-mem.h"  // without it Arduino gives Bluetooth's memory away at the start
#endif

#define IDF6 (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0))

// NimBLE functions without a public header.
void ble_store_config_init(void);
int ble_hs_misc_restore_irks(void);

ESP_EVENT_DEFINE_BASE(POCKETNIC_EVENT);

static const char *TAG = "pocketnic";

enum {
    IP_MTU = 1280,
    PDU_MAX = 244,      // fills one LE data packet: 251 - 4 (L2CAP) - 3 (ATT)
    WINDOW = 32,        // fragments the phone may have outstanding
    RX_QUEUE = (WINDOW + 8) * (PDU_MAX + 1 + 4),  // window, plus room for control
    RX_RESERVE = 64,    // kept free for connection events
    TX_QUEUE = 8 * 1024,
    RADIO_RETRY_MS = 5,
    SESSION_WAIT_MS = 10000,  // then a central without a session is disconnected
    PAIRING_WAIT_MS = 45000,  // the same while unpaired: the user has to answer a prompt
    LOSS_REPORT_MS = 5000,    // at most one report about lost packets in this time
    FAST_ITVL_MAX = 24,       // 30 ms, in units of 1.25 ms
    SPARE_MBUFS = 6,    // left for the BLE host's own responses
    HOST_WAIT_MS = 3000,  // for the BLE host to come up, before it can be stopped
};

// First byte of every item in the receive queue.
enum { ITEM_PDU, ITEM_OPEN, ITEM_CLOSED, ITEM_ATT, ITEM_TIMING, ITEM_STOPPED };

// 7E570101-2C4B-4B0E-9A53-6F1D0C9E4A10 (service), ...02 to phone, ...03 to board.
#define PNIC_UUID(n) \
    BLE_UUID128_INIT(0x10, 0x4a, 0x9e, 0x0c, 0x1d, 0x6f, 0x53, 0x9a, 0x0e, 0x4b, 0x4b, 0x2c, n, 0x01, 0x57, 0x7e)
static const ble_uuid128_t SERVICE = PNIC_UUID(0x01);
static const ble_uuid128_t TO_PHONE = PNIC_UUID(0x02);
static const ble_uuid128_t TO_BOARD = PNIC_UUID(0x03);

static struct {
    pocketnic_config_t cfg;
    esp_netif_t *netif;
    TaskHandle_t worker;
    MessageBufferHandle_t rx, tx;
    SemaphoreHandle_t parked;  // the worker no longer uses BLE
    struct ble_npl_event forget;
    bool can_forget;  // the event above exists
    struct ble_hs_cfg others_cfg;  // what other Bluetooth code had set, put back by a stop
    uint16_t others_mtu;
    esp_netif_dns_info_t others_dns;
    pnic_link_t link;
    pace_t pace;  // worker task only
    uint8_t reassembly[IP_MTU], sending[IP_MTU];
    uint16_t to_phone_handle;
    uint8_t own_addr_type;
    bool netif_up, radio_busy;
    atomic_bool running;  // from pocketnic_start() to pocketnic_stop()
    atomic_bool paired;
    atomic_bool secure;  // the current connection may carry data
    atomic_uint_fast16_t conn, interval, latency;
    atomic_uint_fast32_t idle_since;  // tick when a central connected or lost its session
    atomic_uint_fast32_t board_ip, dns_ip;  // network byte order, 0 while down
    atomic_uint_fast32_t tx_full, tx_foreign, rx_full, rx_nomem;
} s;

// ---- lwIP side ---------------------------------------------------------------

static err_t netif_output(struct netif *netif, struct pbuf *p, const ip4_addr_t *next_hop)
{
    if (p->tot_len > IP_MTU || p->tot_len < 20) {
        return ERR_BUF;
    }
    uint32_t src;
    if (pbuf_copy_partial(p, &src, 4, 12) != 4 || src != atomic_load(&s.board_ip)) {
        // A socket opened on another interface must not leak through this one.
        atomic_fetch_add(&s.tx_foreign, 1);
        return ERR_RTE;
    }
    esp_err_t err;
    if (!p->next) {
        err = esp_netif_transmit(netif->state, p->payload, p->len);
    } else {
        struct pbuf *flat = pbuf_clone(PBUF_RAW, PBUF_RAM, p);
        if (!flat) {
            return ERR_MEM;
        }
        err = esp_netif_transmit(netif->state, flat->payload, flat->len);
        pbuf_free(flat);
    }
    return err == ESP_OK ? ERR_OK : ERR_MEM;
}

static err_t ble_netif_init(struct netif *netif)
{
    netif->name[0] = 'b';
    netif->name[1] = 'l';
    netif->mtu = IP_MTU;
    netif->output = netif_output;
    return ERR_OK;
}

static esp_err_t ble_netif_input(void *h, void *buffer, size_t len, void *eb)
{
    struct netif *netif = h;
    struct pbuf *p = pbuf_alloc(PBUF_RAW, len, PBUF_RAM);
    if (!p) {
        return ESP_ERR_NO_MEM;
    }
    pbuf_take(p, buffer, len);
    if (netif->input(p, netif) != ERR_OK) {
        pbuf_free(p);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

#if IDF6
#define NETIF_INPUT ble_netif_input
#else
static void ble_netif_input_5(void *h, void *buffer, size_t len, void *eb)
{
    if (ble_netif_input(h, buffer, len, eb) != ESP_OK) {
        atomic_fetch_add(&s.rx_nomem, 1);
    }
}
#define NETIF_INPUT ble_netif_input_5

static esp_err_t esp_netif_set_mtu(esp_netif_t *netif, uint16_t mtu)
{
    struct netif *n = esp_netif_get_netif_impl(netif);
    ESP_RETURN_ON_FALSE(n && mtu && mtu <= IP_MTU, ESP_ERR_INVALID_ARG, TAG, "packet size");
    n->mtu = mtu;
    return ESP_OK;
}
#endif

// Runs under the lwIP lock, so there is a single writer.
static esp_err_t driver_transmit(void *h, void *buffer, size_t len)
{
    if (xMessageBufferSend(s.tx, buffer, len, 0) != len) {
        atomic_fetch_add(&s.tx_full, 1);
        return ESP_ERR_NO_MEM;
    }
    xTaskNotifyGive(s.worker);
    return ESP_OK;
}

// ---- Connection timing (worker task) ---------------------------------------------

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static bool timing_slow(void) { return atomic_load(&s.interval) > FAST_ITVL_MAX || atomic_load(&s.latency) > 0; }

// While packets flow, meet the phone every 15-30 ms. When it is quiet, the phone
// calls every 60 ms and the board answers every 15th call, 0.9 s apart; the board
// can still start by itself at the next call. Within Apple's limits (QA1931).
// Rarer calls with fewer skipped (180 ms, every 5th) also spare the phone, but
// speeding up again took 2-5 s instead of 1.4 s and slowed every first request.
// These are requests: the phone decides.
static void adjust_timing(void)
{
    static const struct ble_gap_upd_params FAST = {.itvl_min = 12, .itvl_max = FAST_ITVL_MAX, .supervision_timeout = 400};
    static const struct ble_gap_upd_params SLOW = {
        .itvl_min = 36, .itvl_max = 48, .latency = 14, .supervision_timeout = 600};
    if (!s.link.up) {
        return;
    }
    pace_ask_t ask = pace_poll(&s.pace, now_ms(), timing_slow());
    if (ask != PACE_KEEP) {
        int rc = ble_gap_update_params(atomic_load(&s.conn), ask == PACE_FAST ? &FAST : &SLOW);
        if (rc != 0) {
            ESP_LOGD(TAG, "timing request failed, rc=%d", rc);
            pace_answer(&s.pace, now_ms(), timing_slow());
        }
    }
}

// ---- Link callbacks (worker task) ----------------------------------------------

static bool link_send(void *ctx, const uint8_t *pdu, size_t len)
{
    s.radio_busy = true;
    if (os_msys_num_free() <= SPARE_MBUFS) {
        return false;
    }
    struct os_mbuf *om = ble_hs_mbuf_from_flat(pdu, len);
    if (!om || ble_gatts_notify_custom(atomic_load(&s.conn), s.to_phone_handle, om) != 0) {
        return false;
    }
    s.radio_busy = false;
    return true;
}

static void link_packet(void *ctx, const uint8_t *ip, size_t len)
{
    pace_packet(&s.pace, now_ms());
    if (s.netif_up && esp_netif_receive(s.netif, (void *)ip, len, NULL) != ESP_OK) {
        atomic_fetch_add(&s.rx_nomem, 1);
    }
}

// Without CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF all interfaces share one DNS
// server, and the phone's is of no use once the phone is gone.
static void set_dns(const uint8_t *ip)
{
    esp_netif_dns_info_t dns = {.ip.type = ESP_IPADDR_TYPE_V4};
    memcpy(&dns.ip.u_addr.ip4.addr, ip, 4);
#if !CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF
    esp_netif_get_dns_info(s.netif, ESP_NETIF_DNS_MAIN, &s.others_dns);
#endif
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_set_dns_info(s.netif, ESP_NETIF_DNS_MAIN, &dns));
    atomic_store(&s.dns_ip, dns.ip.u_addr.ip4.addr);
}

static void unset_dns(void)
{
    uint32_t ours = atomic_exchange(&s.dns_ip, 0);
#if !CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF
    esp_netif_dns_info_t now = {0};
    uint32_t before = s.others_dns.ip.type == ESP_IPADDR_TYPE_V4 ? s.others_dns.ip.u_addr.ip4.addr : 0;
    if (before && before != ours && esp_netif_get_dns_info(s.netif, ESP_NETIF_DNS_MAIN, &now) == ESP_OK &&
        now.ip.type == ESP_IPADDR_TYPE_V4 && now.ip.u_addr.ip4.addr == ours) {
        esp_netif_set_dns_info(s.netif, ESP_NETIF_DNS_MAIN, &s.others_dns);
    }
#else
    (void)ours;
#endif
}

static void link_state(void *ctx, bool up, const pnic_config_t *c, int reason)
{
    bool usable = up && c->upstream;
    pace_start(&s.pace, now_ms());
    atomic_store(&s.idle_since, xTaskGetTickCount());
    ESP_LOGI(TAG, "session %s, phone %s, reason %d", up ? "up" : "down", c->upstream ? "online" : "offline", reason);
    if (usable && !s.netif_up) {
        esp_netif_ip_info_t ip = {.netmask.addr = esp_netif_htonl(c->prefix ? ~0u << (32 - c->prefix) : 0)};
        memcpy(&ip.ip.addr, c->board_ip, 4);
        memcpy(&ip.gw.addr, c->gateway_ip, 4);
        xMessageBufferReset(s.tx);
        atomic_store(&s.board_ip, ip.ip.addr);
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_set_ip_info(s.netif, &ip));
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_set_mtu(s.netif, c->ip_mtu));
        esp_netif_action_connected(s.netif, NULL, 0, NULL);
        set_dns(c->dns_ip);
        s.netif_up = true;
        esp_event_post(POCKETNIC_EVENT, POCKETNIC_EVENT_UP, NULL, 0, pdMS_TO_TICKS(100));
    } else if (!usable && s.netif_up) {
        s.netif_up = false;
        atomic_store(&s.board_ip, 0);
        // Clears the address, which makes lwIP abort this interface's connections.
        esp_netif_action_disconnected(s.netif, NULL, 0, NULL);
        unset_dns();
        esp_event_post(POCKETNIC_EVENT, POCKETNIC_EVENT_DOWN, NULL, 0, pdMS_TO_TICKS(100));
    }
}

// Tells the app about packets that did not make it. TCP repairs this by itself, but
// it costs time. Returns true if there is something to report later.
static bool report_losses(void)
{
    static uint32_t damaged, crowded, no_memory;
    static TickType_t last;
    const pnic_stats_t *k = &s.link.stats;
    uint32_t d = k->rx_gaps + k->rx_bad_packets, c = atomic_load(&s.rx_full), m = atomic_load(&s.rx_nomem);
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

// Another app or phone must not be able to occupy the board by just connecting.
static void drop_silent_phone(uint16_t conn)
{
    TickType_t limit = pdMS_TO_TICKS(SECURE && !atomic_load(&s.paired) ? PAIRING_WAIT_MS : SESSION_WAIT_MS);
    if (xTaskGetTickCount() - atomic_load(&s.idle_since) > limit) {
        ESP_LOGW(TAG, "no session, disconnecting");
        pocketnic_report(true, "A phone connected but did not start PocketNIC, disconnected it");
        atomic_store(&s.idle_since, xTaskGetTickCount());
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }
}

// Handles one PDU or connection event. Returns false if there is none.
static bool receive_one(void)
{
    static uint8_t item[1 + PDU_MAX];
    size_t n = xMessageBufferReceive(s.rx, item, sizeof(item), 0);
    if (!n) {
        return false;
    }
    switch (item[0]) {
    case ITEM_PDU: pnic_link_receive(&s.link, item + 1, n - 1); break;
    case ITEM_OPEN: pnic_link_connected(&s.link, item[1]); break;
    case ITEM_ATT: pnic_link_set_pdu_max(&s.link, item[1]); break;
    case ITEM_TIMING: pace_answer(&s.pace, now_ms(), timing_slow()); break;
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
    if (!s.netif_up || !pnic_link_tx_idle(&s.link)) {
        return false;
    }
    size_t len = xMessageBufferReceive(s.tx, s.sending, sizeof(s.sending), 0);
    if (len) {
        (opens_something(s.sending, len) ? pace_open : pace_packet)(&s.pace, now_ms());
    }
    return len && pnic_link_transmit(&s.link, s.sending, len);
}

static void worker(void *arg)
{
    bool losses = false;
    while (true) {
        uint16_t conn = atomic_load(&s.conn);
        bool waiting = conn != BLE_HS_CONN_HANDLE_NONE && !s.link.up;
        uint32_t quiet = s.link.up ? pace_wait(&s.pace, now_ms(), timing_slow()) : PACE_FOREVER;
        TickType_t wait = quiet == PACE_FOREVER ? portMAX_DELAY : pdMS_TO_TICKS(quiet) + 1;
        if (waiting || losses) {
            wait = MIN(wait, pdMS_TO_TICKS(1000));
        }
        ulTaskNotifyTake(pdTRUE, s.radio_busy ? pdMS_TO_TICKS(RADIO_RETRY_MS) + 1 : wait);
        if (waiting && !s.link.up) {
            drop_silent_phone(conn);
        }
        s.radio_busy = false;
        bool more;
        do {
            more = receive_one();
            more |= send_one();
            pnic_link_poll(&s.link);
            // Between packets, so that a report never delays one that is already going out.
            if (pnic_link_tx_idle(&s.link)) {
                more |= report_send(&s.link);
            }
        } while (more && !s.radio_busy);
        adjust_timing();
        losses = report_losses();
        // A packet may still be waiting while credit or the radio blocks us; the
        // next CREDIT or the retry timer brings us back here.
    }
}

// ---- BLE side (NimBLE host task) -------------------------------------------------

static void queue_event(uint8_t kind, uint8_t value)
{
    uint8_t item[2] = {kind, value};
    if (xMessageBufferSend(s.rx, item, sizeof(item), 0) != sizeof(item)) {
        ESP_LOGE(TAG, "connection event lost");
    }
    xTaskNotifyGive(s.worker);
}

static uint8_t att_payload(uint16_t conn)
{
    uint16_t mtu = ble_att_mtu(conn);
    return mtu < 3 ? 0 : mtu - 3 > PDU_MAX ? PDU_MAX : mtu - 3;
}

static int on_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    if (!atomic_load(&s.secure)) {  // the attribute flags already demand encryption
        return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
    }
    static uint8_t item[1 + PDU_MAX];
    uint16_t len = 0;
    item[0] = ITEM_PDU;
    if (OS_MBUF_PKTLEN(ctxt->om) > PDU_MAX || ble_hs_mbuf_to_flat(ctxt->om, item + 1, PDU_MAX, &len) != 0) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    if (xMessageBufferSpacesAvailable(s.rx) < len + 1 + 4 + RX_RESERVE ||
        xMessageBufferSend(s.rx, item, len + 1, 0) != len + 1) {
        atomic_fetch_add(&s.rx_full, 1);  // the link sees a gap and drops the packet
        return 0;
    }
    xTaskNotifyGive(s.worker);
    return 0;
}

// Subscribing is what makes a phone show its pairing prompt.
#define NOTIFY_FLAGS (BLE_GATT_CHR_F_NOTIFY | (SECURE ? BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC : 0))
#define WRITE_FLAGS (BLE_GATT_CHR_F_WRITE_NO_RSP | (SECURE ? BLE_GATT_CHR_F_WRITE_ENC : 0))

static const struct ble_gatt_svc_def SERVICES[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = &SERVICE.u,
     .characteristics =
         (struct ble_gatt_chr_def[]){
             {.uuid = &TO_PHONE.u, .access_cb = on_access, .flags = NOTIFY_FLAGS, .val_handle = &s.to_phone_handle},
             {.uuid = &TO_BOARD.u, .access_cb = on_access, .flags = WRITE_FLAGS},
             {0}}},
    {0}};

static int on_gap(struct ble_gap_event *event, void *arg);

// Apple's advice: every 20 ms for 30 s so that phones find the board quickly,
// then every 152.5 ms to save power.
static void advertise(bool fast)
{
    if (!atomic_load(&s.running)) {
        return;  // stopping
    }
    struct ble_hs_adv_fields fields = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .uuids128 = &SERVICE, .num_uuids128 = 1, .uuids128_is_complete = 1,
        .name = (const uint8_t *)s.cfg.device_name, .name_len = strlen(s.cfg.device_name), .name_is_complete = 1,
    };
    struct ble_gap_adv_params params = {.conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN,
                                        .itvl_min = fast ? 32 : 244, .itvl_max = fast ? 32 : 244};
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc == 0) {
        rc = ble_gap_adv_start(s.own_addr_type, NULL, fast ? 30000 : BLE_HS_FOREVER, &params, on_gap, NULL);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "advertising failed, rc=%d", rc);
    }
}

// Opens or closes the board for new pairings.
static void refresh_pairing(void)
{
    atomic_store(&s.paired, owner_exists());
    // NimBLE answers every pairing request with "not supported" at level 1. A
    // phone that is already bonded does not need to pair and is unaffected.
    ble_hs_cfg.sm_sec_lvl = owner_exists() ? 1 : 0;
}

static void on_encryption(uint16_t conn, int status)
{
    struct ble_gap_conn_desc d;
    refresh_pairing();
    bool ok = status == 0 && ble_gap_conn_find(conn, &d) == 0 && d.sec_state.encrypted && d.sec_state.bonded &&
              d.sec_state.key_size == 16 && owner_is(&d.peer_id_addr);
    ESP_LOGI(TAG, "encryption %s, status %d, %s", ok ? "on" : "refused", status,
             atomic_load(&s.paired) ? "paired" : "not paired");
    atomic_store(&s.idle_since, xTaskGetTickCount());
    atomic_store(&s.secure, ok);
    if (!ok) {
        pocketnic_report(true, "%s, code 0x%x", atomic_load(&s.paired) ? "Encryption with a phone failed" : "Pairing failed", status);
        ble_gap_terminate(conn, BLE_ERR_AUTH_FAIL);
    }
}

static void note_interval(uint16_t conn)
{
    struct ble_gap_conn_desc d;
    if (ble_gap_conn_find(conn, &d) == 0) {
        atomic_store(&s.interval, d.conn_itvl);
        atomic_store(&s.latency, d.conn_latency);
        ESP_LOGI(TAG, "connection interval %d us, latency %d", d.conn_itvl * 1250, d.conn_latency);
    }
}

static void on_connect(uint16_t conn)
{
    atomic_store(&s.idle_since, xTaskGetTickCount());
    atomic_store(&s.secure, !SECURE);
    atomic_store(&s.conn, conn);
    xTaskNotifyGive(s.worker);
    note_interval(conn);
    // Requests only; the phone decides.
    ble_gap_set_data_len(conn, 251, 2120);
    ble_gap_set_prefered_le_phy(conn, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, 0);
}

static void on_disconnect(int reason)
{
    ESP_LOGI(TAG, "disconnected, reason 0x%x", reason);
    if (atomic_load(&s.secure)) {  // strangers are not worth a line
        report_disconnect(reason);
    }
    atomic_store(&s.conn, BLE_HS_CONN_HANDLE_NONE);
    atomic_store(&s.secure, false);
    queue_event(ITEM_CLOSED, 0);
    advertise(true);
}

static int on_gap(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            on_connect(event->connect.conn_handle);
        } else {
            advertise(true);
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        on_disconnect(event->disconnect.reason);
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (event->adv_complete.reason == BLE_HS_ETIMEOUT) {
            advertise(false);
        }
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        on_encryption(event->enc_change.conn_handle, event->enc_change.status);
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        return BLE_GAP_REPEAT_PAIRING_IGNORE;  // never replace a stored key
    case BLE_GAP_EVENT_CONN_UPDATE:
        if (event->conn_update.status != 0) {
            ESP_LOGI(TAG, "new timing refused, status %d", event->conn_update.status);
        }
        note_interval(event->conn_update.conn_handle);
        queue_event(ITEM_TIMING, 0);
        break;
    case BLE_GAP_EVENT_MTU:
        queue_event(ITEM_ATT, att_payload(event->mtu.conn_handle));
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s.to_phone_handle) {
            if (event->subscribe.cur_notify && atomic_load(&s.secure)) {
                queue_event(ITEM_OPEN, att_payload(event->subscribe.conn_handle));
            } else {
                queue_event(ITEM_CLOSED, 0);
            }
        }
        break;
    default:
        break;
    }
    return 0;
}

static void on_sync(void)
{
    // A fixed address of our own, derived from the chip's. Phones that remember
    // this chip from other firmware then do not reconnect to PocketNIC.
    uint8_t addr[6];
    int rc = ble_hs_util_ensure_addr(0);
    rc = rc ? rc : ble_hs_id_copy_addr(BLE_ADDR_PUBLIC, addr, NULL);
    addr[0] ^= 0x50;
    addr[5] |= 0xc0;  // marks a static random address
    rc = rc ? rc : ble_hs_id_set_rnd(addr);
    s.own_addr_type = BLE_OWN_ADDR_RANDOM;
    if (rc != 0) {
        ESP_LOGE(TAG, "no usable BLE address");
        return;
    }
    if (SECURE) {
        // Only now: NimBLE may install its own store while it starts.
        owner_install();
        ble_hs_misc_restore_irks();
        refresh_pairing();
    }
    advertise(true);
}

static void on_reset(int reason) { ESP_LOGE(TAG, "BLE host reset, reason %d", reason); }

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// ---- Public API --------------------------------------------------------------------

static esp_err_t create_netif(void)
{
    static const struct esp_netif_netstack_config STACK = {.lwip = {.init_fn = ble_netif_init, .input_fn = NETIF_INPUT}};
    const esp_netif_inherent_config_t base = {
        .if_key = "BLE_POCKETNIC", .if_desc = "ble", .route_prio = s.cfg.route_prio,
#if IDF6
        .mtu = IP_MTU,
#endif
    };
    const esp_netif_driver_ifconfig_t driver = {.handle = &s, .transmit = driver_transmit};
    const esp_netif_config_t cfg = {.base = &base, .driver = &driver, .stack = &STACK};
    s.netif = esp_netif_new(&cfg);
    ESP_RETURN_ON_FALSE(s.netif, ESP_ERR_NO_MEM, TAG, "cannot create the interface");
    esp_netif_action_start(s.netif, NULL, 0, NULL);
    return ESP_OK;
}

static esp_err_t start_ble(void)
{
    ESP_RETURN_ON_ERROR(nimble_port_init(), TAG, "BLE");
    // Start from nothing: other Bluetooth code may have left its settings here. No
    // store_status_cb on purpose, the store has room for the owner only.
    s.others_cfg = ble_hs_cfg;
    s.others_mtu = ble_att_preferred_mtu();
    ble_hs_cfg = (struct ble_hs_cfg){.sync_cb = on_sync, .reset_cb = on_reset};
    if (SECURE) {
        ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
        ble_hs_cfg.sm_bonding = 1;
        ble_hs_cfg.sm_sc = 1;
        // Not sm_sc_only: NimBLE then also demands a code entered by the user for
        // every attribute, and refuses a phone that paired without one. A key from
        // legacy pairing is refused by our own store instead.
        ble_hs_cfg.sm_sc_only = 0;
        ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
        ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
        ble_store_config_init();  // for the board's own identity; see on_sync() for the phone's key
    }
    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(SERVICES);
    rc = rc ? rc : ble_gatts_add_svcs(SERVICES);
    rc = rc ? rc : ble_svc_gap_device_name_set(s.cfg.device_name);
    rc = rc ? rc : ble_att_set_preferred_mtu(PDU_MAX + 3);
    if (rc != 0) {
        ESP_LOGE(TAG, "BLE service setup failed, rc=%d", rc);
        nimble_port_deinit();
        ble_hs_cfg = s.others_cfg;
        return ESP_FAIL;
    }
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

// Everything that is not Bluetooth. Created once and kept, so that a stop cannot pull
// the interface or a queue away from another task.
static esp_err_t prepare(void)
{
    static const pnic_ops_t OPS = {.send = link_send, .packet = link_packet, .state = link_state};
    s.rx = s.rx ? s.rx : xMessageBufferCreate(RX_QUEUE);
    s.tx = s.tx ? s.tx : xMessageBufferCreate(TX_QUEUE);
    s.parked = s.parked ? s.parked : xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(s.rx && s.tx && s.parked, ESP_ERR_NO_MEM, TAG, "no memory for queues");
    if (!s.netif) {
        ESP_RETURN_ON_ERROR(create_netif(), TAG, "interface");
    }
    pnic_link_init(&s.link, &OPS, NULL, s.reassembly, sizeof(s.reassembly), WINDOW);
    ESP_RETURN_ON_FALSE(xTaskCreate(worker, "pocketnic", 4096, NULL, 19, &s.worker) == pdPASS, ESP_ERR_NO_MEM, TAG,
                        "cannot create the task");
    if (report_init(s.worker)) {
        report_restart();
    } else {
        ESP_LOGW(TAG, "no memory for reports, going on without");
    }
    return ESP_OK;
}

// Start, stop and forget may come from different tasks, such as a button and a menu.
static atomic_flag busy = ATOMIC_FLAG_INIT;

static esp_err_t start(const pocketnic_config_t *config)
{
    ESP_RETURN_ON_FALSE(!atomic_load(&s.running), ESP_ERR_INVALID_STATE, TAG, "already started");
    ESP_RETURN_ON_FALSE(config && config->device_name && strlen(config->device_name) <= 8, ESP_ERR_INVALID_ARG, TAG,
                        "device name is missing or longer than 8 bytes");
    if (!SECURE) {
        ESP_LOGE(TAG, "BUILT WITHOUT PAIRING OR ENCRYPTION: development only");
    }
    s.cfg = *config;
    atomic_store(&s.conn, BLE_HS_CONN_HANDLE_NONE);
    if (!s.worker) {
        ESP_RETURN_ON_ERROR(prepare(), TAG, "start");
    }
    esp_netif_set_route_prio(s.netif, s.cfg.route_prio);
    atomic_store(&s.running, true);  // the BLE host may be ready before start_ble() returns
    esp_err_t err = start_ble();
    if (err != ESP_OK) {
        atomic_store(&s.running, false);
    }
    return err;
}

static esp_err_t stop(void)
{
    ESP_RETURN_ON_FALSE(atomic_load(&s.running), ESP_ERR_INVALID_STATE, TAG, "not running");
    // NimBLE cannot stop a host that is still coming up.
    for (int ms = 0; !ble_hs_synced(); ms += 10) {
        ESP_RETURN_ON_FALSE(ms < HOST_WAIT_MS, ESP_ERR_TIMEOUT, TAG, "BLE is not ready, cannot stop it");
        vTaskDelay(pdMS_TO_TICKS(10) + 1);
    }
    atomic_store(&s.running, false);  // no advertising from here on
    int rc = nimble_port_stop();      // disconnects the phone and ends the host task
    if (rc != 0) {
        ESP_LOGE(TAG, "cannot stop BLE, rc=%d", rc);
        atomic_store(&s.running, true);
        return ESP_FAIL;
    }
    atomic_store(&s.conn, BLE_HS_CONN_HANDLE_NONE);
    atomic_store(&s.secure, false);
    atomic_store(&s.interval, 0);
    atomic_store(&s.latency, 0);
    // The host task is gone, so this task may write to the queue now. The worker must
    // have left BLE before its memory is freed.
    const uint8_t item = ITEM_STOPPED;
    while (xMessageBufferSend(s.rx, &item, sizeof(item), 0) != sizeof(item)) {
        xTaskNotifyGive(s.worker);
        vTaskDelay(1);
    }
    xTaskNotifyGive(s.worker);
    xSemaphoreTake(s.parked, portMAX_DELAY);
    if (s.can_forget) {
        ble_npl_event_deinit(&s.forget);
        s.can_forget = false;
    }
    ble_att_set_preferred_mtu(s.others_mtu);
    esp_err_t err = nimble_port_deinit();
    ble_hs_cfg = s.others_cfg;
    ESP_RETURN_ON_ERROR(err, TAG, "BLE");
    ESP_LOGI(TAG, "stopped, Bluetooth is free");
    return ESP_OK;
}

static void forget_on_host(struct ble_npl_event *ev)
{
    uint16_t conn = atomic_load(&s.conn);
    owner_forget();
    refresh_pairing();
    if (conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    ESP_LOGI(TAG, "phone forgotten, ready to pair");
}

static esp_err_t forget(void)
{
    ESP_RETURN_ON_FALSE(SECURE && atomic_load(&s.running) && ble_hs_synced(), ESP_ERR_INVALID_STATE, TAG, "not running");
    if (!s.can_forget) {
        ble_npl_event_init(&s.forget, forget_on_host, NULL);
        s.can_forget = true;
    }
    ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s.forget);  // the BLE host owns the key store
    return ESP_OK;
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
    esp_err_t err = forget();
    atomic_flag_clear(&busy);
    return err;
}

esp_netif_t *pocketnic_netif(void) { return s.netif; }

void pocketnic_get_status(pocketnic_status_t *out)
{
    // Counters are read without a lock: each is one aligned word.
    *out = (pocketnic_status_t){
        .link = s.link.stats, .tx_queue_full = atomic_load(&s.tx_full), .tx_foreign_source = atomic_load(&s.tx_foreign),
        .rx_queue_full = atomic_load(&s.rx_full), .rx_no_memory = atomic_load(&s.rx_nomem), .att_payload = s.link.pdu_max,
        .conn_interval_us_div_1250 = atomic_load(&s.interval), .dns.addr = atomic_load(&s.dns_ip), .connected = s.link.connected,
        .up = s.netif_up,
        .paired = atomic_load(&s.paired), .encrypted = SECURE && atomic_load(&s.secure)};
}
