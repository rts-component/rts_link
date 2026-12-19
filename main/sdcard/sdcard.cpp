#include "sdcard.h"
#include "sdcard_c.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#include "sdkconfig.h"

namespace app {
namespace {

const char *kTag = "sdcard";
constexpr const char *kMountPoint = "/sdcard";

enum class State {
    kUnmounted,
    kVfs,
    kRaw,
};

sdmmc_card_t *s_card = nullptr;
State state = State::kUnmounted;
sdmmc_host_t raw_host{};
bool raw_host_inited = false;

#ifndef CONFIG_RTS_LINK_SDCARD_MAX_FREQ_KHZ
#define CONFIG_RTS_LINK_SDCARD_MAX_FREQ_KHZ 20000
#endif
#ifndef CONFIG_RTS_LINK_SDCARD_PIN_CLK
#define CONFIG_RTS_LINK_SDCARD_PIN_CLK 47
#endif
#ifndef CONFIG_RTS_LINK_SDCARD_PIN_CMD
#define CONFIG_RTS_LINK_SDCARD_PIN_CMD 48
#endif
#ifndef CONFIG_RTS_LINK_SDCARD_PIN_D0
#define CONFIG_RTS_LINK_SDCARD_PIN_D0 21
#endif
#ifndef CONFIG_RTS_LINK_SDCARD_PIN_D1
#define CONFIG_RTS_LINK_SDCARD_PIN_D1 38
#endif
#ifndef CONFIG_RTS_LINK_SDCARD_PIN_D2
#define CONFIG_RTS_LINK_SDCARD_PIN_D2 39
#endif
#ifndef CONFIG_RTS_LINK_SDCARD_PIN_D3
#define CONFIG_RTS_LINK_SDCARD_PIN_D3 40
#endif

sdmmc_host_t make_host()
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = CONFIG_RTS_LINK_SDCARD_MAX_FREQ_KHZ;
    return host;
}

sdmmc_slot_config_t make_slot()
{
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
#if CONFIG_RTS_LINK_SDCARD_BUS_WIDTH_4
    slot.width = 4;
#else
    slot.width = 1;
#endif
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

#ifdef CONFIG_SOC_SDMMC_USE_GPIO_MATRIX
    slot.clk = static_cast<gpio_num_t>(CONFIG_RTS_LINK_SDCARD_PIN_CLK);
    slot.cmd = static_cast<gpio_num_t>(CONFIG_RTS_LINK_SDCARD_PIN_CMD);
    slot.d0 = static_cast<gpio_num_t>(CONFIG_RTS_LINK_SDCARD_PIN_D0);
#if CONFIG_RTS_LINK_SDCARD_BUS_WIDTH_4
    slot.d1 = static_cast<gpio_num_t>(CONFIG_RTS_LINK_SDCARD_PIN_D1);
    slot.d2 = static_cast<gpio_num_t>(CONFIG_RTS_LINK_SDCARD_PIN_D2);
    slot.d3 = static_cast<gpio_num_t>(CONFIG_RTS_LINK_SDCARD_PIN_D3);
#endif
#endif
    return slot;
}

void host_deinit(sdmmc_host_t &host)
{
#ifdef SDMMC_HOST_FLAG_DEINIT_ARG
    if (host.flags & SDMMC_HOST_FLAG_DEINIT_ARG) {
        if (host.deinit_p != nullptr) {
            host.deinit_p(host.slot);
        }
        return;
    }
#endif
    if (host.deinit != nullptr) {
        host.deinit();
    }
}

void release_raw_card()
{
    if (s_card != nullptr) {
        sdmmc_card_deinit(s_card);
        std::free(s_card);
        s_card = nullptr;
    }
    if (raw_host_inited) {
        host_deinit(raw_host);
        raw_host_inited = false;
    }
    state = State::kUnmounted;
}

} // namespace

bool SdCard::init()
{
    if (state == State::kVfs) return true;
    if (state == State::kRaw) {
        ESP_LOGW(kTag, "card is currently used by USB mass storage");
        return false;
    }

    sdmmc_host_t host = make_host();
    sdmmc_slot_config_t slot = make_slot();

    esp_vfs_fat_mount_config_t mount_config = VFS_FAT_MOUNT_DEFAULT_CONFIG();
    mount_config.max_files = 5;

    const esp_err_t result = esp_vfs_fat_sdmmc_mount(
        kMountPoint, &host, &slot, &mount_config, &s_card);
    if (result != ESP_OK) {
        ESP_LOGE(kTag, "SD card mount failed: %s", esp_err_to_name(result));
        s_card = nullptr;
        return false;
    }
    state = State::kVfs;

    sdmmc_card_print_info(stdout, s_card);
    ESP_LOGI(kTag, "mounted at %s", kMountPoint);

    char readme_path[64];
    std::snprintf(readme_path, sizeof(readme_path), "%s/readme.txt", kMountPoint);
    FILE *readme = std::fopen(readme_path, "rb");
    if (readme == nullptr) {
        readme = std::fopen(readme_path, "wb");
        if (readme != nullptr) {
            static const char content[] =
                "Copy *.FLM and firmware files (*.hex, *.elf, *.axf) here.\n";
            const size_t written =
                std::fwrite(content, 1, sizeof(content) - 1, readme);
            const bool flushed = std::fflush(readme) == 0;
            const bool closed = std::fclose(readme) == 0;
            if (written == sizeof(content) - 1 && flushed && closed) {
                ESP_LOGI(kTag, "created %s", readme_path);
            } else {
                ESP_LOGW(kTag, "failed to create %s", readme_path);
            }
        }
    } else {
        std::fclose(readme);
    }
    return true;
}

bool SdCard::enter_usb_mode()
{
    if (state == State::kRaw) return true;

    if (state == State::kVfs) {
        if (s_card == nullptr) {
            return false;
        }
        const esp_err_t err = esp_vfs_fat_sdcard_unmount(kMountPoint, s_card);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "unmount for USB failed: %s", esp_err_to_name(err));
            return false;
        }
        s_card = nullptr;
        state = State::kUnmounted;
    }

    sdmmc_host_t host = make_host();
    sdmmc_slot_config_t slot = make_slot();

    esp_err_t err = host.init();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "host init failed: %s", esp_err_to_name(err));
        return false;
    }

    err = sdmmc_host_init_slot(host.slot, &slot);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "slot init failed: %s", esp_err_to_name(err));
        host_deinit(host);
        return false;
    }

    sdmmc_card_t *raw = static_cast<sdmmc_card_t *>(std::calloc(1, sizeof(sdmmc_card_t)));
    if (raw == nullptr) {
        host_deinit(host);
        return false;
    }

    err = sdmmc_card_init(&host, raw);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "raw card init failed: %s", esp_err_to_name(err));
        std::free(raw);
        host_deinit(host);
        return false;
    }

    s_card = raw;
    raw_host = host;
    raw_host_inited = true;
    state = State::kRaw;
    return true;
}

bool SdCard::exit_usb_mode()
{
    if (state == State::kRaw) {
        release_raw_card();
    }
    return init();
}

sdmmc_card_t *SdCard::card()
{
    return (state == State::kRaw) ? s_card : nullptr;
}

bool SdCard::self_test()
{
    char path[64];
    std::snprintf(path, sizeof(path), "%s/_sdtest.bin", kMountPoint);

    constexpr size_t kSize = 4096;
    uint8_t *written = static_cast<uint8_t *>(std::malloc(kSize));
    uint8_t *readback = static_cast<uint8_t *>(std::malloc(kSize));
    if (written == nullptr || readback == nullptr) {
        std::free(written);
        std::free(readback);
        ESP_LOGE(kTag, "self-test: out of memory");
        return false;
    }
    std::memset(readback, 0, kSize);
    for (size_t i = 0; i < kSize; ++i) {
        written[i] = static_cast<uint8_t>(i * 7 + 0x5A);
    }

    FILE *file = std::fopen(path, "wb");
    if (file == nullptr) {
        std::free(written);
        std::free(readback);
        ESP_LOGE(kTag, "self-test: open for write failed");
        return false;
    }
    const size_t count = std::fwrite(written, 1, kSize, file);
    const bool flushed = std::fflush(file) == 0;
    std::fclose(file);
    if (count != kSize || !flushed) {
        ESP_LOGE(kTag, "self-test: write failed (%u/%u)", (unsigned)count,
                 (unsigned)kSize);
        std::remove(path);
        std::free(written);
        std::free(readback);
        return false;
    }

    file = std::fopen(path, "rb");
    if (file == nullptr) {
        std::free(written);
        std::free(readback);
        ESP_LOGE(kTag, "self-test: open for read failed");
        return false;
    }
    const size_t got = std::fread(readback, 1, kSize, file);
    std::fseek(file, 0, SEEK_END);
    const long length = std::ftell(file);
    std::fclose(file);

    bool ok = got == kSize && length == static_cast<long>(kSize);
    if (ok) {
        ok = std::memcmp(written, readback, kSize) == 0;
    }
    std::free(written);
    std::free(readback);
    std::remove(path);

    if (ok) {
        ESP_LOGI(kTag, "self-test passed: %u bytes write/read/verify, file removed",
                 (unsigned)kSize);
    } else {
        ESP_LOGE(kTag, "self-test failed: read %u bytes, size %ld",
                 (unsigned)got, length);
    }
    return ok;
}

void SdCard::deinit()
{
    if (state == State::kVfs) {
        if (s_card != nullptr) {
            esp_vfs_fat_sdcard_unmount(kMountPoint, s_card);
            s_card = nullptr;
        }
        state = State::kUnmounted;
    } else if (state == State::kRaw) {
        release_raw_card();
    }
}

} // namespace app

extern "C" bool sdcard_c_enter_usb_mode(void)
{
    return app::SdCard::enter_usb_mode();
}

extern "C" bool sdcard_c_exit_usb_mode(void)
{
    return app::SdCard::exit_usb_mode();
}

extern "C" void *sdcard_c_get_card(void)
{
    return app::SdCard::card();
}
