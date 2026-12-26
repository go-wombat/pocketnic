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

#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum { MOSI = 6, SCLK = 7, CS = 14, DC = 15, RST = 21, LIGHT = 22, WIDTH = 172, HEIGHT = 320, GAP = 34 };

#define ORANGE lv_color_hex(0xFF9F2E)
#define GRAY lv_color_hex(0x8A8178)
#define GREEN lv_color_hex(0x3DDC6B)
#define RED lv_color_hex(0xFF5A4F)
#define INK lv_color_hex(0x1C1108)

typedef enum { HAPPY, BUSY, SAD } mood_t;
static lv_obj_t *head, *ears[2], *eyes[2], *mouth, *title, *detail, *bar;

static void set_mood(mood_t m)
{
    lv_color_t color = m == SAD ? GRAY : ORANGE;
    lv_obj_set_style_bg_color(head, color, 0);
    for (int i = 0; i < 2; i++) {
        lv_obj_set_style_bg_color(ears[i], lv_color_darken(color, LV_OPA_20), 0);
        lv_obj_set_height(eyes[i], m == BUSY ? 26 : 20);
    }
    // An arc of the lower half smiles, one of the upper half does not.
    lv_arc_set_bg_angles(mouth, m == SAD ? 215 : 35, m == SAD ? 325 : 145);
    lv_obj_align(mouth, LV_ALIGN_CENTER, 0, m == SAD ? 34 : 6);
}

static lv_obj_t *shape(lv_obj_t *parent, int w, int h, int x, int y, lv_color_t color)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_align(o, LV_ALIGN_CENTER, x, y);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, color, 0);
    return o;
}

static lv_obj_t *label(const lv_font_t *font, int y)
{
    lv_obj_t *l = lv_label_create(lv_screen_active());
    lv_obj_set_width(l, WIDTH - 16);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    return l;
}

static void create_page(void)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_scrollable(screen, false);
    for (int i = 0; i < 2; i++) {
        ears[i] = shape(screen, 26, 54, i ? 32 : -32, -122, ORANGE);
    }
    head = shape(screen, 124, 104, 0, -68, ORANGE);
    lv_obj_set_style_radius(head, 50, 0);
    for (int i = 0; i < 2; i++) {
        eyes[i] = shape(head, 12, 20, i ? 24 : -24, -8, INK);
    }
    mouth = lv_arc_create(head);
    lv_obj_remove_style(mouth, NULL, LV_PART_KNOB);
    lv_obj_remove_style(mouth, NULL, LV_PART_INDICATOR);
    lv_obj_set_size(mouth, 30, 30);
    lv_obj_set_style_arc_width(mouth, 5, 0);
    lv_obj_set_style_arc_color(mouth, INK, 0);
    title = label(&lv_font_montserrat_28, 158);
    detail = label(&lv_font_montserrat_16, 198);
    bar = lv_bar_create(screen);
    lv_obj_set_size(bar, WIDTH - 32, 10);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_set_style_bg_color(bar, GREEN, LV_PART_INDICATOR);
    lv_label_set_text(title, "PocketNIC");
    lv_label_set_text(detail, "Waiting for a test");
    set_mood(HAPPY);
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
        set_mood(BUSY);
    } else if (strncmp(line, "pass", 4) == 0 || strncmp(line, "fail", 4) == 0) {
        bool ok = line[0] == 'p';
        failed += !ok;
        lv_bar_set_value(bar, lv_bar_get_value(bar) + 1, LV_ANIM_ON);
        lv_label_set_text(title, ok ? "Pass" : "Fail");
        lv_obj_set_style_text_color(title, ok ? GREEN : RED, 0);
        if (failed) {
            lv_obj_set_style_bg_color(bar, RED, LV_PART_INDICATOR);
        }
        set_mood(ok ? HAPPY : SAD);
    } else if (sscanf(line, "done %d %d", &n, &of) == 2) {
        lv_bar_set_value(bar, lv_bar_get_max_value(bar), LV_ANIM_ON);
        lv_label_set_text(title, n == of ? "All passed" : "Problems");
        lv_obj_set_style_text_color(title, n == of ? GREEN : RED, 0);
        lv_label_set_text_fmt(detail, "%d of %d checks passed", n, of);
        set_mood(n == of ? HAPPY : SAD);
    }
}

static void start_screen(void)
{
    spi_bus_config_t bus = {.mosi_io_num = MOSI, .miso_io_num = -1, .sclk_io_num = SCLK, .quadwp_io_num = -1,
                            .quadhd_io_num = -1, .max_transfer_sz = WIDTH * 40 * 2};
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t wire = {.cs_gpio_num = CS, .dc_gpio_num = DC, .pclk_hz = 40 * 1000 * 1000,
                                          .lcd_cmd_bits = 8, .lcd_param_bits = 8, .trans_queue_depth = 10};
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &wire, &io));
    esp_lcd_panel_handle_t panel;
    esp_lcd_panel_dev_config_t dev = {.reset_gpio_num = RST, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB, .bits_per_pixel = 16};
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &dev, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(panel, GAP, 0));

    lvgl_port_cfg_t port = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_ERROR_CHECK(lvgl_port_init(&port));
    lvgl_port_display_cfg_t display = {.io_handle = io, .panel_handle = panel, .buffer_size = WIDTH * 40, .double_buffer = true,
                                       .hres = WIDTH, .vres = HEIGHT, .color_format = LV_COLOR_FORMAT_RGB565,
                                       .flags = {.buff_dma = true, .swap_bytes = true}};
    assert(lvgl_port_add_disp(&display));
    lvgl_port_lock(0);
    create_page();
    lvgl_port_unlock();
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
    vTaskDelay(pdMS_TO_TICKS(150));  // first picture, then light
    // The maker warns that more than half brightness can damage the screen.
    ESP_ERROR_CHECK(ledc_timer_config(&(ledc_timer_config_t){
        .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT, .freq_hz = 5000}));
    ESP_ERROR_CHECK(ledc_channel_config(&(ledc_channel_config_t){
        .gpio_num = LIGHT, .speed_mode = LEDC_LOW_SPEED_MODE, .duty = 1023 * 45 / 100}));
}

void app_main(void)
{
    usb_serial_jtag_driver_config_t usb = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    usb_serial_jtag_vfs_use_driver();
    start_screen();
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
