// SPDX-License-Identifier: Apache-2.0
// See pnic_owner.h.
#include "pnic_owner.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "pocketnic";
static const char *SPACE = "pocketnic", *KEY = "owner";

enum { VERSION = 1, SUBSCRIPTIONS = 4, KEY_SIZE = 16 };
enum { HAS_KEY = 1, HAS_IRK = 2, AUTHENTICATED = 4 };

// Our own layout, because NimBLE's differs between versions.
typedef struct {
    uint8_t flags, ltk[KEY_SIZE], irk[KEY_SIZE];
} half_t;

static struct __attribute__((packed)) {
    uint8_t version, addr_type, addr[6];
    half_t ours, peers;
    struct __attribute__((packed)) {
        uint16_t handle;  // 0: free
        uint8_t flags, changed;
    } subscriptions[SUBSCRIPTIONS];
} o;

static int save(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(SPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, KEY, &o, sizeof(o));
        err = err == ESP_OK ? nvs_commit(h) : err;
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot store the phone's key: %s", esp_err_to_name(err));
        return BLE_HS_ESTORE_FAIL;
    }
    return 0;
}

static void load(void)
{
    nvs_handle_t h;
    size_t len = sizeof(o);
    esp_err_t err = nvs_open(SPACE, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_blob(h, KEY, &o, &len);
        nvs_close(h);
    }
    if (err != ESP_OK || len != sizeof(o) || o.version != VERSION) {
        memset(&o, 0, sizeof(o));
    }
}

bool pnic_owner_exists(void) { return (o.ours.flags & HAS_KEY) && (o.peers.flags & HAS_KEY); }

static bool same(const ble_addr_t *a) { return (a->type & 1) == o.addr_type && memcmp(a->val, o.addr, 6) == 0; }

bool pnic_owner_is(const ble_addr_t *peer) { return pnic_owner_exists() && same(peer); }

// NimBLE asks for "anybody" with an empty address.
static bool matches(const ble_addr_t *a, uint8_t index)
{
    return index == 0 && pnic_owner_exists() && (ble_addr_cmp(a, BLE_ADDR_ANY) == 0 || same(a));
}

static ble_addr_t address(void)
{
    ble_addr_t a = {.type = o.addr_type};
    memcpy(a.val, o.addr, 6);
    return a;
}

// Finds the subscription with this handle, or the index-th one if the handle is 0.
static int find(uint16_t handle, uint8_t index)
{
    for (int i = 0; i < SUBSCRIPTIONS; i++) {
        if (o.subscriptions[i].handle && (!handle || o.subscriptions[i].handle == handle) && index-- == 0) {
            return i;
        }
    }
    return -1;
}

static int read_item(int type, const union ble_store_key *key, union ble_store_value *value)
{
    if (type == BLE_STORE_OBJ_TYPE_OUR_SEC || type == BLE_STORE_OBJ_TYPE_PEER_SEC) {
        if (!matches(&key->sec.peer_addr, key->sec.idx)) {
            return BLE_HS_ENOENT;
        }
        const half_t *half = type == BLE_STORE_OBJ_TYPE_OUR_SEC ? &o.ours : &o.peers;
        struct ble_store_value_sec *v = &value->sec;
        memset(v, 0, sizeof(*v));
        v->peer_addr = address();
        v->key_size = KEY_SIZE;
        v->ltk_present = 1;
        v->sc = 1;
        v->authenticated = !!(half->flags & AUTHENTICATED);
        v->irk_present = !!(half->flags & HAS_IRK);
        memcpy(v->ltk, half->ltk, KEY_SIZE);
        memcpy(v->irk, half->irk, KEY_SIZE);
        return 0;
    }
    if (type == BLE_STORE_OBJ_TYPE_CCCD) {
        int i = matches(&key->cccd.peer_addr, 0) ? find(key->cccd.chr_val_handle, key->cccd.idx) : -1;
        if (i < 0) {
            return BLE_HS_ENOENT;
        }
        memset(&value->cccd, 0, sizeof(value->cccd));
        value->cccd.peer_addr = address();
        value->cccd.chr_val_handle = o.subscriptions[i].handle;
        value->cccd.flags = o.subscriptions[i].flags;
        value->cccd.value_changed = o.subscriptions[i].changed;
        return 0;
    }
    return BLE_HS_ENOENT;
}

static int write_key(half_t *half, const struct ble_store_value_sec *v)
{
    // Legacy pairing can be broken by anyone listening. A build may allow it for other
    // Bluetooth code, but such a key never makes a phone the owner.
    if (!v->sc || !v->ltk_present || v->key_size != KEY_SIZE) {
        ESP_LOGW(TAG, "refused a phone with weak pairing");
        return BLE_HS_ENOTSUP;
    }
    if (!same(&v->peer_addr)) {
        if (pnic_owner_exists()) {
            return BLE_HS_ENOTSUP;  // only pnic_owner_forget() makes room
        }
        memset(&o, 0, sizeof(o));
        o.version = VERSION;
        o.addr_type = v->peer_addr.type & 1;
        memcpy(o.addr, v->peer_addr.val, 6);
    }
    o.version = VERSION;
    half->flags = HAS_KEY | (v->irk_present ? HAS_IRK : 0) | (v->authenticated ? AUTHENTICATED : 0);
    memcpy(half->ltk, v->ltk, KEY_SIZE);
    memcpy(half->irk, v->irk, KEY_SIZE);
    return save();
}

static int write_item(int type, const union ble_store_value *value)
{
    if (type == BLE_STORE_OBJ_TYPE_OUR_SEC) {
        return write_key(&o.ours, &value->sec);
    }
    if (type == BLE_STORE_OBJ_TYPE_PEER_SEC) {
        return write_key(&o.peers, &value->sec);
    }
    if (type == BLE_STORE_OBJ_TYPE_CCCD) {
        const struct ble_store_value_cccd *v = &value->cccd;
        if (!pnic_owner_is(&v->peer_addr) || !v->chr_val_handle) {
            return BLE_HS_ENOENT;
        }
        int i = find(v->chr_val_handle, 0);
        for (int k = 0; i < 0 && k < SUBSCRIPTIONS; k++) {
            i = o.subscriptions[k].handle ? -1 : k;
        }
        if (i < 0) {  // from older firmware with other handles: the oldest goes, but not "services have changed"
            uint16_t changed = 0;
            ble_gatts_find_chr(BLE_UUID16_DECLARE(0x1801), BLE_UUID16_DECLARE(0x2a05), NULL, &changed);
            int k = o.subscriptions[0].handle == changed;
            memmove(&o.subscriptions[k], &o.subscriptions[k + 1], (SUBSCRIPTIONS - 1 - k) * sizeof(o.subscriptions[0]));
            i = SUBSCRIPTIONS - 1;
        }
        if (o.subscriptions[i].handle == v->chr_val_handle && o.subscriptions[i].flags == v->flags &&
            o.subscriptions[i].changed == v->value_changed) {
            return 0;  // spare the flash
        }
        o.subscriptions[i].handle = v->chr_val_handle;
        o.subscriptions[i].flags = (uint8_t)v->flags;  // only two bits are defined
        o.subscriptions[i].changed = v->value_changed;
        return save();
    }
    return BLE_HS_ENOTSUP;
}

static int delete_item(int type, const union ble_store_key *key)
{
    if (type == BLE_STORE_OBJ_TYPE_CCCD) {
        int i = matches(&key->cccd.peer_addr, 0) ? find(key->cccd.chr_val_handle, key->cccd.idx) : -1;
        if (i >= 0) {
            memset(&o.subscriptions[i], 0, sizeof(o.subscriptions[i]));
            return save();
        }
    }
    return BLE_HS_ENOENT;  // NimBLE itself may not delete the owner
}

void pnic_owner_install(void)
{
    load();
    ble_hs_cfg.store_read_cb = read_item;
    ble_hs_cfg.store_write_cb = write_item;
    ble_hs_cfg.store_delete_cb = delete_item;
}

void pnic_owner_forget(void)
{
    memset(&o, 0, sizeof(o));
    save();
}
