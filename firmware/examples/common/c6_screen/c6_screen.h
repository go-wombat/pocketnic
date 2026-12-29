// SPDX-License-Identifier: Apache-2.0
// The screen of a Waveshare ESP32-C6-LCD-1.47 and a small face to show on it.
#pragma once
#include "lvgl.h"

enum { SCREEN_WIDTH = 172, SCREEN_HEIGHT = 320 };
typedef enum { FACE_HAPPY, FACE_BUSY, FACE_ASLEEP, FACE_SAD } face_mood_t;

// Starts LVGL, calls `create` to fill the first page, then turns on the light.
// Afterwards, hold lvgl_port_lock(0) around every LVGL call.
void screen_start(void (*create)(void));
// One face per program. Returns its container.
lv_obj_t *face_create(lv_obj_t *parent, lv_color_t color);
void face_set_mood(face_mood_t mood);
void face_set_color(lv_color_t color);  // while awake; shown by the next face_set_mood()
void screen_set_light(int percent);     // of what is safe for this screen
// Centred white text that wraps, `y` pixels from the top.
lv_obj_t *screen_label(const lv_font_t *font, int y);
