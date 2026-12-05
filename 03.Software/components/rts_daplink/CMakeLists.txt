idf_component_register(
    SRCS
        "main.cpp"
        "src/dap.cpp"
        "src/probe_esp32.cpp"
        "src/usb_cherryusb.cpp"
    INCLUDE_DIRS
        "include"
        "src"
    REQUIRES
        "cherry-embedded__cherryusb"
    PRIV_REQUIRES
        efuse
        esp_driver_gpio
        esp_hw_support
        esp_timer
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    RTS_DAP_SWCLK_PIN=${CONFIG_RTS_DAPLINK_SWCLK_GPIO}
    RTS_DAP_SWDIO_PIN=${CONFIG_RTS_DAPLINK_SWDIO_GPIO}
    RTS_DAP_NRST_PIN=${CONFIG_RTS_DAPLINK_NRST_GPIO}
    RTS_DAP_DEFAULT_CLOCK_HZ=${CONFIG_RTS_DAPLINK_DEFAULT_CLOCK_HZ}
    RTS_DAP_PRODUCT_NAME="${CONFIG_RTS_DAPLINK_PRODUCT_NAME}"
)
