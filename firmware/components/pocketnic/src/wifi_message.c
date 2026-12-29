// SPDX-License-Identifier: Apache-2.0
#include "pnic_wifi.h"

#include <string.h>

// First byte of a message.
enum { M_WIFI = 4, M_NETWORKS = 5, M_SCAN = 2, M_JOIN = 3, M_FORGET = 4, M_KEEP = 5, M_SHARED = 6 };

void pnic_wifi_session(pnic_wifi_t *w)
{
    w->state_due = true;
    w->list_due = false;
}

static void name(char to[WIFI_SSID_MAX + 1], const char *from)
{
    size_t n = strnlen(from, WIFI_SSID_MAX);
    memmove(to, from, n);
    memset(to + n, 0, WIFI_SSID_MAX + 1 - n);
}

void pnic_wifi_state(pnic_wifi_t *w, pnic_wifi_state_t state, const char *ssid)
{
    w->state = state;
    name(w->ssid, ssid);
    w->state_due = true;
}

void pnic_wifi_result(pnic_wifi_t *w, pnic_wifi_result_t result, const char *tried)
{
    w->result = result;
    name(w->tried, tried);
    w->state_due = true;
}

void pnic_wifi_found(pnic_wifi_t *w, const char *ssid, int8_t rssi, bool locked)
{
    if (!*ssid) {
        return;
    }
    size_t at = w->list_len;
    for (size_t i = 0; i < w->list_len; i++) {
        if (strncmp(w->list[i].ssid, ssid, WIFI_SSID_MAX) == 0) {
            at = i;
            break;
        }
    }
    if (at == w->list_len) {
        if (at == WIFI_LIST_MAX) {
            return;
        }
        w->list_len++;
    } else if (w->list[at].rssi >= rssi) {
        return;
    }
    name(w->list[at].ssid, ssid);
    w->list[at].rssi = rssi;
    w->list[at].locked = locked;
}

bool pnic_wifi_put_first(pnic_wifi_login_t *list, size_t *count, const pnic_wifi_login_t *login)
{
    pnic_wifi_login_t first = *login;  // may be one of the list
    size_t at = 0;
    while (at < *count && strcmp(list[at].ssid, first.ssid) != 0) {
        at++;
    }
    if (at == 0 && *count && strcmp(list[0].password, first.password) == 0) {
        return false;
    }
    if (at == *count) {
        if (*count < WIFI_SAVED_MAX) {
            (*count)++;
        } else {
            at = WIFI_SAVED_MAX - 1;
        }
    }
    memmove(list + 1, list, at * sizeof(*list));
    list[0] = first;
    return true;
}

pnic_wifi_ask_t pnic_wifi_receive(const uint8_t *m, size_t len, pnic_wifi_login_t *login)
{
    if (len == 1 && m[0] == M_SCAN) {
        return WIFI_ASK_SCAN;
    }
    if (len == 1 && m[0] == M_FORGET) {
        return WIFI_ASK_FORGET;
    }
    if (len == 1 && m[0] == M_SHARED) {
        return WIFI_ASK_SHARED;
    }
    if (len < 3 || (m[0] != M_JOIN && m[0] != M_KEEP)) {
        return WIFI_ASK_NOTHING;
    }
    size_t ssid = m[1];
    if (!ssid || ssid > WIFI_SSID_MAX || 2 + ssid > len || len - 2 - ssid > WIFI_PASSWORD_MAX || memchr(m + 2, 0, len - 2)) {
        return WIFI_ASK_NOTHING;
    }
    memset(login, 0, sizeof(*login));
    memcpy(login->ssid, m + 2, ssid);
    memcpy(login->password, m + 2 + ssid, len - 2 - ssid);
    return m[0] == M_JOIN ? WIFI_ASK_JOIN : WIFI_ASK_KEEP;
}

bool pnic_wifi_send(pnic_wifi_t *w, pnic_link_t *link)
{
    if (!link->up || !link->cfg.messages || (!w->state_due && !w->list_due) || !pnic_message_idle(&link->message)) {
        return false;
    }
    uint8_t *p = w->out;
    if (w->state_due) {
        w->state_due = false;
        size_t ssid = strlen(w->ssid), tried = strlen(w->tried);
        *p++ = M_WIFI;
        *p++ = (uint8_t)w->state;
        *p++ = (uint8_t)w->result;
        *p++ = (uint8_t)ssid;
        memcpy(p, w->ssid, ssid);
        memcpy(p + ssid, w->tried, tried);
        p += ssid + tried;
    } else {
        w->list_due = false;
        *p++ = M_NETWORKS;
        for (size_t i = 0; i < w->list_len; i++) {
            size_t n = strlen(w->list[i].ssid);
            *p++ = (uint8_t)w->list[i].rssi;
            *p++ = w->list[i].locked;
            *p++ = (uint8_t)n;
            memcpy(p, w->list[i].ssid, n);
            p += n;
        }
    }
    return pnic_message_start(&link->message, w->out, (size_t)(p - w->out));
}
