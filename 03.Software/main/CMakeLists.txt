file(GLOB_RECURSE SRC_DRIVER ${CMAKE_SOURCE_DIR} "driver/*.c")
idf_component_register(
    SRCS
    ${SRC_DRIVER}
    "lvgl_helper.c" 
    "main.c"
    PRIV_REQUIRES spi_flash
    INCLUDE_DIRS 
    "."
    "driver"
    )
