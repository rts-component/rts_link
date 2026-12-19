#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t wifi_station_init(void);
esp_err_t wifi_station_set_new(const char *ssid, const char *password);
bool wifi_station_is_connected(void);

#ifdef __cplusplus
}
#endif
