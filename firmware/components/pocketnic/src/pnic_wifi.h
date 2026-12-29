// SPDX-License-Identifier: Apache-2.0
// What the board and the app say about Wi-Fi. Plain C; the caller keeps two tasks from
// using it at the same time.
#pragma once
#include "pnic_link.h"

enum { WIFI_SSID_MAX = 32, WIFI_PASSWORD_MAX = 64, WIFI_LIST_MAX = 20, WIFI_SAVED_MAX = 4 };

typedef enum { WIFI_NONE, WIFI_AWAY, WIFI_JOINING, WIFI_JOINED } pnic_wifi_state_t;
typedef enum { WIFI_OK, WIFI_WRONG_PASSWORD, WIFI_NOT_FOUND, WIFI_FAILED } pnic_wifi_result_t;

typedef struct {
    char ssid[WIFI_SSID_MAX + 1], password[WIFI_PASSWORD_MAX + 1];
} pnic_wifi_login_t;

typedef struct {
    char ssid[WIFI_SSID_MAX + 1];
    int8_t rssi;
    bool locked;
} pnic_wifi_network_t;

typedef enum { WIFI_ASK_NOTHING, WIFI_ASK_SCAN, WIFI_ASK_JOIN, WIFI_ASK_FORGET, WIFI_ASK_KEEP, WIFI_ASK_SHARED } pnic_wifi_ask_t;

typedef struct {
    pnic_wifi_state_t state;
    char ssid[WIFI_SSID_MAX + 1];   // saved, or being tried
    pnic_wifi_result_t result;      // of the last network the user chose
    char tried[WIFI_SSID_MAX + 1];  // which one that was, if it failed
    bool state_due, list_due;
    pnic_wifi_network_t list[WIFI_LIST_MAX];
    size_t list_len;
    uint8_t out[1 + WIFI_LIST_MAX * (3 + WIFI_SSID_MAX)];
} pnic_wifi_t;

void pnic_wifi_session(pnic_wifi_t *w);
void pnic_wifi_state(pnic_wifi_t *w, pnic_wifi_state_t state, const char *ssid);
void pnic_wifi_result(pnic_wifi_t *w, pnic_wifi_result_t result, const char *tried);
// Adds one network. The strongest of the same name stays; hidden ones are left out.
void pnic_wifi_found(pnic_wifi_t *w, const char *ssid, int8_t rssi, bool locked);
// Puts a network first in a list of WIFI_SAVED_MAX, whose oldest one may drop out.
// Returns false if the list was like that already.
bool pnic_wifi_put_first(pnic_wifi_login_t *list, size_t *count, const pnic_wifi_login_t *login);
// What the phone wants. Fills `login` for WIFI_ASK_JOIN, chosen by the user, and for
// WIFI_ASK_KEEP, a network for later that iOS shares. WIFI_ASK_SHARED: the user wants
// the shared networks again, also those that they had removed.
pnic_wifi_ask_t pnic_wifi_receive(const uint8_t *message, size_t len, pnic_wifi_login_t *login);
// Starts the next message if one is due. Returns true if it did.
bool pnic_wifi_send(pnic_wifi_t *w, pnic_link_t *link);
