# Standalone host-side build of the rts_link SwdHost tests.
#
# Unity comes from the ESP-IDF tree: it is the test library the device build uses
# as well, so PC and board run exactly the same cases. Point UNITY_DIR at
# <esp-idf>/components/unity, or let IDF_PATH provide it.
#
#   cmake -S components/rts_link/test/swdhost -B build/swdhost_tests -G Ninja
#   cmake --build build/swdhost_tests
#   ctest --test-dir build/swdhost_tests --output-on-failure
cmake_minimum_required(VERSION 3.16)
project(rts_link_host_tests C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# --- Unity ------------------------------------------------------------------
if(NOT UNITY_DIR AND DEFINED ENV{IDF_PATH})
    set(UNITY_DIR "$ENV{IDF_PATH}/components/unity")
endif()

if(NOT UNITY_DIR OR NOT EXISTS "${UNITY_DIR}/unity/src/unity.c")
    message(FATAL_ERROR
        "Unity not found. Point UNITY_DIR at <esp-idf>/components/unity, e.g.\n"
        "  cmake -S ... -B ... -DUNITY_DIR=D:/Espressif/v6.1.1/esp-idf/components/unity")
endif()

add_library(unity STATIC "${UNITY_DIR}/unity/src/unity.c")
target_include_directories(unity PUBLIC "${UNITY_DIR}/unity/src")
if(MSVC)
    target_compile_options(unity PRIVATE /w)
else()
    target_compile_options(unity PRIVATE -w)
endif()

# --- tests ------------------------------------------------------------------
add_executable(swd_host_tests
    test_swdhost.cpp
    ../../dap/dap.cpp
    ../../dap/swdhost.cpp
    ../../portable/probe.cpp
)

target_include_directories(swd_host_tests PRIVATE
    .
    ../../dap
    ../../portable
)

target_link_libraries(swd_host_tests PRIVATE unity)

if(MSVC)
    target_compile_options(swd_host_tests PRIVATE /W4)
else()
    target_compile_options(swd_host_tests PRIVATE -Wall -Wextra -Werror)
endif()

add_executable(rts_link_parser_tests
    test_parsers.cpp
    ../../flasher/elf.cpp
    ../../flasher/flm.cpp
    ../../flasher/hex.cpp
)

target_include_directories(rts_link_parser_tests PRIVATE
    ../../flasher
    ../../dap
)

target_compile_definitions(rts_link_parser_tests PRIVATE
    RTS_LINK_TEST_DATA_DIR="${CMAKE_CURRENT_LIST_DIR}/.."
)

target_link_libraries(rts_link_parser_tests PRIVATE unity)

if(MSVC)
    target_compile_options(rts_link_parser_tests PRIVATE /W4)
else()
    target_compile_options(rts_link_parser_tests PRIVATE -Wall -Wextra -Werror)
endif()

enable_testing()
add_test(NAME swd_host COMMAND swd_host_tests)
add_test(NAME rts_link_parsers COMMAND rts_link_parser_tests)
