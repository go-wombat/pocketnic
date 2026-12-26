// SPDX-License-Identifier: Apache-2.0
// A small screen that shows how a run of tools/net_test.py is going. It has no
// radio and no PocketNIC: the computer sends it lines over USB.
//
//   test <number> <of> <name>    a check begins
//   pass | fail                  it ended
//   done <passed> <of>           the run ended
//
// Board: Waveshare ESP32-C6-LCD-1.47.
#include <stdio.h>
#include <string.h>

#include "c6_screen.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define ORANGE lv_color_hex(0xFF9F2E)
#define GREEN lv_color_hex(0x3DDC6B)
#define RED lv_color_hex(0xFF5A4F)

static lv_obj_t *title, *detail, *bar;

static void create_page(void)
{
    face_create(lv_screen_active(), ORANGE);
    title = screen_label(&lv_font_montserrat_28, 158);
    detail = screen_label(&lv_font_montserrat_16, 198);
    bar = lv_bar_create(lv_screen_active());
    lv_obj_set_size(bar, SCREEN_WIDTH - 32, 10);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_set_style_bg_color(bar, GREEN, LV_PART_INDICATOR);
    lv_label_set_text(title, "PocketNIC");
    lv_label_set_text(detail, "Waiting for a test");
}

static void show(const char *line)
{
    static int failed;
    int n, of;
    char name[80];
    if (sscanf(line, "test %d %d %79[^\r\n]", &n, &of, name) == 3) {
        if (n == 1) {
            failed = 0;
            lv_obj_set_style_bg_color(bar, GREEN, LV_PART_INDICATOR);
        }
        lv_bar_set_range(bar, 0, of);
        lv_bar_set_value(bar, n - 1, LV_ANIM_OFF);
        lv_label_set_text_fmt(title, "%d / %d", n, of);
        lv_obj_set_style_text_color(title, lv_color_white(), 0);
        lv_label_set_text(detail, name);
        face_set_mood(FACE_BUSY);
    } else if (strncmp(line, "pass", 4) == 0 || strncmp(line, "fail", 4) == 0) {
        bool ok = line[0] == 'p';
        failed += !ok;
        lv_bar_set_value(bar, lv_bar_get_value(bar) + 1, LV_ANIM_ON);
        lv_label_set_text(title, ok ? "Pass" : "Fail");
        lv_obj_set_style_text_color(title, ok ? GREEN : RED, 0);
        if (failed) {
            lv_obj_set_style_bg_color(bar, RED, LV_PART_INDICATOR);
        }
        face_set_mood(ok ? FACE_HAPPY : FACE_SAD);
    } else if (sscanf(line, "done %d %d", &n, &of) == 2) {
        lv_bar_set_value(bar, lv_bar_get_max_value(bar), LV_ANIM_ON);
        lv_label_set_text(title, n == of ? "All passed" : "Problems");
        lv_obj_set_style_text_color(title, n == of ? GREEN : RED, 0);
        lv_label_set_text_fmt(detail, "%d of %d checks passed", n, of);
        face_set_mood(n == of ? FACE_HAPPY : FACE_SAD);
    }
}

void app_main(void)
{
    usb_serial_jtag_driver_config_t usb = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    usb_serial_jtag_vfs_use_driver();
    screen_start(create_page);
    printf("SCREEN READY\n");
    static char line[120];
    while (true) {
        if (!fgets(line, sizeof(line), stdin)) {
            clearerr(stdin);
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        lvgl_port_lock(0);
        show(line);
        lvgl_port_unlock();
    }
}
