file(GLOB_RECURSE SRC_CMSIS_DAP ${CMAKE_SOURCE_DIR} "cmsis-dap/*.c" "interface/*.c" "config/*.c")
idf_component_register(
	SRCS
	${SRC_CMSIS_DAP}
	INCLUDE_DIRS
		"cmsis-dap"
		"interface"
		"config"
		"test"
		"test/doc/bin2array"
		"test/doc/FlashAlgo"
	PRIV_REQUIRES
		"esp_driver_gpio"
		"esp_hal_gpio"
		"esp_timer"
)