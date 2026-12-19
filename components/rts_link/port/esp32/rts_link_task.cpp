// The rts_link port: the probe, the DAP core and the USB device, plus the task
// that services them.
//
// app_main only brings this up and then returns; everything that blocks (probe
// access, USB request handling) lives behind rts_link_start_task() so a board that
// wires a different transport or probe still gets the same entry point.

#include "rts_link_task.h"

#include <cstdio>

#include "esp_log.h"
#include "esp_mac.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "dap.h"
#include "dap_config.h"
#include "probe_esp32.h"
#include "rts_link_usb.h"
#include "swdhost.h"
#include "usb_cherryusb.h"

static const char *kTag = "rts_link";

namespace {

constexpr const char *kTaskName = "rts_link";
constexpr uint32_t kTaskStack = 4 * 1024;
constexpr UBaseType_t kTaskPriority = 5;
constexpr BaseType_t kTaskCore = 0;

rtslink::Esp32Probe s_probe;
constexpr const char *kSwdImpl = "gpio-bitbang";

// The USB serial number: the device MAC, so two probes on one host stay apart.
// DapInfo only stores a pointer to this buffer; read_serial() fills it before
// the USB device is initialized.
char s_serial[13] = "000000000000";

rtslink::DapInfo make_dap_info()
{
    rtslink::DapInfo info;
    info.serial = s_serial;
    return info;
}

rtslink::Dap s_dap(s_probe, make_dap_info());
rtslink::SwdHost s_host(s_probe);
rtslink::UsbCherryUsb s_usb(s_dap);

void read_serial(void)
{
    uint8_t mac[6] = {0};

    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        std::snprintf(s_serial, sizeof(s_serial), "%02X%02X%02X%02X%02X%02X",
                      mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
}

void service_task(void *arg)
{
    auto *usb = static_cast<rtslink::UsbCherryUsb *>(arg);

    for (;;) {
        usb->poll();
    }
}

} // namespace

namespace rtslink {

esp_err_t rts_link_start_task(void)
{
    read_serial();

    ESP_LOGI(kTag, "CMSIS-DAP ready (%s, SWCLK=%d, SWDIO=%d, nRESET=%d, serial=%s)",
             kSwdImpl, DAP_SWCLK_PIN, DAP_SWDIO_PIN, DAP_NRST_PIN, s_serial);

    if (!s_usb.init()) {
        ESP_LOGE(kTag, "usb init failed");
        return ESP_FAIL;
    }

    if (xTaskCreatePinnedToCore(service_task, kTaskName, kTaskStack, &s_usb,
                                kTaskPriority, nullptr, kTaskCore) != pdPASS) {
        ESP_LOGE(kTag, "cannot create the %s task", kTaskName);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

Probe &rts_link_probe()
{
    return static_cast<Probe &>(s_probe);
}

SwdHost &rts_link_host()
{
    return s_host;
}

} // namespace rtslink

extern "C" esp_err_t rts_link_usb_detach(void)
{
    s_usb.deinit();
    return ESP_OK;
}

extern "C" esp_err_t rts_link_usb_attach(void)
{
    return s_usb.init() ? ESP_OK : ESP_FAIL;
}
