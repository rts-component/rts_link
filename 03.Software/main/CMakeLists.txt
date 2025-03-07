file(GLOB_RECURSE SRC_DRIVER ${CMAKE_SOURCE_DIR} "driver/*.c")
file(GLOB_RECURSE SRC_UI ${CMAKE_SOURCE_DIR} "ui/*.c" "ui/*.cpp")
idf_component_register(
    SRCS
    ${SRC_DRIVER}
    ${SRC_UI}
    "lvgl_helper.c" 
    "main.c"
    PRIV_REQUIRES spi_flash
    INCLUDE_DIRS 
    "."
    "driver"
    "ui"
    )
add_compile_definitions(LV_LVGL_H_INCLUDE_SIMPLE)