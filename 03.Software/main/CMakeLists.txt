file(GLOB_RECURSE SRC_DRIVER ${CMAKE_SOURCE_DIR} "driver/*.c")
file(GLOB_RECURSE SRC_UI ${CMAKE_SOURCE_DIR} "ui/*.c" "ui/*.cpp")
file(GLOB_RECURSE SRC_ACTIONS ${CMAKE_SOURCE_DIR} "actions/*.c")
set(priv_requires fatfs console)

if(CONFIG_EXAMPLE_STORAGE_MEDIA_SPIFLASH)
    list(APPEND priv_requires wear_levelling esp_partition)
endif()

idf_component_register(
    SRCS
    ${SRC_DRIVER}
    ${SRC_UI}
    ${SRC_ACTIONS}
    "lvgl_helper.c" 
    "main.c"
    "eez_vars.c"
    "file_explorer.c"
    "burner.c"
    "program_tool.c"
    "wifi_station.c"
    "weather_request.c"
    INCLUDE_DIRS 
    "."
    "driver"
    "ui"
    "actions"
    REQUIRES cmsis-dap rts_elf rts_libihex esp_wifi nvs_flash esp_http_client json
    PRIV_REQUIRES "${priv_requires}"
    PRIV_REQUIRES spi_flash
    )
add_compile_definitions(LV_LVGL_H_INCLUDE_SIMPLE)