// SPDX-License-Identifier: Apache-2.0
// See pnic_netif.h.
#include "pnic_netif.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_check.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_netif_net_stack.h"
#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"
#include "lwip/esp_netif_net_stack.h"
#include "lwip/pbuf.h"

#include "pnic_memory.h"
#include "pnic_worker.h"

#define IDF6 (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0))

static const char *TAG = "pocketnic";

enum { IP_MTU = PNIC_IP_MTU, TX_QUEUE = 8 * 1024 };

static struct {
    esp_netif_t *netif;
    MessageBufferHandle_t tx;
    bool up;
    esp_netif_dns_info_t others_dns;
    atomic_uint_fast32_t board_ip, dns_ip;  // network byte order, 0 while down
    atomic_uint_fast32_t tx_full, tx_foreign, rx_nomem;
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
    pnic_worker_wake();
    return ESP_OK;
}

// ---- Worker side ---------------------------------------------------------------

#if CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF
static void set_dns(uint32_t ip)
{
    esp_netif_dns_info_t dns = {.ip = {.type = ESP_IPADDR_TYPE_V4, .u_addr.ip4.addr = ip}};
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_set_dns_info(s.netif, ESP_NETIF_DNS_MAIN, &dns));
}

bool pnic_netif_follow_dns(void) { return false; }  // ESP-NETIF does it
#else
// All interfaces share one DNS server here, as in the Arduino core, and the phone's
// answers only through the phone. Others change it at any time: Arduino's WiFi.begin()
// clears it on every attempt, even if no network is found.
bool pnic_netif_follow_dns(void)
{
    uint32_t ours = atomic_load(&s.dns_ip);
    esp_netif_dns_info_t now = {0};
    if (!ours || esp_netif_get_dns_info(s.netif, ESP_NETIF_DNS_MAIN, &now) != ESP_OK) {
        return false;
    }
    bool is_ours = now.ip.type == ESP_IPADDR_TYPE_V4 && now.ip.u_addr.ip4.addr == ours;
    bool in_use = s.up && esp_netif_get_default_netif() == s.netif;
    if (in_use && !is_ours) {
        if (now.ip.type != ESP_IPADDR_TYPE_V4 || now.ip.u_addr.ip4.addr) {
            s.others_dns = now;
        }
        now = (esp_netif_dns_info_t){.ip = {.type = ESP_IPADDR_TYPE_V4, .u_addr.ip4.addr = ours}};
        esp_netif_set_dns_info(s.netif, ESP_NETIF_DNS_MAIN, &now);
    } else if (!in_use && is_ours) {
        esp_netif_set_dns_info(s.netif, ESP_NETIF_DNS_MAIN, &s.others_dns);
    }
    return s.up;
}
#endif

void pnic_netif_up(const pnic_config_t *c)
{
    if (s.up) {
        return;
    }
    esp_netif_ip_info_t ip = {.netmask.addr = esp_netif_htonl(c->prefix ? ~0u << (32 - c->prefix) : 0)};
    memcpy(&ip.ip.addr, c->board_ip, 4);
    memcpy(&ip.gw.addr, c->gateway_ip, 4);
    xMessageBufferReset(s.tx);
    atomic_store(&s.board_ip, ip.ip.addr);
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_set_ip_info(s.netif, &ip));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_set_mtu(s.netif, c->ip_mtu));
    esp_netif_action_connected(s.netif, NULL, 0, NULL);
    uint32_t dns;
    memcpy(&dns, c->dns_ip, 4);
    atomic_store(&s.dns_ip, dns);
    s.up = true;
#if CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF
    set_dns(dns);
#else
    pnic_netif_follow_dns();
#endif
    esp_event_post(POCKETNIC_EVENT, POCKETNIC_EVENT_UP, NULL, 0, pdMS_TO_TICKS(100));
}

void pnic_netif_down(void)
{
    if (!s.up) {
        return;
    }
    s.up = false;
    atomic_store(&s.board_ip, 0);
    // Clears the address, which makes lwIP abort this interface's connections.
    esp_netif_action_disconnected(s.netif, NULL, 0, NULL);
    pnic_netif_follow_dns();
    atomic_store(&s.dns_ip, 0);
    esp_event_post(POCKETNIC_EVENT, POCKETNIC_EVENT_DOWN, NULL, 0, pdMS_TO_TICKS(100));
}

bool pnic_netif_is_up(void) { return s.up; }

void pnic_netif_receive(const uint8_t *ip, size_t len)
{
    if (s.up && esp_netif_receive(s.netif, (void *)ip, len, NULL) != ESP_OK) {
        atomic_fetch_add(&s.rx_nomem, 1);
    }
}

size_t pnic_netif_next(uint8_t *packet, size_t size) { return xMessageBufferReceive(s.tx, packet, size, 0); }

static esp_err_t create(int route_prio)
{
    static const struct esp_netif_netstack_config STACK = {.lwip = {.init_fn = ble_netif_init, .input_fn = NETIF_INPUT}};
    const esp_netif_inherent_config_t base = {
        .if_key = "BLE_POCKETNIC", .if_desc = "ble", .route_prio = route_prio,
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

esp_err_t pnic_netif_init(int route_prio)
{
    static StaticMessageBuffer_t tx;
    s.tx = s.tx ? s.tx : pnic_message_buffer(TX_QUEUE, &tx);
    ESP_RETURN_ON_FALSE(s.tx, ESP_ERR_NO_MEM, TAG, "no memory for the send queue");
    if (!s.netif) {
        return create(route_prio);
    }
    esp_netif_set_route_prio(s.netif, route_prio);
    return ESP_OK;
}

esp_netif_t *pocketnic_netif(void) { return s.netif; }

uint32_t pnic_netif_no_memory(void) { return atomic_load(&s.rx_nomem); }

void pnic_netif_status(pocketnic_status_t *out)
{
    out->tx_queue_full = atomic_load(&s.tx_full);
    out->tx_foreign_source = atomic_load(&s.tx_foreign);
    out->rx_no_memory = atomic_load(&s.rx_nomem);
    out->dns.addr = atomic_load(&s.dns_ip);
    out->up = s.up;
}
