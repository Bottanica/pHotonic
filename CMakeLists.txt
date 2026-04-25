cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico_w CACHE STRING "Board type")

# Pull in Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(pHotonic C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# Initialize the Raspberry Pi Pico SDK
pico_sdk_init()

add_executable(pHotonic
    src/main.cpp
    src/sensor/sensor.cpp
    src/display/display.cpp
    src/motor/motor.cpp
    src/webserver/webserver.cpp
    src/storage/storage.cpp
)

target_include_directories(pHotonic PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src
    ${CMAKE_CURRENT_LIST_DIR}/include
)

target_link_libraries(pHotonic
    pico_stdlib
    pico_cyw43_arch_lwip_threadsafe_background
    hardware_i2c
    hardware_spi
    hardware_gpio
    hardware_timer
)

# Enable USB output, disable UART output
pico_enable_stdio_usb(pHotonic 1)
pico_enable_stdio_uart(pHotonic 0)

# Create map/bin/hex/uf2 files
pico_add_extra_outputs(pHotonic)
