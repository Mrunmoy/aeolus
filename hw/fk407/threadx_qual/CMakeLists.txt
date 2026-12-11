# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

file(GLOB TX_COMMON_SRCS "${AEOLUS_THREADX_DIR}/common/src/*.c")
file(GLOB TX_PORT_ASM_SRCS "${AEOLUS_THREADX_DIR}/ports/cortex_m4/gnu/src/*.S")
list(FILTER TX_PORT_ASM_SRCS EXCLUDE REGEX "tx_misra\\.S$")

add_library(threadx_cm4 STATIC
    ${TX_COMMON_SRCS}
    ${TX_PORT_ASM_SRCS}
)
target_include_directories(threadx_cm4 PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${AEOLUS_THREADX_DIR}/common/inc"
    "${AEOLUS_THREADX_DIR}/ports/cortex_m4/gnu/inc"
)
target_compile_definitions(threadx_cm4 PUBLIC
    TX_INCLUDE_USER_DEFINE_FILE
)
target_compile_options(threadx_cm4 PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-O2 -ffunction-sections -fdata-sections -Wno-unused-parameter>
    $<$<COMPILE_LANGUAGE:ASM>:-x assembler-with-cpp>
)

add_executable(aeolus_fk407_threadx_qual.elf
    main.cpp
)
target_include_directories(aeolus_fk407_threadx_qual.elf PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/adapters/threadx/include"
)
target_link_libraries(aeolus_fk407_threadx_qual.elf PRIVATE
    threadx_cm4
    fk407_bsp
    aeolus::core
    aeolus::c_api
)
target_compile_options(aeolus_fk407_threadx_qual.elf PRIVATE
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror
    -ffunction-sections -fdata-sections
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit>
)
target_link_options(aeolus_fk407_threadx_qual.elf PRIVATE
    "-T${CMAKE_CURRENT_SOURCE_DIR}/../common/stm32f407_linker.ld"
    -nostartfiles
    -Wl,--gc-sections
    -Wl,--undefined=g_pfnVectors
    --specs=nano.specs
)
