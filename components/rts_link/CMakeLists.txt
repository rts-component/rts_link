idf_component_register(
    SRCS
        "dap/dap.cpp"
        "dap/swdhost.cpp"
        "flasher/elf.cpp"
        "flasher/flasher.cpp"
        "flasher/flm.cpp"
        "flasher/hex.cpp"
        "port/esp32/probe_esp32.cpp"
        "port/esp32/probe_esp32_dedic.cpp"
        "port/esp32/cdc_console_hooks.c"
        "port/esp32/rts_link_task.cpp"
        "port/esp32/usb_cherryusb.cpp"
    INCLUDE_DIRS
        "dap"
        "flasher"
        "portable"
        "port/esp32"
    REQUIRES
        "cherry-embedded__cherryusb"
        # probe_esp32_dedic.h includes driver/dedic_gpio.h, and the probe
        # headers are part of this component's public interface.
        esp_driver_gpio
    PRIV_REQUIRES
        efuse
        esp_hw_support
        esp_timer
        python
)

# PUBLIC: the application entry point (main/main.cpp) picks the probe
# implementation and the USB strings from the same Kconfig values.
target_compile_definitions(${COMPONENT_LIB} PUBLIC
    DAP_SWCLK_PIN=${CONFIG_RTS_LINK_SWCLK_GPIO}
    DAP_SWDIO_PIN=${CONFIG_RTS_LINK_SWDIO_GPIO}
    DAP_NRST_PIN=${CONFIG_RTS_LINK_NRST_GPIO}
    DAP_DEFAULT_CLOCK_HZ=${CONFIG_RTS_LINK_DEFAULT_CLOCK_HZ}
    DAP_PRODUCT_NAME="${CONFIG_RTS_LINK_PRODUCT_NAME}"
    DAP_MANUFACTURER_NAME="${CONFIG_RTS_LINK_MANUFACTURER_NAME}"
)
