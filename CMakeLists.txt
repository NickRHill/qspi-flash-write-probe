cmake_minimum_required(VERSION 3.13)
include(pico_sdk_import.cmake)
project(qspi_flash_write_probe C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

add_executable(qspi_flash_write_probe src/qspi_flash_write_probe.c)
target_compile_options(qspi_flash_write_probe PRIVATE -Wall -Wextra)
target_link_libraries(qspi_flash_write_probe pico_stdlib)
pico_set_binary_type(qspi_flash_write_probe no_flash)   # run from RAM; nothing is installed in flash
pico_enable_stdio_usb(qspi_flash_write_probe 1)
pico_enable_stdio_uart(qspi_flash_write_probe 0)
pico_add_extra_outputs(qspi_flash_write_probe)
