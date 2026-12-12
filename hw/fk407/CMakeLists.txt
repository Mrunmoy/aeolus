# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

cmake_minimum_required(VERSION 3.20)
project(aeolus_fk407_hw LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Reuse production Aeolus core, C API, and baremetal adapter directly from repository root.
set(AEOLUS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(AEOLUS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(AEOLUS_BUILD_HOSTED OFF CACHE BOOL "" FORCE)
set(AEOLUS_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(AEOLUS_BUILD_BAREMETAL ON CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.." "${CMAKE_CURRENT_BINARY_DIR}/aeolus_root")

add_library(fk407_bsp STATIC
    common/stm32f407_startup.s
    common/stm32f407_bsp.cpp
)
target_include_directories(fk407_bsp PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/common")
target_compile_options(fk407_bsp PRIVATE
    -Wall -Wextra -Wpedantic -Werror
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics>
)

function(fk407_configure_elf target_name)
    target_link_libraries(${target_name} PRIVATE fk407_bsp aeolus::core aeolus::c_api aeolus::baremetal)
    target_compile_options(${target_name} PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror
        -ffunction-sections -fdata-sections
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit>
    )
    target_link_options(${target_name} PRIVATE
        "-T${CMAKE_CURRENT_SOURCE_DIR}/common/stm32f407_linker.ld"
        -nostartfiles
        -Wl,--gc-sections
        -Wl,--undefined=g_pfnVectors
        --specs=nano.specs
    )
endfunction()

# 1. Bare-metal physical qualification & hardware benchmarks
add_executable(aeolus_fk407_baremetal_qual.elf
    baremetal_qual/main.cpp
)
fk407_configure_elf(aeolus_fk407_baremetal_qual.elf)

# 2. Eight-hour physical endurance firmware (plus 10s pre-flight smoke target)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/endurance/main.cpp")
    add_executable(aeolus_fk407_endurance.elf
        endurance/main.cpp
    )
    fk407_configure_elf(aeolus_fk407_endurance.elf)

    add_executable(aeolus_fk407_endurance_smoke10s.elf
        endurance/main.cpp
    )
    target_compile_definitions(aeolus_fk407_endurance_smoke10s.elf PRIVATE
        FK407_ENDURANCE_SECONDS=10ULL
        FK407_CHECKPOINT_INTERVAL_S=5ULL
    )
    fk407_configure_elf(aeolus_fk407_endurance_smoke10s.elf)
endif()

# 3. Physical FreeRTOS qualification (when AEOLUS_FREERTOS_KERNEL_DIR is supplied)
if(DEFINED AEOLUS_FREERTOS_KERNEL_DIR AND EXISTS "${AEOLUS_FREERTOS_KERNEL_DIR}/tasks.c"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/freertos_qual/main.cpp")
    add_subdirectory(freertos_qual)
endif()

# 4. Physical ThreadX qualification (when AEOLUS_THREADX_DIR is supplied)
if(DEFINED AEOLUS_THREADX_DIR AND EXISTS "${AEOLUS_THREADX_DIR}/common/inc/tx_api.h"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/threadx_qual/main.cpp")
    add_subdirectory(threadx_qual)
endif()
