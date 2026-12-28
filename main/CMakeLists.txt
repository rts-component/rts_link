
file(GLOB_RECURSE SRC_DRIVER ${CMAKE_SOURCE_DIR} "driver/*.c")
file(GLOB_RECURSE SRC_UI ${CMAKE_SOURCE_DIR} "ui/*.c" "ui/*.cpp")
file(GLOB_RECURSE SRC_ACTIONS ${CMAKE_SOURCE_DIR} "actions/*.c")

set(app_sources
    ${SRC_DRIVER}
    ${SRC_UI}
    ${SRC_ACTIONS}
    "main.cpp"
    "sdcard/sdcard.cpp"
    "pikapython/pika_flasher_support.cpp"
    "pikapython/pika_fs_support.c"
    "pikapython/pika_support.c"
    "ota/firmware_update.c"
    "network/wifi_station.c"
    "lvgl_helper.c"
)

set(app_include_dirs)

# The REPL is optional; the interpreter itself is not.
if(CONFIG_RTS_LINK_CONSOLE_ENABLE)
    list(APPEND app_sources "pikapython/pika_shell_support.c")
endif()

# hosttest(): the SwdHost suites. The fake-target suite is shared with the PC
# build under components/rts_link/test/swdhost, so it is compiled here with its
# main() disabled.
#
# Note: component requirements are collected before sdkconfig is loaded, so
# `unity` has to be listed unconditionally in PRIV_REQUIRES below; only the
# sources can be gated on the Kconfig switch.
if(CONFIG_RTS_LINK_SWDHOST_SELFTEST)
    list(APPEND app_sources
        "${CMAKE_CURRENT_LIST_DIR}/../components/rts_link/test/swdhost/test_swdhost_device.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../components/rts_link/test/swdhost/test_swdhost.cpp"
    )
    list(APPEND app_include_dirs
        "${CMAKE_CURRENT_LIST_DIR}/../components/rts_link/test/swdhost"
    )
endif()

idf_component_register(
    SRCS ${app_sources}
    "actions/action_burner.cpp"
    INCLUDE_DIRS
        "."
        "sdcard"
        "network"
        "pikapython"
        "driver"
        "ui"
        "actions"
        "ota"
        ${app_include_dirs}
    REQUIRES
        rts_link
        esp_lcd
        esp_driver_gpio
        esp_driver_i2c
        esp_driver_spi
        esp_driver_i2s
        esp_wifi
        esp_netif
        esp_event
        nvs_flash
        lwip
        fatfs
        esp_https_ota
        esp_delta_ota
        app_update
        heap
        mbedtls
        cjson
    PRIV_REQUIRES
        efuse
        esp_driver_sdmmc
        esp_timer
        python
        unity
        esp_http_client
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE MOUNT_POINT=\"/sdcard\")

if(CONFIG_RTS_LINK_SWDHOST_SELFTEST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SWDHOST_TEST_NO_MAIN=1)
endif()
