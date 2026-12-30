// SPDX-License-Identifier: Apache-2.0
// What the phone app shows about your device: its name and look, and settings that
// the app draws for you. Everything is optional. Only the paired phone gets it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { POCKETNIC_MAX_SETTINGS = 32 };

typedef enum {
    POCKETNIC_SWITCH = 1,  // value 0 or 1
    POCKETNIC_NUMBER,      // value from min to max
    POCKETNIC_CHOICE,      // value is the position in `options`, from 0
    POCKETNIC_BUTTON,      // no value; on_change is called for every press
} pocketnic_setting_type_t;

typedef struct {
    pocketnic_setting_type_t type;
    const char *label;    // "Brightness"
    const char *group;    // heading above it, NULL for none; neighbours with the same one share it
    int32_t value;        // what it is now; PocketNIC changes it when the phone does
    int32_t min, max;     // POCKETNIC_NUMBER
    int32_t step;         // POCKETNIC_NUMBER, 0 means 1
    const char *unit;     // POCKETNIC_NUMBER: "%", may be NULL
    const char *options;  // POCKETNIC_CHOICE: "Cat|Dog|Robot". POCKETNIC_BUTTON: the word on it, "Beep"
    bool confirm;         // POCKETNIC_BUTTON: red, and the app asks first
} pocketnic_setting_t;

// Something that the user sent to the device from another app's share menu. Everything
// here is valid only during on_share: copy what you want to keep.
typedef struct {
    const char *link;      // the link, or NULL
    const char *text;      // what came with the link, or the shared text itself; may be NULL
    const uint8_t *image;  // a JPEG file, or NULL
    size_t image_size;
    uint16_t image_width, image_height;
} pocketnic_shared_t;

// What the device takes. The phone offers it only for things that fit.
typedef struct {
    // Which links: "open.spotify.com|google.com/maps". A site includes its subdomains, and
    // a path includes everything that starts with it. "*" takes all links, NULL none.
    const char *links;
    bool text;
    uint16_t image_width, image_height;  // the phone shrinks pictures to fit in; 0 for no pictures
    // The longest thing you want, in bytes. PocketNIC needs this much memory while it
    // arrives and until on_share returns. 0 means 2048, or 24576 with pictures.
    size_t max_size;
    // May take its time and use the network. One call at a time, together with on_change.
    void (*on_share)(const pocketnic_shared_t *shared);
} pocketnic_share_t;

typedef struct {
    const char *name;   // "Mochi", up to 24 characters; the user can change it in the app
    const char *maker;  // "Tiny Pets Lab", up to 24 characters; shown as "not verified"
    const char *kind;   // "pet", "keychain", "watch", "display", "sensor" or NULL: picks the drawing
    uint32_t color;     // 0xRRGGBB, 0 lets the app choose

    pocketnic_setting_t *settings;  // up to POCKETNIC_MAX_SETTINGS
    size_t settings_count;
    // The user changed settings[index]. Return NULL to accept, or a short reason such as
    // "Battery is low", which the app shows while the old value stays. Values are already
    // checked against the limits. Store what should survive a restart. The app
    // waits for the answer, so leave long work to a task of yours.
    const char *(*on_change)(size_t index, int32_t value);

    pocketnic_share_t share;
} pocketnic_card_t;

// Tells the app that settings[index] has a new value, for example after a press on the
// device itself. Callable from any task, not from an interrupt.
void pocketnic_set_value(size_t index, int32_t value);

#ifdef __cplusplus
}
#endif
