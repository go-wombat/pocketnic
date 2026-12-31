// SPDX-License-Identifier: Apache-2.0
// Keeps the board on the network that the user chose in the app. All decisions are made
// in the task of the default event loop, where Wi-Fi reports what happens.
#include "soc/soc_caps.h"
#include "sdkconfig.h"
#if SOC_WIFI_SUPPORTED || CONFIG_ESP_WIFI_REMOTE_ENABLED

#include "pocketnic_wifi.h"

#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "pnic_extra.h"
#include "pnic_wifi.h"
#include "pnic_worker.h"

#define TAG "pocketnic_wifi"
#define SPACE "pnic_wifi"

ESP_EVENT_DEFINE_BASE(ASK);  // the phone wants something; the id is a pnic_wifi_ask_t
enum { ASK_RETRY = 100, ASK_TIMEOUT };

enum { TRIES = 2, TRY_S = 25 };

static struct {
    SemaphoreHandle_t lock;  // for `talk`
    pnic_wifi_t talk;
    esp_timer_handle_t retry, timeout;
    // Only the event task uses the rest.
    pnic_wifi_login_t saved[WIFI_SAVED_MAX], trial;  // the last one that worked is first
    // Removed by the user, but iOS keeps sharing them. Only the names are stored; the
    // passwords are here until a restart, in case the user shares the networks again.
    pnic_wifi_login_t dropped[WIFI_SAVED_MAX];
    size_t dropped_count;
    size_t count, at;  // of `saved`; which one is being used or tried
    bool trying;      // `trial` is being tried
    bool connecting;  // esp_wifi_connect() has not ended yet
    bool associated;
    bool again;       // connect as soon as the old connection is gone
    bool scan;        // the phone waits for a list
    int tries;
    int64_t lost_us;
} s;

// ---- Between the tasks ---------------------------------------------------------------

static void locked(void) { xSemaphoreTake(s.lock, portMAX_DELAY); }

static void unlocked(void)
{
    xSemaphoreGive(s.lock);
    pnic_worker_wake();
}

static void tell(pnic_wifi_state_t state, const char *ssid)
{
    locked();
    pnic_wifi_state(&s.talk, state, ssid);
    unlocked();
}

static void tell_result(pnic_wifi_result_t result, const char *tried)
{
    locked();
    pnic_wifi_result(&s.talk, result, tried);
    unlocked();
}

static void on_session(void)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    pnic_wifi_session(&s.talk);
    xSemaphoreGive(s.lock);
}

static void on_message(const uint8_t *m, size_t len)
{
    pnic_wifi_login_t login = {0};
    pnic_wifi_ask_t ask = pnic_wifi_receive(m, len, &login);
    if (ask != WIFI_ASK_NOTHING && esp_event_post(ASK, ask, &login, sizeof(login), 0) != ESP_OK) {
        ESP_LOGW(TAG, "the event loop is full, a request was dropped");
    }
}

static bool on_send(pnic_link_t *link)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    bool sent = pnic_wifi_send(&s.talk, link);
    xSemaphoreGive(s.lock);
    return sent;
}

static void on_retry(void *arg) { esp_event_post(ASK, ASK_RETRY, NULL, 0, 0); }
static void on_timeout(void *arg) { esp_event_post(ASK, ASK_TIMEOUT, NULL, 0, 0); }

// ---- In the event task ---------------------------------------------------------------

static esp_err_t erase(nvs_handle_t h, const char *key)
{
    esp_err_t err = nvs_erase_key(h, key);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

static void store(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(SPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        // Replaced, not erased first: the networks must survive a power cut.
        err = s.count ? nvs_set_blob(h, "login", s.saved, s.count * sizeof(s.saved[0])) : erase(h, "login");
        if (err == ESP_OK && !s.dropped_count) {
            err = erase(h, "dropped");
        } else if (err == ESP_OK) {
            static pnic_wifi_login_t names[WIFI_SAVED_MAX];  // too large for the event task's stack
            memset(names, 0, sizeof(names));
            for (size_t i = 0; i < s.dropped_count; i++) {
                memcpy(names[i].ssid, s.dropped[i].ssid, sizeof(names[i].ssid));
            }
            err = nvs_set_blob(h, "dropped", names, s.dropped_count * sizeof(names[0]));
        }
        err = err == ESP_OK ? nvs_commit(h) : err;
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot store the network: %s", esp_err_to_name(err));
    }
}

static size_t load_list(nvs_handle_t h, const char *key, pnic_wifi_login_t *list)
{
    size_t len = WIFI_SAVED_MAX * sizeof(*list);
    if (nvs_get_blob(h, key, list, &len) != ESP_OK || len % sizeof(*list)) {
        return 0;
    }
    size_t n = len / sizeof(*list);
    for (size_t i = 0; i < n; i++) {
        list[i].ssid[WIFI_SSID_MAX] = list[i].password[WIFI_PASSWORD_MAX] = 0;
    }
    return n;
}

static void load(void)
{
    nvs_handle_t h;
    if (nvs_open(SPACE, NVS_READONLY, &h) != ESP_OK) {
        return;  // nothing chosen yet
    }
    s.count = load_list(h, "login", s.saved);
    s.dropped_count = load_list(h, "dropped", s.dropped);
    nvs_close(h);
}

static void tell_away(void)
{
    tell(s.count ? WIFI_AWAY : WIFI_NONE, s.count ? s.saved[0].ssid : "");
}

static void wait_a_little(void)
{
    int64_t away_s = (esp_timer_get_time() - s.lost_us) / 1000000;
    uint64_t pause_s = away_s < 60 ? 10 : away_s < 600 ? 60 : 300;
    esp_timer_stop(s.retry);
    esp_timer_start_once(s.retry, pause_s * 1000000);
}

static void join(void)
{
    const pnic_wifi_login_t *to = s.trying ? &s.trial : &s.saved[s.at];
    esp_timer_stop(s.retry);
    if (s.connecting || s.associated) {
        s.again = true;  // goes on when the old connection has ended
        esp_wifi_disconnect();
        return;
    }
    if (!s.trying && s.at >= s.count) {
        return;
    }
    wifi_config_t c = {0};
    memcpy(c.sta.ssid, to->ssid, WIFI_SSID_MAX);
    memcpy(c.sta.password, to->password, WIFI_PASSWORD_MAX);
    c.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;  // the strongest of several access points
    c.sta.pmf_cfg.capable = true;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &c);
    err = err == ESP_OK ? esp_wifi_connect() : err;
    s.connecting = err == ESP_OK;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "cannot connect now: %s", esp_err_to_name(err));
        wait_a_little();
    }
}

static void scan(void)
{
    s.scan = true;
    if (s.connecting) {  // Wi-Fi cannot do both; the search goes first
        esp_wifi_disconnect();
        return;
    }
    if (esp_wifi_scan_start(NULL, false) != ESP_OK) {
        s.scan = false;
        locked();
        s.talk.list_len = 0;
        s.talk.list_due = true;
        unlocked();
    }
}

static void scanned(void)
{
    if (!s.scan) {
        esp_wifi_clear_ap_list();
        return;
    }
    s.scan = false;
    locked();
    s.talk.list_len = 0;
    wifi_ap_record_t ap;
    while (esp_wifi_scan_get_ap_record(&ap) == ESP_OK) {  // the strongest first
        bool usable = ap.authmode != WIFI_AUTH_WPA2_ENTERPRISE && ap.authmode != WIFI_AUTH_WPA3_ENTERPRISE &&
                      ap.authmode != WIFI_AUTH_WPA2_WPA3_ENTERPRISE && ap.authmode != WIFI_AUTH_WPA3_ENT_192;
        if (usable) {
            pnic_wifi_found(&s.talk, (const char *)ap.ssid, ap.rssi, ap.authmode != WIFI_AUTH_OPEN && ap.authmode != WIFI_AUTH_OWE);
        }
    }
    esp_wifi_clear_ap_list();
    s.talk.list_due = true;
    unlocked();
    if (!s.associated && !s.connecting) {
        join();
    }
}

// The network the user chose does not work: back to the old one.
static void give_up(pnic_wifi_result_t why)
{
    s.trying = false;
    esp_timer_stop(s.timeout);
    tell_result(why, s.trial.ssid);
    memset(&s.trial, 0, sizeof(s.trial));
    tell_away();
    s.at = 0;
    s.lost_us = esp_timer_get_time();
    join();
}

static pnic_wifi_result_t meaning(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_HANDSHAKE_TIMEOUT: return WIFI_WRONG_PASSWORD;
    case WIFI_REASON_NO_AP_FOUND: return WIFI_NOT_FOUND;
    default: return WIFI_FAILED;
    }
}

static void disconnected(uint8_t reason)
{
    bool worked = s.associated;
    ESP_LOGI(TAG, "not connected, reason %d", reason);
    s.associated = s.connecting = false;
    if (s.scan) {
        scan();  // connects again afterwards
    } else if (s.again) {
        s.again = false;
        join();
    } else if (s.trying) {
        if (++s.tries < TRIES) {
            join();
        } else {
            give_up(meaning(reason));
        }
    } else if (s.count) {
        if (worked) {
            s.lost_us = esp_timer_get_time();
            s.at = 0;
            tell_away();
            join();  // once more at once
        } else if (++s.at < s.count) {
            join();
        } else {
            s.at = 0;
            tell_away();
            wait_a_little();
        }
    }
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == WIFI_EVENT_STA_START) {
        s.lost_us = esp_timer_get_time();
        join();
    } else if (id == WIFI_EVENT_STA_CONNECTED) {
        s.connecting = false;
        s.associated = true;
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        disconnected(((wifi_event_sta_disconnected_t *)data)->reason);
    } else if (id == WIFI_EVENT_SCAN_DONE) {
        scanned();
    }
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!s.associated || s.again) {
        return;  // from the network that is being left
    }
    if (s.trying) {
        s.trying = false;
        esp_timer_stop(s.timeout);
        if (pnic_wifi_put_first(s.saved, &s.count, &s.trial)) {
            store();
        }
        memset(&s.trial, 0, sizeof(s.trial));
    } else if (s.at < s.count && pnic_wifi_put_first(s.saved, &s.count, &s.saved[s.at])) {
        store();
    }
    s.at = 0;
    tell(WIFI_JOINED, s.saved[0].ssid);
}

// iOS shares a network. It does not disturb one that works.
static void keep(const pnic_wifi_login_t *login)
{
    for (size_t i = 0; i < s.dropped_count; i++) {
        if (strcmp(s.dropped[i].ssid, login->ssid) == 0) {
            s.dropped[i] = *login;
            return;
        }
    }
    pnic_wifi_login_t used = s.saved[0];
    bool joined = s.associated && !s.trying && s.count;
    if (joined && strcmp(used.ssid, login->ssid) == 0) {
        return;  // this password works
    }
    size_t known = 0;
    while (known < s.count && memcmp(&s.saved[known], login, sizeof(*login)) != 0) {
        known++;
    }
    if (known < s.count && (joined || s.trying || s.connecting)) {
        return;
    }
    bool changed = pnic_wifi_put_first(s.saved, &s.count, login);
    if (joined) {
        pnic_wifi_put_first(s.saved, &s.count, &used);
    }
    if (changed) {
        store();
    }
    if (!joined && !s.trying) {
        s.at = 0;
        tell(WIFI_JOINING, s.saved[0].ssid);
        join();
    }
}

// The user shares again. Those without a password in memory come with the next WIFI_ASK_KEEP.
static void take_back(void)
{
    bool joined = s.associated && !s.trying && s.count, found = false;
    for (size_t i = s.dropped_count; !joined && i-- > 0;) {
        if (*s.dropped[i].password) {
            pnic_wifi_put_first(s.saved, &s.count, &s.dropped[i]);
            found = true;
        }
    }
    memset(s.dropped, 0, sizeof(s.dropped));
    s.dropped_count = 0;
    store();
    if (found && !s.trying) {
        s.at = 0;
        tell(WIFI_JOINING, s.saved[0].ssid);
        join();
    }
}

static void on_ask(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    switch (id) {
    case WIFI_ASK_SCAN: scan(); break;
    case WIFI_ASK_JOIN:
        s.trial = *(const pnic_wifi_login_t *)data;
        for (size_t i = 0; i < s.dropped_count; i++) {
            if (strcmp(s.dropped[i].ssid, s.trial.ssid) == 0) {  // wanted again; stored once it works
                memmove(&s.dropped[i], &s.dropped[i + 1], (--s.dropped_count - i) * sizeof(s.dropped[0]));
                break;
            }
        }
        s.trying = true;
        s.tries = 0;
        tell_result(WIFI_OK, "");
        tell(WIFI_JOINING, s.trial.ssid);
        esp_timer_stop(s.timeout);
        esp_timer_start_once(s.timeout, TRY_S * 1000000ULL);
        join();
        break;
    case WIFI_ASK_FORGET:
        s.trying = false;
        esp_timer_stop(s.timeout);
        if (s.count) {  // the one that the app shows
            pnic_wifi_put_first(s.dropped, &s.dropped_count, &s.saved[0]);
            memmove(s.saved, s.saved + 1, --s.count * sizeof(s.saved[0]));
            memset(&s.saved[s.count], 0, sizeof(s.saved[0]));
        }
        s.at = 0;
        store();
        tell_result(WIFI_OK, "");
        tell_away();
        join();  // leaves, and tries another one if there is any
        break;
    case WIFI_ASK_KEEP: keep(data); break;
    case WIFI_ASK_SHARED: take_back(); break;
    case ASK_RETRY:
        if (!s.connecting && !s.associated && !s.scan) {
            join();
        }
        break;
    case ASK_TIMEOUT:
        if (s.trying) {
            give_up(WIFI_FAILED);
        }
        break;
    }
}

esp_err_t pocketnic_wifi_start(void)
{
    static const pnic_extra_t EXTRA = {.session = on_session, .receive = on_message, .send = on_send};
    ESP_RETURN_ON_FALSE(!s.lock, ESP_ERR_INVALID_STATE, TAG, "already started");
    if (!esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")) {
        ESP_RETURN_ON_FALSE(esp_netif_create_default_wifi_sta(), ESP_FAIL, TAG, "interface");
    }
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "Wi-Fi");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "storage");  // kept here, once it has worked
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
    ESP_RETURN_ON_ERROR(esp_timer_create(&(esp_timer_create_args_t){.callback = on_retry, .name = "pnic_wifi"}, &s.retry), TAG, "timer");
    ESP_RETURN_ON_ERROR(esp_timer_create(&(esp_timer_create_args_t){.callback = on_timeout, .name = "pnic_join"}, &s.timeout), TAG, "timer");
    ESP_RETURN_ON_FALSE(s.lock = xSemaphoreCreateMutex(), ESP_ERR_NO_MEM, TAG, "lock");
    load();
    pnic_wifi_state(&s.talk, s.count ? WIFI_AWAY : WIFI_NONE, s.saved[0].ssid);
    ESP_RETURN_ON_ERROR(esp_event_handler_register(ASK, ESP_EVENT_ANY_ID, on_ask, NULL), TAG, "events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL), TAG, "events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL), TAG, "events");
    pnic_extra_add(&EXTRA);
    return esp_wifi_start();
}

#endif
