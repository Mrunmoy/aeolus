# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy Samal

add_library(freertos_cm4f STATIC
    "${AEOLUS_FREERTOS_KERNEL_DIR}/tasks.c"
    "${AEOLUS_FREERTOS_KERNEL_DIR}/list.c"
    "${AEOLUS_FREERTOS_KERNEL_DIR}/queue.c"
    "${AEOLUS_FREERTOS_KERNEL_DIR}/portable/GCC/ARM_CM4F/port.c"
)
target_include_directories(freertos_cm4f PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${AEOLUS_FREERTOS_KERNEL_DIR}/include"
    "${AEOLUS_FREERTOS_KERNEL_DIR}/portable/GCC/ARM_CM4F"
)
target_compile_options(freertos_cm4f PRIVATE
    -O2 -ffunction-sections -fdata-sections -Wno-unused-parameter
)

add_executable(aeolus_fk407_freertos_qual.elf
    main.cpp
)
target_include_directories(aeolus_fk407_freertos_qual.elf PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/adapters/freertos/include"
)
target_link_libraries(aeolus_fk407_freertos_qual.elf PRIVATE
    freertos_cm4f
    fk407_bsp
    aeolus::core
    aeolus::c_api
)
target_compile_options(aeolus_fk407_freertos_qual.elf PRIVATE
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror
    -ffunction-sections -fdata-sections
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit>
)
target_link_options(aeolus_fk407_freertos_qual.elf PRIVATE
    "-T${CMAKE_CURRENT_SOURCE_DIR}/../common/stm32f407_linker.ld"
    -nostartfiles
    -Wl,--gc-sections
    -Wl,--undefined=g_pfnVectors
    --specs=nano.specs
)
