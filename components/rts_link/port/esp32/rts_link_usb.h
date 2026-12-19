#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Release the USB peripheral from the CMSIS-DAP/CDC device so another USB
// device class can be enumerated, and bring CMSIS-DAP/CDC back afterwards.
esp_err_t rts_link_usb_detach(void);
esp_err_t rts_link_usb_attach(void);

#ifdef __cplusplus
}
#endif
