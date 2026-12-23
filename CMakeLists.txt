cmake_minimum_required(VERSION 3.16)
project(CSSTV LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

file(GLOB_RECURSE CSSTV_SOURCES
    src/*.cpp
)

# Conditionally exclude TX/RX sources if not enabled
if(NOT CSSTV_ENABLE_TXRX)
    list(FILTER CSSTV_SOURCES EXCLUDE REGEX ".*txrx.*\\.cpp$")
endif()

# Platform TX/RX drivers live in src/txrx/ and are picked up by the
# src/*.cpp glob above; they self-guard on the target architecture.

add_library(csstv_lib ${CSSTV_SOURCES})

target_include_directories(csstv_lib PUBLIC
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src/internal
    ${CMAKE_SOURCE_DIR}/src/modes
    ${CMAKE_SOURCE_DIR}/tests
)

# Add TX/RX definitions if enabled
if(CSSTV_ENABLE_TXRX)
    target_compile_definitions(csstv_lib PUBLIC CSSTV_ENABLE_TXRX=1)
endif()

# Linux ALSA audio driver (Raspberry Pi OS, x86-64 embedded Linux, ...)
option(CSSTV_ENABLE_ALSA "Enable Linux ALSA audio driver" ON)
if(CSSTV_ENABLE_ALSA AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CSSTV_ENABLE_TXRX)
    target_compile_definitions(csstv_lib PUBLIC CSSTV_ENABLE_ALSA=1)
    target_link_libraries(csstv_lib PUBLIC asound)
endif()

# All PD and Robot modes are exercised by the test suite (encode + decode).
target_compile_definitions(csstv_lib PUBLIC
    CSSTV_ENCODER_MODE_PD50=1
    CSSTV_ENCODER_MODE_PD90=1
    CSSTV_ENCODER_MODE_PD120=1
    CSSTV_ENCODER_MODE_PD160=1
    CSSTV_ENCODER_MODE_PD180=1
    CSSTV_ENCODER_MODE_PD240=1
    CSSTV_ENCODER_MODE_PD290=1
    CSSTV_DECODER_MODE_PD50=1
    CSSTV_DECODER_MODE_PD90=1
    CSSTV_DECODER_MODE_PD120=1
    CSSTV_DECODER_MODE_PD160=1
    CSSTV_DECODER_MODE_PD180=1
    CSSTV_DECODER_MODE_PD240=1
    CSSTV_DECODER_MODE_PD290=1
    CSSTV_ENCODER_MODE_ROBOT_BW8=1
    CSSTV_ENCODER_MODE_ROBOT_BW12=1
    CSSTV_ENCODER_MODE_ROBOT_BW24=1
    CSSTV_ENCODER_MODE_ROBOT_BW36=1
    CSSTV_ENCODER_MODE_ROBOT_C12=1
    CSSTV_ENCODER_MODE_ROBOT_C24=1
    CSSTV_ENCODER_MODE_ROBOT_C36=1
    CSSTV_ENCODER_MODE_ROBOT_C72=1
    CSSTV_DECODER_MODE_ROBOT_BW8=1
    CSSTV_DECODER_MODE_ROBOT_BW12=1
    CSSTV_DECODER_MODE_ROBOT_BW24=1
    CSSTV_DECODER_MODE_ROBOT_BW36=1
    CSSTV_DECODER_MODE_ROBOT_C12=1
    CSSTV_DECODER_MODE_ROBOT_C24=1
    CSSTV_DECODER_MODE_ROBOT_C36=1
    CSSTV_DECODER_MODE_ROBOT_C72=1
    CSSTV_ENABLE_ENCODER=1
    CSSTV_ENABLE_DECODER=1
)

enable_testing()
add_subdirectory(tests)
