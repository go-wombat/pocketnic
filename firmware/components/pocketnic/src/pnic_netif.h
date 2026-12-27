// SPDX-License-Identifier: Apache-2.0
// The network interface: what lwIP sees. Only the worker task calls the functions
// below, except for pnic_netif_init() and pnic_netif_status().
#pragma once
#include <stdbool.h>

#include "pocketnic.h"

enum { PNIC_IP_MTU = 1280 };

// Creates the interface, or only sets its priority if it exists. It is never deleted.
esp_err_t pnic_netif_init(int route_prio);
void pnic_netif_up(const pnic_config_t *config);
void pnic_netif_down(void);
bool pnic_netif_is_up(void);
// Keeps the phone's DNS server in place while the phone is the way out, and the other
// one otherwise. Returns true if it has to be called again within a second.
bool pnic_netif_follow_dns(void);
// Hands one packet from the phone to lwIP.
void pnic_netif_receive(const uint8_t *ip, size_t len);
// Takes the next packet that lwIP wants to send. Returns 0 if there is none.
size_t pnic_netif_next(uint8_t *packet, size_t size);
// Packets from the phone dropped because lwIP had no buffer.
uint32_t pnic_netif_no_memory(void);
void pnic_netif_status(pocketnic_status_t *out);
