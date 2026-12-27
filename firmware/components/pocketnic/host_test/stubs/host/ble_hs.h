// The part of NimBLE that owner.c uses.
#pragma once
#include <stdint.h>
#include <string.h>
typedef struct { uint8_t type, val[6]; } ble_addr_t;
#define BLE_ADDR_ANY (&(ble_addr_t){0})
static inline int ble_addr_cmp(const ble_addr_t *a, const ble_addr_t *b)
{
    return a->type != b->type ? a->type - b->type : memcmp(a->val, b->val, 6);
}
enum { BLE_HS_ENOENT = 5, BLE_HS_ENOTSUP = 8, BLE_HS_ESTORE_FAIL = 28 };
enum { BLE_STORE_OBJ_TYPE_OUR_SEC = 1, BLE_STORE_OBJ_TYPE_PEER_SEC, BLE_STORE_OBJ_TYPE_CCCD, BLE_STORE_OBJ_TYPE_LOCAL_IRK = 7 };
struct ble_store_key_sec { ble_addr_t peer_addr; uint8_t idx; };
struct ble_store_key_cccd { ble_addr_t peer_addr; uint16_t chr_val_handle; uint8_t idx; };
struct ble_store_value_sec {
    ble_addr_t peer_addr;
    uint8_t key_size, ltk[16], irk[16];
    unsigned ltk_present : 1, irk_present : 1, authenticated : 1, sc : 1;
};
struct ble_store_value_cccd { ble_addr_t peer_addr; uint16_t chr_val_handle, flags; unsigned value_changed : 1; };
union ble_store_key { struct ble_store_key_sec sec; struct ble_store_key_cccd cccd; };
union ble_store_value { struct ble_store_value_sec sec; struct ble_store_value_cccd cccd; };
extern struct {
    int (*store_read_cb)(int, const union ble_store_key *, union ble_store_value *);
    int (*store_write_cb)(int, const union ble_store_value *);
    int (*store_delete_cb)(int, const union ble_store_key *);
} ble_hs_cfg;
