# Clock

The phone can set the time and the time zone of your device. One line:

```c
#include "pocketnic_time.h"

ESP_ERROR_CHECK(pocketnic_time_start());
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
- PocketNIC changes the `TZ` variable. If your device should always show one fixed time zone, do not use this function.
