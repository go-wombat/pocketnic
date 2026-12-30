# Settings in the app

Describe your device in C, and the app shows it: name, picture, colour and a page with its settings. You write no app and no web page. Everything here is optional.

## 1. Describe the settings

```c
#include "nvs.h"
#include "pocketnic.h"

enum { FACE, BRIGHTNESS, SOUND, RESET, SETTINGS_COUNT };

static pocketnic_setting_t settings[SETTINGS_COUNT] = {
    [FACE]       = {.type = POCKETNIC_CHOICE, .group = "Look", .label = "Face", .options = "Cat|Dog|Robot"},
    [BRIGHTNESS] = {.type = POCKETNIC_NUMBER, .group = "Look", .label = "Brightness",
                    .value = 60, .min = 0, .max = 100, .step = 5, .unit = "%"},
    [SOUND]      = {.type = POCKETNIC_SWITCH, .label = "Sound", .value = 1},
    [RESET]      = {.type = POCKETNIC_BUTTON, .label = "Start over", .options = "Reset", .confirm = true},
};
```

The app shows them in this order. There are four types:

| Type | In the app | `value` | Also set |
|---|---|---|---|
| `POCKETNIC_SWITCH` | on/off switch | 0 or 1 | |
| `POCKETNIC_NUMBER` | slider, or − and + if there are 10 steps or fewer | from `min` to `max` | `min`, `max`, and if you like `step` and `unit` |
| `POCKETNIC_CHOICE` | menu | position in the list, from 0 | `options`: `"Cat\|Dog\|Robot"` |
| `POCKETNIC_BUTTON` | button | not used | `options`: the word on the button. `confirm`: red, and the app asks first |

Every setting needs a `label`. Neighbours with the same `group` appear together under that heading.

## 2. React to changes

```c
static nvs_handle_t kept;
static const char *const KEYS[SETTINGS_COUNT] = {"face", "brightness", "sound", "reset"};

static const char *on_change(size_t index, int32_t value)
{
    if (index == RESET) {
        start_over();
        return NULL;
    }
    if (index == BRIGHTNESS && value > 30 && battery_is_low()) {
        return "Battery is low";
    }
    apply(index, value);
    nvs_set_i32(kept, KEYS[index], value);
    nvs_commit(kept);
    return NULL;
}
```

Return `NULL` to accept the change. Return a short text to refuse it: the app shows the text and goes back to the old value. Values outside your limits never get here.

The app waits for the answer, so give long work to a task of yours. `on_change` has a task of its own and may use the network.

## 3. Start

```c
static const pocketnic_card_t card = {
    .name = "Mochi", .maker = "Tiny Pets Lab", .kind = "pet", .color = 0xFF9500,
    .settings = settings, .settings_count = SETTINGS_COUNT, .on_change = on_change,
};

void start_pocketnic(void)  // after nvs_flash_init()
{
    ESP_ERROR_CHECK(nvs_open("settings", NVS_READWRITE, &kept));
    for (size_t i = 0; i < SETTINGS_COUNT; i++) {
        nvs_get_i32(kept, KEYS[i], &settings[i].value);  // stays as it is if nothing is stored
    }
    pocketnic_config_t config = POCKETNIC_CONFIG_DEFAULT();
    config.card = &card;
    ESP_ERROR_CHECK(pocketnic_start(&config));
}
```

| Field | What it is |
|---|---|
| `name` | up to 24 characters; the user can change it in the app |
| `maker` | your name, up to 24 characters |
| `kind` | the picture: `pet`, `keychain`, `watch`, `display` or `sensor`; anything else is a plain box |
| `color` | `0xRRGGBB` |

PocketNIC keeps `settings[].value` up to date, but does not store it. That is why the code above saves and loads it.

**Changed on the device itself**, for example with a button? Tell the app: `pocketnic_set_value(BRIGHTNESS, 80);`

**Limits:** 32 settings, labels under 32 characters, 2 KB for everything together. If a setting is wrong or there is too much, `pocketnic_start()` returns an error.

## Show the battery

```c
pocketnic_set_battery(76, false);  // percent, charging
```

The app shows it next to the device's name. How to measure it depends on your board. Call this as often as you like, for example once a minute: PocketNIC sends only changes. It works without a card too. A device that never calls it has no battery in the app.

The phone also shows a notification when the battery falls to 20%. The user can choose another level or switch it off on the device's page. Your firmware needs nothing else for that.

## More

To receive links and pictures from other apps, see [Share from the phone](sharing.md).

To let the user choose the Wi-Fi of your device on the same page, see [Wi-Fi](wifi.md).

A complete program is in [`desk_friend`](../firmware/examples/desk_friend).
