cmake_minimum_required(VERSION 3.13)

# Requires PICO_SDK_PATH to point at a pico-sdk checkout.
if (NOT DEFINED ENV{PICO_SDK_PATH})
    message(FATAL_ERROR "Set PICO_SDK_PATH to your pico-sdk checkout")
endif()
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(cart_reader C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

add_executable(cart_reader
    main.c
    cart_bus.c
    crc32.c
)

pico_generate_pio_header(cart_reader ${CMAKE_CURRENT_LIST_DIR}/cart_bus.pio)

target_link_libraries(cart_reader pico_stdlib hardware_pio hardware_clocks)

# Binary frames go over USB CDC; never translate LF to CRLF, never use UART.
pico_enable_stdio_usb(cart_reader 1)
pico_enable_stdio_uart(cart_reader 0)
target_compile_definitions(cart_reader PRIVATE PICO_STDIO_DEFAULT_CRLF=0)

pico_add_extra_outputs(cart_reader)
