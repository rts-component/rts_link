set(app_sources
    "main.cpp"
    "sdcard/sdcard.cpp"
    "pikapython/pika_fs_support.c"
    "pikapython/pika_support.c"
)

# The REPL is optional; the interpreter itself is not.
if(CONFIG_RTS_LINK_CONSOLE_ENABLE)
    list(APPEND app_sources "pikapython/pika_shell_support.c")
endif()

idf_component_register(
    SRCS ${app_sources}
    INCLUDE_DIRS
        "."
        "sdcard"
        "pikapython"
    REQUIRES
        rts_link
    PRIV_REQUIRES
        efuse
        esp_driver_sdmmc
        esp_timer
        fatfs
        python
)
