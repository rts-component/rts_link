idf_component_register(
    SRCS
        "main.cpp"
        "src/dap.cpp"
        "port/esp32/probe_esp32.cpp"
        "port/esp32/probe_esp32_dedic.cpp"
        "port/esp32/usb_cherryusb.cpp"
    INCLUDE_DIRS
        "src"
        "port/esp32"
    REQUIRES
        "cherry-embedded__cherryusb"
    PRIV_REQUIRES
        efuse
        esp_driver_gpio
        esp_hw_support
        esp_timer
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    DAP_SWCLK_PIN=${CONFIG_RTS_LINK_SWCLK_GPIO}
    DAP_SWDIO_PIN=${CONFIG_RTS_LINK_SWDIO_GPIO}
    DAP_NRST_PIN=${CONFIG_RTS_LINK_NRST_GPIO}
    DAP_DEFAULT_CLOCK_HZ=${CONFIG_RTS_LINK_DEFAULT_CLOCK_HZ}
    DAP_PRODUCT_NAME="${CONFIG_RTS_LINK_PRODUCT_NAME}"
)
