#pragma once

#include "sdmmc_cmd.h"

namespace app {

class SdCard {
public:
    static bool init();
    static void deinit();
    static const char *mount_point() { return "/sdcard"; }

    // Unmount the filesystem and hand the raw card over to USB mass storage;
    // enter_usb_mode() / exit_usb_mode() remount the filesystem afterwards so
    // the FAT cache cannot go stale while the host writes sectors.
    static bool enter_usb_mode();
    static bool exit_usb_mode();
    static sdmmc_card_t *card();

    // Write, read back, verify and delete a scratch file.
    static bool self_test();
};

} // namespace app

