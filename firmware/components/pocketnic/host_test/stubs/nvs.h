// A flash with room for one value, see test_owner.c.
#pragma once
#include <stddef.h>
typedef int esp_err_t, nvs_handle_t;
enum { ESP_OK, ESP_FAIL = -1, NVS_READONLY = 0, NVS_READWRITE };
esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *h);
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *len);
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *in, size_t len);
esp_err_t nvs_commit(nvs_handle_t h);
void nvs_close(nvs_handle_t h);
const char *esp_err_to_name(esp_err_t err);
