// SPDX-License-Identifier: Apache-2.0
// See pnic_radio.h.
#include "pnic_radio.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_check.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "nvs.h"
#include "pnic_owner.h"
#include "pnic_report.h"
#include "pnic_share.h"
#include "pnic_voice.h"
#include "pnic_worker.h"

#if CONFIG_POCKETNIC_INSECURE_NO_PAIRING
#define SECURE 0
#else
#define SECURE 1
#if !CONFIG_BT_NIMBLE_SM_SC || !CONFIG_BT_NIMBLE_NVS_PERSIST
#error "PocketNIC needs CONFIG_BT_NIMBLE_SM_SC=y and CONFIG_BT_NIMBLE_NVS_PERSIST=y"
#endif
// Our Kconfig sets this for these versions, except in a prebuilt ESP-IDF or an old sdkconfig.
#if CONFIG_IDF_TARGET_ESP32P4 && !CONFIG_BT_NIMBLE_CRYPTO_STACK_MBEDTLS && \
    (ESP_IDF_VERSION == ESP_IDF_VERSION_VAL(5, 5, 5) || ESP_IDF_VERSION == ESP_IDF_VERSION_VAL(6, 0, 2) || \
     ESP_IDF_VERSION == ESP_IDF_VERSION_VAL(6, 1, 0))
#error "This ESP-IDF cannot pair on ESP32-P4: update it, or set CONFIG_BT_NIMBLE_CRYPTO_STACK_MBEDTLS=y"
#endif
#endif

#if ARDUINO && __has_include("esp32-hal-alloc-ble-mem.h")
#include "esp32-hal-alloc-ble-mem.h"  // without it Arduino gives Bluetooth's memory away at the start
#endif

// NimBLE functions without a public header.
void ble_store_config_init(void);
int ble_hs_misc_restore_irks(void);

static const char *TAG = "pocketnic";

enum {
    PDU_MAX = PNIC_PDU_MAX,
    SESSION_WAIT_MS = 10000,  // then a central without a session is disconnected
    PAIRING_WAIT_MS = 45000,  // the same while unpaired: the user has to answer a prompt
    FAST_ITVL_MAX = 24,       // 30 ms, in units of 1.25 ms
    SPARE_MBUFS = 6,          // left for the BLE host's own responses
    HOST_WAIT_MS = 3000,      // for the BLE host to come up, before it can be stopped
};

// 7E570101-2C4B-4B0E-9A53-6F1D0C9E4A10 (service), ...02 to phone, ...03 to board.
#define PNIC_UUID(n) \
    BLE_UUID128_INIT(0x10, 0x4a, 0x9e, 0x0c, 0x1d, 0x6f, 0x53, 0x9a, 0x0e, 0x4b, 0x4b, 0x2c, n, 0x01, 0x57, 0x7e)
static const ble_uuid128_t SERVICE = PNIC_UUID(0x01);
static const ble_uuid128_t TO_PHONE = PNIC_UUID(0x02);
static const ble_uuid128_t TO_BOARD = PNIC_UUID(0x03);

static struct {
    char name[9];
    struct ble_npl_event forget;
    bool can_forget;  // the event above exists
    struct ble_hs_cfg others_cfg;  // what other Bluetooth code had set, put back by a stop
    uint16_t others_mtu;
    uint16_t to_phone_handle;
    uint8_t own_addr_type;
    atomic_bool running;  // from pnic_radio_start() to pnic_radio_halt()
    atomic_bool paired;
    atomic_bool secure;  // the current connection may carry data
    atomic_bool unseen;  // advertising should run, but does not
    atomic_uint_fast16_t conn, interval, latency;
    atomic_int last_disconnect;
    atomic_uint_fast32_t idle_since;  // tick when a central connected or lost its session
} s = {.conn = BLE_HS_CONN_HANDLE_NONE};

// ---- For the worker task ---------------------------------------------------------

bool pnic_radio_connected(void) { return atomic_load(&s.conn) != BLE_HS_CONN_HANDLE_NONE; }

bool pnic_radio_is_slow(void) { return atomic_load(&s.interval) > FAST_ITVL_MAX || atomic_load(&s.latency) > 0; }

// While packets flow, meet the phone every 15-30 ms. When it is quiet, the phone
// calls every 60 ms and the board answers every 15th call, 0.9 s apart; the board
// can still start by itself at the next call. Within Apple's limits (QA1931).
// Rarer calls with fewer skipped (180 ms, every 5th) also spare the phone, but
// speeding up again took 2-5 s instead of 1.4 s and slowed every first request.
// These are requests: the phone decides.
bool pnic_radio_ask(bool fast)
{
    static const struct ble_gap_upd_params FAST = {.itvl_min = 12, .itvl_max = FAST_ITVL_MAX, .supervision_timeout = 400};
    static const struct ble_gap_upd_params SLOW = {
        .itvl_min = 36, .itvl_max = 48, .latency = 14, .supervision_timeout = 600};
    int rc = ble_gap_update_params(atomic_load(&s.conn), fast ? &FAST : &SLOW);
    if (rc != 0) {
        ESP_LOGD(TAG, "timing request failed, rc=%d", rc);
    }
    return rc == 0;
}

bool pnic_radio_send(const uint8_t *pdu, size_t len)
{
    if (os_msys_num_free() <= SPARE_MBUFS) {
        return false;
    }
    struct os_mbuf *om = ble_hs_mbuf_from_flat(pdu, len);
    return om && ble_gatts_notify_custom(atomic_load(&s.conn), s.to_phone_handle, om) == 0;
}

void pnic_radio_session_changed(void) { atomic_store(&s.idle_since, xTaskGetTickCount()); }

// Another app or phone must not be able to occupy the board by just connecting.
void pnic_radio_drop_silent_phone(void)
{
    uint16_t conn = atomic_load(&s.conn);
    if (conn == BLE_HS_CONN_HANDLE_NONE) {
        return;
    }
    TickType_t limit = pdMS_TO_TICKS(SECURE && !atomic_load(&s.paired) ? PAIRING_WAIT_MS : SESSION_WAIT_MS);
    if (xTaskGetTickCount() - atomic_load(&s.idle_since) > limit) {
        ESP_LOGW(TAG, "no session, disconnecting");
        pocketnic_report(true, "A phone connected but did not start PocketNIC, disconnected it");
        atomic_store(&s.idle_since, xTaskGetTickCount());
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }
}

// ---- NimBLE host task ------------------------------------------------------------

static void queue_event(uint8_t kind, uint8_t value)
{
    uint8_t item[2] = {kind, value};
    if (!pnic_worker_post(item, sizeof(item))) {
        ESP_LOGE(TAG, "connection event lost");
    }
}

static uint8_t att_payload(uint16_t conn)
{
    uint16_t mtu = ble_att_mtu(conn);
    return mtu < 3 ? 0 : mtu - 3 > PDU_MAX ? PDU_MAX : mtu - 3;
}

static void (*_Atomic on_voice)(const uint8_t *pdu, size_t len);

void pnic_radio_on_voice(void (*take)(const uint8_t *pdu, size_t len)) { atomic_store(&on_voice, take); }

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
    if (pnic_share_owns(item + 1, len)) {
        pnic_radio_session_changed();  // it needs no session, only the time to finish
        int result = pnic_share_receive(item + 1, len);
        pnic_worker_wake();
        return result;
    }
    if (atomic_load(&on_voice) && pnic_voice_owns(item + 1, len)) {
        atomic_load(&on_voice)(item + 1, len);
        return 0;
    }
    pnic_worker_post(item, len + 1);  // if it is lost, the link sees a gap and drops the packet
    return 0;
}

// Subscribing is what makes a phone show its pairing prompt.
#define NOTIFY_FLAGS (BLE_GATT_CHR_F_NOTIFY | (SECURE ? BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC : 0))
// With an answer only for what the user shares: pnic_share.h.
#define WRITE_FLAGS (BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE | (SECURE ? BLE_GATT_CHR_F_WRITE_ENC : 0))

static const struct ble_gatt_svc_def SERVICES[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = &SERVICE.u,
     .characteristics =
         (struct ble_gatt_chr_def[]){
             {.uuid = &TO_PHONE.u, .access_cb = on_access, .flags = NOTIFY_FLAGS, .val_handle = &s.to_phone_handle},
             {.uuid = &TO_BOARD.u, .access_cb = on_access, .flags = WRITE_FLAGS},
             {0}}},
    {0}};

// A phone remembers the service of a paired board and does not look again by itself.
// Count up with every change of SERVICES, so that a phone hears about it once.
enum { SERVICES_VERSION = 2 };

static uint8_t announced_version(void)
{
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open("pocketnic", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "services", &v);
        nvs_close(h);
    }
    return v;
}

static void set_announced_version(void)
{
    nvs_handle_t h;
    if (nvs_open("pocketnic", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "services", SERVICES_VERSION);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void announce_services(void)
{
    if (announced_version() == SERVICES_VERSION) {
        return;
    }
    if (pnic_owner_exists()) {
        ESP_LOGI(TAG, "telling the phone about the new service");
        ble_svc_gatt_changed(1, 0xffff);  // goes out with the next encrypted connection
    } else {
        set_announced_version();
    }
}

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
        .name = (const uint8_t *)s.name, .name_len = strlen(s.name), .name_is_complete = 1,
    };
    struct ble_gap_adv_params params = {.conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN,
                                        .itvl_min = fast ? 32 : 244, .itvl_max = fast ? 32 : 244};
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc == 0) {
        rc = ble_gap_adv_start(s.own_addr_type, NULL, fast ? 30000 : BLE_HS_FOREVER, &params, on_gap, NULL);
    }
    bool failed = rc != 0 && rc != BLE_HS_EALREADY;
    if (atomic_exchange(&s.unseen, failed) != failed) {
        ESP_LOGW(TAG, "advertising %s, rc=%d", failed ? "failed, trying again" : "works again", rc);
        pnic_worker_wake();
    }
}

// While connected, and after a stop, it should not run.
bool pnic_radio_unseen(void) { return atomic_load(&s.unseen) && atomic_load(&s.running) && !pnic_radio_connected(); }

void pnic_radio_be_seen(void)
{
    if (pnic_radio_unseen() && ble_hs_synced()) {  // on_disconnect() and on_sync() advertise by themselves
        advertise(true);
    }
}

// Opens or closes the board for new pairings.
static void refresh_pairing(void)
{
    atomic_store(&s.paired, pnic_owner_exists());
    // NimBLE answers every pairing request with "not supported" at level 1. A
    // phone that is already bonded does not need to pair and is unaffected.
    ble_hs_cfg.sm_sec_lvl = pnic_owner_exists() ? 1 : 0;
}

static void on_encryption(uint16_t conn, int status)
{
    struct ble_gap_conn_desc d;
    refresh_pairing();
    bool ok = status == 0 && ble_gap_conn_find(conn, &d) == 0 && d.sec_state.encrypted && d.sec_state.bonded &&
              d.sec_state.key_size == 16 && pnic_owner_is(&d.peer_id_addr);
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
    atomic_store(&s.unseen, false);
    pnic_worker_wake();
    note_interval(conn);
    // Requests only; the phone decides.
    ble_gap_set_data_len(conn, 251, 2120);
    ble_gap_set_prefered_le_phy(conn, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, 0);
}

static void on_disconnect(int reason)
{
    ESP_LOGI(TAG, "disconnected, reason 0x%x", reason);
    if (atomic_load(&s.secure)) {  // strangers are not worth a line
        atomic_store(&s.last_disconnect, reason);
        pnic_report_disconnect(reason);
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
        pnic_share_closed();
        on_disconnect(event->disconnect.reason);
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (event->adv_complete.reason == BLE_HS_ETIMEOUT) {
            advertise(false);
        } else if (event->adv_complete.reason != 0) {  // 0: a phone has connected
            atomic_store(&s.unseen, true);
            pnic_worker_wake();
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
    case BLE_GAP_EVENT_NOTIFY_TX:
        // Only that announcement goes out as an indication.
        if (event->notify_tx.indication && event->notify_tx.status == BLE_HS_EDONE) {
            ESP_LOGI(TAG, "the phone knows the new service");
            set_announced_version();
        }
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
        pnic_owner_install();
        ble_hs_misc_restore_irks();
        refresh_pairing();
        announce_services();
    }
    advertise(true);
}

static void on_reset(int reason) { ESP_LOGE(TAG, "BLE host reset, reason %d", reason); }

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// ---- For the public API ----------------------------------------------------------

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
    rc = rc ? rc : ble_svc_gap_device_name_set(s.name);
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

bool pnic_radio_running(void) { return atomic_load(&s.running); }

esp_err_t pnic_radio_start(const char *name)
{
    if (!SECURE) {
        ESP_LOGE(TAG, "BUILT WITHOUT PAIRING OR ENCRYPTION: development only");
    }
    strlcpy(s.name, name, sizeof(s.name));
    atomic_store(&s.conn, BLE_HS_CONN_HANDLE_NONE);
    atomic_store(&s.unseen, false);
    atomic_store(&s.running, true);  // the BLE host may be ready before start_ble() returns
    esp_err_t err = start_ble();
    if (err != ESP_OK) {
        atomic_store(&s.running, false);
    }
    return err;
}

esp_err_t pnic_radio_halt(void)
{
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
    return ESP_OK;
}

esp_err_t pnic_radio_free(void)
{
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
    pnic_owner_forget();
    refresh_pairing();
    if (conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    ESP_LOGI(TAG, "phone forgotten, ready to pair");
}

esp_err_t pnic_radio_forget(void)
{
    ESP_RETURN_ON_FALSE(SECURE && atomic_load(&s.running) && ble_hs_synced(), ESP_ERR_INVALID_STATE, TAG, "not running");
    if (!s.can_forget) {
        ble_npl_event_init(&s.forget, forget_on_host, NULL);
        s.can_forget = true;
    }
    ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s.forget);  // the BLE host owns the key store
    return ESP_OK;
}

void pnic_radio_status(pocketnic_status_t *out)
{
    out->conn_interval_us_div_1250 = atomic_load(&s.interval);
    out->paired = atomic_load(&s.paired);
    out->encrypted = SECURE && atomic_load(&s.secure);
    out->last_disconnect = atomic_load(&s.last_disconnect);
}
