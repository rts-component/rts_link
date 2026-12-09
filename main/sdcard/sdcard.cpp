#include "sdcard.h"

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
sdmmc_card_t *card = nullptr;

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

} // namespace

bool SdCard::init()
{
    if (card != nullptr) return true;

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = CONFIG_RTS_LINK_SDCARD_MAX_FREQ_KHZ;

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

    esp_vfs_fat_mount_config_t mount_config = VFS_FAT_MOUNT_DEFAULT_CONFIG();
    mount_config.max_files = 5;

    const esp_err_t result = esp_vfs_fat_sdmmc_mount(
        kMountPoint, &host, &slot, &mount_config, &card);
    if (result != ESP_OK) {
        ESP_LOGE(kTag, "SD card mount failed: %s", esp_err_to_name(result));
        card = nullptr;
        return false;
    }

    sdmmc_card_print_info(stdout, card);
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
    if (card == nullptr) return;
    esp_vfs_fat_sdcard_unmount(kMountPoint, card);
    card = nullptr;
}

} // namespace app
