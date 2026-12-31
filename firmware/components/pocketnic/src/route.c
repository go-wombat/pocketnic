// SPDX-License-Identifier: Apache-2.0
// Route monitor, see pocketnic_route.h.
#include "pocketnic_route.h"

#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "pocketnic.h"

#define POLL_MS 1000
#define RECHECK_MS 2000        // after a first failure, to decide quickly
#define CHECK_TIMEOUT_S 5
#define MAX_INTERFACES 4
#define MAX_BACKOFF 16         // how much longer a repeatedly failing interface must wait

static const char *TAG = "pocketnic_route";

typedef struct {
    esp_netif_t *netif;
    bool up, bad, seen;
    uint8_t failures, backoff;
    uint8_t successes;  // UINT8_MAX: new, one success is enough
    TickType_t next;
} candidate_t;

static struct {
    SemaphoreHandle_t lock;  // guards cfg and host
    pocketnic_route_config_t cfg;
    char host[128];
    bool changed;
    TaskHandle_t task;
    candidate_t list[MAX_INTERFACES];
} r;

// The phone tells us itself whether it is online, so it is never checked.
static bool is_phone(esp_netif_t *netif) { return netif == pocketnic_netif(); }

static candidate_t *best(bool usable_only)
{
    candidate_t *b = NULL;
    for (int i = 0; i < MAX_INTERFACES; i++) {
        candidate_t *c = &r.list[i];
        if (c->netif && c->up && !(usable_only && c->bad) &&
            (!b || esp_netif_get_route_prio(c->netif) > esp_netif_get_route_prio(b->netif))) {
            b = c;
        }
    }
    return b;
}

// Runs in the lwIP task for every interface. Always "not found", to see them all.
static bool collect(esp_netif_t *netif, void *ctx)
{
    if (esp_netif_get_flags(netif) & ESP_NETIF_DHCP_SERVER) {
        return false;  // our own access point leads nowhere
    }
    candidate_t *slot = NULL;
    for (int i = 0; i < MAX_INTERFACES; i++) {
        candidate_t *c = &r.list[i];
        if (c->netif == netif) {
            slot = c;
            break;
        }
        if (!slot && !c->netif) {
            slot = c;
        }
    }
    if (slot) {
        esp_netif_ip_info_t ip = {0};  // Wi-Fi counts as up before it has an address
        bool up = esp_netif_is_netif_up(netif) && esp_netif_get_ip_info(netif, &ip) == ESP_OK && ip.ip.addr;
        if (slot->netif != netif || (up && !slot->up)) {
            // Earlier results no longer count. If something else works already, the new
            // connection must pass one check first; otherwise it is used right away.
            candidate_t *working = best(true);
            *slot = (candidate_t){.netif = netif, .backoff = 1, .next = xTaskGetTickCount(),
                                  .bad = up && !is_phone(netif) && working && working->netif != netif,
                                  .successes = UINT8_MAX};
        }
        slot->up = up;
        slot->seen = true;
    }
    return false;
}

// Opens and closes one TCP connection through exactly this interface.
static bool reaches(esp_netif_t *netif, const char *host, uint16_t port)
{
    char service[6];
    snprintf(service, sizeof(service), "%u", port);
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *a = NULL;
    if (getaddrinfo(host, service, &hints, &a) != 0 || !a) {
        return false;
    }
    bool ok = false;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct ifreq name = {0};
    if (fd >= 0 && esp_netif_get_netif_impl_name(netif, name.ifr_name) == ESP_OK &&
        setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &name, sizeof(name)) == 0) {
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
            ok = true;
        } else if (errno == EINPROGRESS) {
            fd_set w;
            FD_ZERO(&w);
            FD_SET(fd, &w);
            struct timeval limit = {.tv_sec = CHECK_TIMEOUT_S};
            int error = 1;
            socklen_t len = sizeof(error);
            ok = select(fd + 1, NULL, &w, NULL, &limit) == 1 &&
                 getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) == 0 && error == 0;
        }
    }
    if (fd >= 0) {
        close(fd);
    }
    freeaddrinfo(a);
    return ok;
}

static void check(candidate_t *c, const pocketnic_route_config_t *cfg)
{
    TickType_t interval = pdMS_TO_TICKS(1000) * cfg->interval_s, wait = interval;
    if (reaches(c->netif, cfg->host, cfg->port)) {
        c->failures = 0;
        if (!c->bad) {
            // Stable for a whole interval: earlier trouble no longer counts.
            c->backoff = 1;
        } else if (c->successes == UINT8_MAX || ++c->successes >= cfg->successes) {
            c->bad = false;
            c->successes = 0;
            ESP_LOGI(TAG, "%s has internet", esp_netif_get_desc(c->netif));
        } else {
            wait = interval * c->backoff;
        }
    } else {
        if (c->bad) {
            if (c->successes == UINT8_MAX) {
                ESP_LOGW(TAG, "%s is connected but has no internet", esp_netif_get_desc(c->netif));
                pocketnic_report(true, "%s is connected but has no internet", esp_netif_get_desc(c->netif));
            }
            wait = interval * c->backoff;
        } else if (++c->failures >= cfg->failures) {
            c->bad = true;
            wait = interval * c->backoff;
            c->backoff = c->backoff < MAX_BACKOFF ? c->backoff * 2 : MAX_BACKOFF;
            ESP_LOGW(TAG, "%s is connected but has no internet", esp_netif_get_desc(c->netif));
            pocketnic_report(true, "%s is connected but has no internet", esp_netif_get_desc(c->netif));
        } else {
            wait = pdMS_TO_TICKS(RECHECK_MS);
        }
        c->successes = 0;
    }
    c->next = xTaskGetTickCount() + wait;
}

static void apply(void)
{
    for (int i = 0; i < MAX_INTERFACES; i++) {
        r.list[i].seen = false;
    }
    esp_netif_find_if(collect, NULL);
    for (int i = 0; i < MAX_INTERFACES; i++) {
        if (!r.list[i].seen) {
            r.list[i] = (candidate_t){0};  // the program has deleted it
        }
    }
    candidate_t *b = best(true);
    b = b ? b : best(false);  // a doubtful path is better than none
    if (b && esp_netif_get_default_netif() != b->netif) {
        ESP_LOGI(TAG, "new connections use %s", esp_netif_get_desc(b->netif));
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_set_default_netif(b->netif));
    }
}

static void monitor(void *arg)
{
    static char host[sizeof(r.host)];
    pocketnic_route_config_t cfg = {0};
    while (true) {
        xSemaphoreTake(r.lock, portMAX_DELAY);
        if (r.changed) {
            r.changed = false;
            cfg = r.cfg;
            strcpy(host, r.host);
            cfg.host = host;
            for (int i = 0; i < MAX_INTERFACES; i++) {
                r.list[i].next = xTaskGetTickCount();
                r.list[i].failures = 0;
                r.list[i].backoff = 1;
            }
        }
        xSemaphoreGive(r.lock);
        apply();
        int up = 0;
        for (int i = 0; i < MAX_INTERFACES; i++) {
            up += r.list[i].netif && r.list[i].up;
        }
        for (int i = 0; up > 1 && i < MAX_INTERFACES; i++) {
            candidate_t *c = &r.list[i];
            if (c->netif && c->up && !is_phone(c->netif) && (int32_t)(xTaskGetTickCount() - c->next) >= 0) {
                check(c, &cfg);
                apply();
            }
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(POLL_MS));
    }
}

static void on_change(void *arg, esp_event_base_t base, int32_t id, void *data) { xTaskNotifyGive(r.task); }

esp_err_t pocketnic_route_start(const pocketnic_route_config_t *config)
{
    ESP_RETURN_ON_FALSE(pocketnic_netif(), ESP_ERR_INVALID_STATE, TAG, "start PocketNIC first");
    ESP_RETURN_ON_FALSE(config && config->host && config->host[0] && strlen(config->host) < sizeof(r.host) && config->port &&
                        config->interval_s && config->failures && config->successes, ESP_ERR_INVALID_ARG, TAG, "bad settings");
    if (!r.lock) {
        r.lock = xSemaphoreCreateMutex();
        ESP_RETURN_ON_FALSE(r.lock, ESP_ERR_NO_MEM, TAG, "no memory");
    }
    xSemaphoreTake(r.lock, portMAX_DELAY);
    r.cfg = *config;
    strcpy(r.host, config->host);
    r.changed = true;
    xSemaphoreGive(r.lock);
    if (r.task) {
        xTaskNotifyGive(r.task);
        return ESP_OK;
    }
    ESP_RETURN_ON_FALSE(xTaskCreate(monitor, "pnic_route", 4096, NULL, 5, &r.task) == pdPASS, ESP_ERR_NO_MEM, TAG,
                        "cannot create the task");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(POCKETNIC_EVENT, ESP_EVENT_ANY_ID, on_change, NULL), TAG, "events");
    return esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_change, NULL);
}
