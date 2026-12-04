file(GLOB_RECURSE SRC_DRIVER ${CMAKE_SOURCE_DIR} "driver/*.c")
file(GLOB_RECURSE SRC_UI ${CMAKE_SOURCE_DIR} "ui/*.c" "ui/*.cpp")
file(GLOB_RECURSE SRC_ACTIONS ${CMAKE_SOURCE_DIR} "actions/*.c")
file(GLOB_RECURSE SRC_CHERRYUSB ${CMAKE_SOURCE_DIR} "cherry_dap/*.c")
set(priv_requires fatfs console)

if(CONFIG_EXAMPLE_STORAGE_MEDIA_SPIFLASH)
    list(APPEND priv_requires wear_levelling esp_partition)
endif()

idf_component_register(
    SRCS
    ${SRC_DRIVER}
    ${SRC_UI}
    ${SRC_ACTIONS}
    ${SRC_CHERRYUSB}
    "lvgl_helper.c" 
    "main.c"
    "program_tool.c"
    "wifi_station.c"
    INCLUDE_DIRS 
    "."
    "driver"
    "ui"
    "actions"
    "cherry_dap"
    REQUIRES cmsis-dap rts_elf rts_libihex esp_wifi nvs_flash esp_http_client cjson rtt_view CherryRB
    esp_driver_gpio esp_driver_i2c esp_driver_i2s esp_driver_sdmmc esp_driver_spi esp_lcd
    PRIV_REQUIRES
    "${priv_requires}"
    spi_flash
    esp_timer
    )
add_compile_definitions(LV_LVGL_H_INCLUDE_SIMPLE)
add_definitions(-DCONFIG_CHERRYUSB_DEVICE_DCD="dwc2_esp")
add_definitions(-DCONFIG_USBDEV_ADVANCE_DESC=1)