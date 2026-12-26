#pragma once
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
typedef int nvs_handle_t;
enum { ESP_OK, ESP_ERR_NVS_NOT_FOUND, NVS_READONLY, NVS_READWRITE };
int nvs_open(const char *, int, nvs_handle_t *);
void nvs_close(nvs_handle_t);
int nvs_get_blob(nvs_handle_t, const char *, void *, size_t *);
int nvs_set_blob(nvs_handle_t, const char *, const void *, size_t);
int nvs_get_str(nvs_handle_t, const char *, char *, size_t *);
int nvs_get_u8(nvs_handle_t, const char *, uint8_t *);
int nvs_set_u8(nvs_handle_t, const char *, uint8_t);
int nvs_get_u16(nvs_handle_t, const char *, uint16_t *);
int nvs_set_u16(nvs_handle_t, const char *, uint16_t);
int nvs_commit(nvs_handle_t);
