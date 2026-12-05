#ifndef _WIFI_STATION_H_
#define _WIFI_STATION_H_
#include "stdbool.h"

void wifi_station_init(void);
void wifi_station_set_new(const char *ssid, const char *password);
bool wifi_station_is_connected(void);

#endif
