# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

cmake_minimum_required(VERSION 3.20)
project(aeolus_baremetal_qemu_cortex_m LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(aeolus_qemu_cortex_m.elf
    startup.c
    main.cpp
)

target_link_libraries(aeolus_qemu_cortex_m.elf
    PRIVATE
        aeolus::core
        aeolus::baremetal
)

target_compile_options(aeolus_qemu_cortex_m.elf PRIVATE
    -Wall -Wextra -Wpedantic -Werror
    -ffunction-sections -fdata-sections
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics>
)

target_link_options(aeolus_qemu_cortex_m.elf PRIVATE
    "-T${CMAKE_CURRENT_SOURCE_DIR}/linker.ld"
    -nostartfiles
)
