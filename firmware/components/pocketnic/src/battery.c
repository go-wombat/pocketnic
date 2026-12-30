// SPDX-License-Identifier: Apache-2.0
#include "pnic_battery.h"

#include <stdatomic.h>
#include <stdlib.h>

enum { M_BATTERY = 6, F_CHARGING = 1 };
enum { KNOWN = 0x100, CHARGING = 0x200, PERCENT = 0xff };
enum { BIG_CHANGE = 5, SMALL_CHANGE_MS = 60000 };

static struct {
    atomic_int latest, told;  // PERCENT, CHARGING and KNOWN together; 0 if the program has said nothing
    atomic_uint_fast32_t told_at;
    atomic_bool due;
} s;

bool pnic_battery_set(int percent, bool charging, uint32_t now_ms)
{
    percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    int now = KNOWN | (charging ? CHARGING : 0) | percent, told = atomic_load(&s.told);
    atomic_store(&s.latest, now);
    bool worth = !told || ((told ^ now) & CHARGING) || abs((told & PERCENT) - percent) >= BIG_CHANGE ||
                 (uint32_t)(now_ms - (uint32_t)atomic_load(&s.told_at)) >= SMALL_CHANGE_MS;
    if (told == now || !worth) {
        return false;
    }
    atomic_store(&s.told, now);
    atomic_store(&s.told_at, now_ms);
    atomic_store(&s.due, true);
    return true;
}

void pnic_battery_session(void) { atomic_store(&s.due, atomic_load(&s.latest) != 0); }

bool pnic_battery_send(pnic_link_t *link)
{
    static uint8_t m[3];  // must stay until the phone has it
    if (!link->up || !link->cfg.messages || !pnic_message_idle(&link->message) || !atomic_exchange(&s.due, false)) {
        return false;
    }
    int now = atomic_load(&s.latest);
    m[0] = M_BATTERY;
    m[1] = (uint8_t)(now & PERCENT);
    m[2] = now & CHARGING ? F_CHARGING : 0;
    return pnic_message_start(&link->message, m, sizeof(m));
}
