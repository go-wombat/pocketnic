// SPDX-License-Identifier: Apache-2.0
#include "c6_screen.h"

#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum { MOSI = 6, SCLK = 7, CS = 14, DC = 15, RST = 21, LIGHT = 22, GAP = 34 };

#define GRAY lv_color_hex(0x8A8178)
#define INK lv_color_hex(0x1C1108)

static lv_obj_t *head, *ears[2], *eyes[2], *mouth;
static lv_color_t awake;

void face_set_mood(face_mood_t m)
{
    lv_color_t color = m == FACE_SAD || m == FACE_ASLEEP ? GRAY : awake;
    lv_obj_set_style_bg_color(head, color, 0);
    for (int i = 0; i < 2; i++) {
        lv_obj_set_style_bg_color(ears[i], lv_color_darken(color, LV_OPA_20), 0);
        lv_obj_set_size(eyes[i], m == FACE_ASLEEP ? 18 : 12, m == FACE_ASLEEP ? 5 : m == FACE_BUSY ? 26 : 20);
    }
    // An arc of the lower half smiles, one of the upper half does not.
    lv_arc_set_bg_angles(mouth, m == FACE_SAD ? 215 : 35, m == FACE_SAD ? 325 : 145);
    lv_obj_align(mouth, LV_ALIGN_CENTER, 0, m == FACE_SAD ? 34 : 6);
}

void face_set_color(lv_color_t color) { awake = color; }

// The maker warns that more than half brightness can damage the screen.
static uint32_t duty(int percent) { return 1023 * 45 / 100 * percent / 100; }

void screen_set_light(int percent)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty(percent));
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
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

lv_obj_t *face_create(lv_obj_t *parent, lv_color_t color)
{
    awake = color;
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 140, 140);
    lv_obj_align(box, LV_ALIGN_TOP_MID, 0, 8);
    for (int i = 0; i < 2; i++) {
        ears[i] = shape(box, 26, 54, i ? 32 : -32, -40, color);
    }
    head = shape(box, 124, 104, 0, 14, color);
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
    face_set_mood(FACE_HAPPY);
    return box;
}

lv_obj_t *screen_label(const lv_font_t *font, int y)
{
    lv_obj_t *l = lv_label_create(lv_screen_active());
    lv_obj_set_width(l, SCREEN_WIDTH - 16);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    return l;
}

void screen_start(void (*create)(void))
{
    spi_bus_config_t bus = {.mosi_io_num = MOSI, .miso_io_num = -1, .sclk_io_num = SCLK, .quadwp_io_num = -1,
                            .quadhd_io_num = -1, .max_transfer_sz = SCREEN_WIDTH * 40 * 2};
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
    lvgl_port_display_cfg_t display = {.io_handle = io, .panel_handle = panel, .buffer_size = SCREEN_WIDTH * 40, .double_buffer = true,
                                       .hres = SCREEN_WIDTH, .vres = SCREEN_HEIGHT, .color_format = LV_COLOR_FORMAT_RGB565,
                                       .flags = {.buff_dma = true, .swap_bytes = true}};
    assert(lvgl_port_add_disp(&display));
    lvgl_port_lock(0);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);
    lv_obj_set_scrollable(lv_screen_active(), false);
    create();
    lvgl_port_unlock();
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
    vTaskDelay(pdMS_TO_TICKS(150));  // first picture, then light
    ESP_ERROR_CHECK(ledc_timer_config(&(ledc_timer_config_t){
        .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT, .freq_hz = 5000}));
    ESP_ERROR_CHECK(ledc_channel_config(&(ledc_channel_config_t){
        .gpio_num = LIGHT, .speed_mode = LEDC_LOW_SPEED_MODE, .duty = duty(100)}));
}
