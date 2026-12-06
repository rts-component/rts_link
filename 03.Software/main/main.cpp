

#include <cstdio>

#include "esp_mac.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "dap.h"
#include "swdhost.h"
#include "probe_esp32.h"
#include "probe_esp32_dedic.h"
#include "dap_config.h"
#include "usb_cherryusb.h"
#include "sdcard.h"

#include "pika_flasher_support.h"
#include "pika_fs_support.h"
#include "pika_support.h"

#if CONFIG_RTS_LINK_SWDHOST_SELFTEST
#include "test_swdhost_device.h"
#endif

#if CONFIG_RTS_LINK_CONSOLE_ENABLE
#include "pika_shell_support.h"
#endif

namespace {

const char *kTag = "rts_link";

char g_serial[13] = "000000000000";

// Two independent implementations; the Kconfig choice only picks which one is
// instantiated. Both are compiled, so a bug in one never hides in the other.
#if CONFIG_RTS_LINK_SWD_IMPL_DEDIC
rtslink::Esp32ProbeDedic g_probe;
constexpr const char *kSwdImpl = "dedicated-gpio";
#else
rtslink::Esp32Probe g_probe;
constexpr const char *kSwdImpl = "gpio-bitbang";
#endif

rtslink::Dap g_dap(g_probe);
rtslink::SwdHost g_host(g_probe);
rtslink::UsbCherryUsb g_usb(g_dap);

// The interpreter root takes a single hook, so every module adds its commands
// here.
void register_board_commands(void *root)
{
    pika_fs_register_commands(root);
    pika_flasher_support_register_commands(root);
#if CONFIG_RTS_LINK_SWDHOST_SELFTEST
    swdhost_selftest_register_commands(root);
#endif
}

} // namespace

extern "C" void app_main(void)
{
#if CONFIG_RTS_LINK_SDCARD_ENABLE
    if (!app::SdCard::init()) {
        ESP_LOGW(kTag, "SD/TF card unavailable");
    }
#if CONFIG_RTS_LINK_SDCARD_SELFTEST
    else if (!app::SdCard::self_test()) {
        ESP_LOGE(kTag, "SD/TF card self test failed");
    }
#endif
#endif

    uint8_t mac[6] = {0};
    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        std::snprintf(g_serial, sizeof(g_serial), "%02X%02X%02X%02X%02X%02X",
                      mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }

    if (!g_probe.init()) {
        ESP_LOGE(kTag, "probe init failed");
    }

    ESP_LOGI(kTag, "CMSIS-DAP ready (%s, SWCLK=%d, SWDIO=%d, nRESET=%d, serial=%s)",
             kSwdImpl, DAP_SWCLK_PIN, DAP_SWDIO_PIN, DAP_NRST_PIN, g_serial);

    if (!g_usb.init()) {
        ESP_LOGE(kTag, "usb init failed");
        return;
    }

    // PikaPython runs whether or not the console is enabled: the interpreter is
    // created here, the REPL is what the Kconfig switch adds. The file-system
    // port also defines strong pika_platform_f* symbols, so hooking it in keeps
    // that object in the link.
    pika_support_init();
    pika_flasher_support_init(&g_host);
    pika_support_set_root_hook(register_board_commands);

#if CONFIG_RTS_LINK_SWDHOST_SELFTEST
    swdhost_selftest_init(&g_probe);
#endif

#if CONFIG_RTS_LINK_CONSOLE_ENABLE
    // Own task: the REPL blocks on the console port and must never stall
    // g_usb.poll(), which is what answers CMSIS-DAP requests.
    pika_shell_start();
#endif

    while (true) {
        g_usb.poll();
    }
}
