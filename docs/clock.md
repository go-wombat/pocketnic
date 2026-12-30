# Clock

The phone can set the time and the time zone of your device. One line:

```c
#include "pocketnic_time.h"

ESP_ERROR_CHECK(pocketnic_time_start(NULL));
```

After that the usual functions are right wherever the user is, also when they travel and when summer time begins:

```c
time_t now = time(NULL);
struct tm t;
localtime_r(&now, &t);
```

- The clock is set whenever the phone connects, and twice a day after that. It works without internet too.
- It is right to about a second. If you need better, use SNTP. The two work together: the phone leaves a clock alone that is less than a second off.
- Before the phone has connected for the first time after a start, the clock is not set. `time(NULL)` is then close to 0.
- PocketNIC changes the `TZ` variable. If you do not want that, see below.

## Your program has its own time zone

Pass a function instead of `NULL`. PocketNIC then sets only the clock and gives you the phone's zone; what you do with it is up to you.

```c
static void on_zone(const char *zone)
{
    if (!user_chose_a_zone) {
        setenv("TZ", zone, 1);
        tzset();
    }
}

ESP_ERROR_CHECK(pocketnic_time_start(on_zone));
```

- The zone is a text for `TZ`, such as `CET-1CEST,M3.5.0,M10.5.0/3`, with at most 63 characters. Copy it if you want to keep it.
- You get it every time the phone sends the time, also if it is the same as before.
- The function runs in the same task as `on_change` and `on_share`.
