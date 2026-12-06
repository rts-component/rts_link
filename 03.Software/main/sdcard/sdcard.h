#pragma once

namespace app {

class SdCard {
public:
    static bool init();
    static void deinit();
    static const char *mount_point() { return "/sdcard"; }

    // Write, read back, verify and delete a scratch file.
    static bool self_test();
};

} // namespace app
