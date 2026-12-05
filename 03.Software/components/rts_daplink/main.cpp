

#include <cstdio>

#include "esp_mac.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "dap.h"
#include "probe_esp32.h"
#include "rts_dap_config.h"
#include "usb_cherryusb.h"

namespace {

const char *kTag = "rts_daplink";

char g_serial[13] = "000000000000";

rts::Esp32Probe g_probe;
rts::Dap g_dap(g_probe, rts::DapInfo{"RTS", RTS_DAP_PRODUCT_NAME, g_serial, RTS_DAP_VERSION});
rts::UsbCherryUsb g_usb(g_dap, "RTS", RTS_DAP_PRODUCT_NAME, g_serial);

} // namespace

extern "C" void app_main(void)
{
    uint8_t mac[6] = {0};
    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        std::snprintf(g_serial, sizeof(g_serial), "%02X%02X%02X%02X%02X%02X",
                      mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }

    if (!g_probe.init()) {
        ESP_LOGE(kTag, "probe init failed");
    }

    ESP_LOGI(kTag, "CMSIS-DAP ready (SWCLK=%d, SWDIO=%d, nRESET=%d, serial=%s)",
             RTS_DAP_SWCLK_PIN, RTS_DAP_SWDIO_PIN, RTS_DAP_NRST_PIN, g_serial);

    if (!g_usb.init()) {
        ESP_LOGE(kTag, "usb init failed");
        return;
    }

    while (true) {
        g_usb.poll();
    }
}
