# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.2.0)
set(toolchainVersion 14_2_Rel1)
set(picotoolVersion 2.2.0-a4)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# RP2350B platform and board — must be set before pico_sdk_import so the SDK
# selects the correct toolchain (Cortex-M33) and platform libraries.
# PICO_PLATFORM is not derived from the board header; without this explicit
# setting a clean cmake cache defaults to rp2040, compiling for the wrong chip.
set(PICO_PLATFORM rp2350 CACHE STRING "PICO platform" FORCE)
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards CACHE STRING "Board header dirs" FORCE)
set(PICO_BOARD microlab_rp2350b CACHE STRING "Board type" FORCE)
set(PICO_COPY_TO_RAM 1)

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

# Project
project(picoNetboot3_t1s C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

# Arduino_10BASE_T1S / TC6 library sources
# lwip_sys_now.cpp is intentionally excluded: pico_lwip_nosys provides sys_now()
set(TC6_LIB_SOURCES
    Arduino_10BASE_T1S/src/MacAddress.cpp
    Arduino_10BASE_T1S/src/T1SMacSettings.cpp
    Arduino_10BASE_T1S/src/T1SPlcaSettings.cpp
    Arduino_10BASE_T1S/src/microchip/TC6_Io.cpp
    Arduino_10BASE_T1S/src/microchip/TC6_Arduino_10BASE_T1S.cpp
    Arduino_10BASE_T1S/src/Arduino_10BASE_T1S_UDP.cpp
    Arduino_10BASE_T1S/src/microchip/lib/libtc6/src/tc6.cpp
    Arduino_10BASE_T1S/src/microchip/lib/libtc6/src/tc6-regs.cpp
)

# Application sources
add_executable(${CMAKE_PROJECT_NAME}
    src/main.cpp
    src/init.cpp
    src/lan.cpp
    src/fram_i2c.cpp
    src/picoNetboot3.cpp
    src/selftest.cpp
    src/board.cpp
    src/psram.cpp
    src/netcfg.cpp
    src/heartbeat.cpp
    src/unit_id.cpp
    ${TC6_LIB_SOURCES}
)

# Include directories
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    src
    arduino_shim                                                    # SPI.h, Arduino.h, Print.h, Printable.h
    Arduino_10BASE_T1S/src                                          # Arduino_10BASE_T1S.h, MacAddress.h, etc.
    Arduino_10BASE_T1S/src/microchip                                # TC6_Io.h, TC6_Arduino_10BASE_T1S.h
    Arduino_10BASE_T1S/src/microchip/lib/libtc6/inc                 # tc6.h, tc6-regs.h
    Arduino_10BASE_T1S/src/microchip/lib/libtc6/src                 # tc6-queue.h
    Arduino_10BASE_T1S/src/microchip/lib/libtc6/cfg-example         # tc6-conf.h
    ${CMAKE_CURRENT_LIST_DIR}                                        # lwipopts.h
)

# Preprocessor definitions
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    ARDUINO_ARCH_RP2350                 # enables RP2350 path in Arduino_10BASE_T1S.h and MacAddress.cpp
    PICO_DEFAULT_UART=0
    PICO_DEFAULT_UART_TX_PIN=0
    PICO_DEFAULT_UART_RX_PIN=1
    PICO_DEFAULT_UART_BAUD_RATE=115200
)

# SDK libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    pico_stdlib
    hardware_flash
    hardware_spi
    hardware_i2c
    hardware_uart
    hardware_pwm
    hardware_clocks
    hardware_sync
    pico_unique_id
    pico_lwip
    pico_lwip_nosys     # provides sys_now(); do NOT also compile lwip_sys_now.cpp
)

# Route printf to UART0 (pins 0/1 at 115200)
pico_enable_stdio_uart(${CMAKE_PROJECT_NAME} 1)
pico_enable_stdio_usb(${CMAKE_PROJECT_NAME} 0)

# Create map/hex/uf2 output files
pico_add_extra_outputs(${CMAKE_PROJECT_NAME})

# Explicit raw binary (pico_add_extra_outputs already includes .bin in recent
# pico-sdk versions; this ensures it is always generated regardless of SDK version)
add_custom_command(TARGET ${CMAKE_PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -Obinary
        $<TARGET_FILE:${CMAKE_PROJECT_NAME}>
        ${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_PROJECT_NAME}.bin
    COMMENT "Generating ${CMAKE_PROJECT_NAME}.bin"
    VERBATIM
)

# Copy the two deliverable files to a top-level output/ directory after every
# successful build so they are easy to find without digging into the build tree.
#   output/picoNetboot3_t1s.bin  — used by picoNetboot.py for network self-update
#   output/picoNetboot3_t1s.uf2  — used for first-time USB flashing via BOOTSEL
add_custom_command(TARGET ${CMAKE_PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_SOURCE_DIR}/output
    COMMAND ${CMAKE_COMMAND} -E copy
        ${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_PROJECT_NAME}.bin
        ${CMAKE_SOURCE_DIR}/output/${CMAKE_PROJECT_NAME}.bin
    COMMAND ${CMAKE_COMMAND} -E copy
        ${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_PROJECT_NAME}.uf2
        ${CMAKE_SOURCE_DIR}/output/${CMAKE_PROJECT_NAME}.uf2
    COMMENT "Copying .bin and .uf2 to output/"
    VERBATIM
)

# Print memory usage at link time
set_property(TARGET ${CMAKE_PROJECT_NAME} APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--print-memory-usage")
