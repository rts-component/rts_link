#ifndef _DRIVER_SDCARD_H_
#define _DRIVER_SDCARD_H_
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "driver/sdmmc_host.h"

#define MOUNT_POINT "/sdcard"

esp_err_t driver_sdcard_init(void);
sdmmc_card_t *driver_sdcard_get_card(void);

#endif