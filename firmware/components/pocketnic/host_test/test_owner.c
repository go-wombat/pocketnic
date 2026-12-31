// SPDX-License-Identifier: Apache-2.0
// The store must keep exactly one phone, whatever NimBLE or a stranger does.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "../src/pnic_owner.h"
#include "nvs.h"

#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
enum { OURS = BLE_STORE_OBJ_TYPE_OUR_SEC, PEERS = BLE_STORE_OBJ_TYPE_PEER_SEC, CCCD = BLE_STORE_OBJ_TYPE_CCCD };

// ---- Flash
static uint8_t flash[512];
static size_t stored;
static int writes;
static bool broken;
esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *h) { (void)space; (void)mode; *h = 1; return broken ? ESP_FAIL : ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *len)
{
    (void)h; (void)key;
    if (!stored || stored > *len) return ESP_FAIL;
    memcpy(out, flash, stored);
    *len = stored;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *in, size_t len)
{
    (void)h; (void)key;
    CHECK(len <= sizeof(flash));
    memcpy(flash, in, stored = len);
    writes++;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
const char *esp_err_to_name(esp_err_t err) { (void)err; return ""; }
__typeof__(ble_hs_cfg) ble_hs_cfg;

// ---- Helpers
static ble_addr_t phone(uint8_t n) { return (ble_addr_t){.type = 1, .val = {n, n, n, n, n, n}}; }
static union ble_store_value key(uint8_t n)
{
    union ble_store_value v = {.sec = {.peer_addr = phone(n), .key_size = 16, .ltk_present = 1, .irk_present = 1, .sc = 1}};
    memset(v.sec.ltk, n, 16);
    memset(v.sec.irk, n + 100, 16);
    return v;
}
static int put(int type, union ble_store_value v) { return ble_hs_cfg.store_write_cb(type, &v); }
static int get(int type, ble_addr_t who, uint8_t index, union ble_store_value *v)
{
    return ble_hs_cfg.store_read_cb(type, &(union ble_store_key){.sec = {.peer_addr = who, .idx = index}}, v);
}
static bool pair(uint8_t n) { return put(OURS, key(n)) == 0 && put(PEERS, key(n)) == 0; }
static union ble_store_value subscription(uint8_t n, uint16_t handle)
{
    return (union ble_store_value){.cccd = {.peer_addr = phone(n), .chr_val_handle = handle, .flags = 1}};
}

int main(void)
{
    union ble_store_value v;
    ble_addr_t one = phone(1), two = phone(2);
    pnic_owner_install();
    CHECK(!pnic_owner_exists() && get(PEERS, *BLE_ADDR_ANY, 0, &v) == BLE_HS_ENOENT);

    // Weak keys never make an owner.
    v = key(1); v.sec.sc = 0;
    CHECK(put(OURS, v) != 0 && put(PEERS, v) != 0);
    v = key(1); v.sec.key_size = 7;
    CHECK(put(OURS, v) != 0);
    v = key(1); v.sec.ltk_present = 0;
    CHECK(put(OURS, v) != 0 && !pnic_owner_exists() && writes == 0);

    // Half a pairing is no owner and does not block the next phone.
    CHECK(put(OURS, key(2)) == 0 && !pnic_owner_exists() && get(OURS, two, 0, &v) == BLE_HS_ENOENT);
    CHECK(pair(1) && pnic_owner_exists() && pnic_owner_is(&one) && !pnic_owner_is(&two));
    CHECK(get(PEERS, one, 0, &v) == 0 && v.sec.ltk[0] == 1 && v.sec.irk[15] == 101 && v.sec.sc && v.sec.key_size == 16);

    // NimBLE lists all keys by counting up, and marks resolved addresses with type + 2.
    CHECK(get(PEERS, *BLE_ADDR_ANY, 0, &v) == 0 && get(PEERS, *BLE_ADDR_ANY, 1, &v) == BLE_HS_ENOENT);
    ble_addr_t resolved = one;
    resolved.type = 3;
    CHECK(pnic_owner_is(&resolved));

    // Nobody can replace or remove the owner.
    CHECK(put(OURS, key(2)) != 0 && put(PEERS, key(2)) != 0 && pnic_owner_is(&one));
    CHECK(ble_hs_cfg.store_delete_cb(PEERS, &(union ble_store_key){.sec = {.peer_addr = one}}) != 0 && pnic_owner_is(&one));

    // Subscriptions: the owner's only, a few, without wearing the flash out.
    CHECK(put(CCCD, subscription(2, 9)) != 0);
    for (uint16_t h = 1; h <= 4; h++) CHECK(put(CCCD, subscription(1, h)) == 0);
    int before = writes;
    CHECK(put(CCCD, subscription(1, 3)) == 0 && writes == before);
    union ble_store_key third = {.cccd = {.peer_addr = one, .chr_val_handle = 3}}, second = {.cccd = {.peer_addr = one, .idx = 1}};
    CHECK(ble_hs_cfg.store_read_cb(CCCD, &third, &v) == 0 && v.cccd.chr_val_handle == 3 && v.cccd.flags == 1);
    CHECK(ble_hs_cfg.store_read_cb(CCCD, &second, &v) == 0 && v.cccd.chr_val_handle == 2);
    // Newer firmware may number them differently: then the oldest one goes.
    CHECK(put(CCCD, subscription(1, 5)) == 0 && ble_hs_cfg.store_read_cb(CCCD, &second, &v) == 0 && v.cccd.chr_val_handle == 3);
    union ble_store_key first = {.cccd = {.peer_addr = one, .chr_val_handle = 1}}, fifth = {.cccd = {.peer_addr = one, .chr_val_handle = 5}};
    CHECK(ble_hs_cfg.store_read_cb(CCCD, &first, &v) == BLE_HS_ENOENT && ble_hs_cfg.store_read_cb(CCCD, &fifth, &v) == 0);
    CHECK(ble_hs_cfg.store_delete_cb(CCCD, &third) == 0 && ble_hs_cfg.store_read_cb(CCCD, &third, &v) == BLE_HS_ENOENT);

    // A restart keeps the owner, damaged flash does not invent one.
    pnic_owner_install();
    CHECK(pnic_owner_is(&one) && get(OURS, one, 0, &v) == 0 && v.sec.ltk[15] == 1);
    flash[0]++;
    pnic_owner_install();
    CHECK(!pnic_owner_exists());
    flash[0]--;
    stored--;
    pnic_owner_install();
    CHECK(!pnic_owner_exists());

    // Forgetting makes room, also across a restart.
    CHECK(pair(1));
    pnic_owner_forget();
    CHECK(!pnic_owner_exists());
    pnic_owner_install();
    CHECK(!pnic_owner_exists() && pair(2) && pnic_owner_is(&two));

    broken = true;
    pnic_owner_forget();
    CHECK(put(OURS, key(1)) == BLE_HS_ESTORE_FAIL);
    puts("owner: all tests passed");
}
