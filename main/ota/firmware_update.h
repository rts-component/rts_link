#pragma once

#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FIRMWARE_UPDATE_VERSION_MAX 32
#define FIRMWARE_UPDATE_URL_MAX 512

typedef struct {
    char version[FIRMWARE_UPDATE_VERSION_MAX];
    char download_url[FIRMWARE_UPDATE_URL_MAX];
    char delta_url[FIRMWARE_UPDATE_URL_MAX];
} firmware_release_t;

typedef void (*firmware_update_progress_cb_t)(int bytes_read, int image_size, void *context);

esp_err_t firmware_update_fetch_latest(firmware_release_t *release);
esp_err_t firmware_update_install(const firmware_release_t *release,
                                  firmware_update_progress_cb_t progress_cb,
                                  void *context);

#ifdef __cplusplus
}
#endif
