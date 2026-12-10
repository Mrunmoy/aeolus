# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

set(TX_LINUX_PORT_DIR "${AEOLUS_THREADX_DIR}/ports/linux/gnu")
file(GLOB TX_COMMON_SRCS "${AEOLUS_THREADX_DIR}/common/src/*.c")
file(GLOB TX_PORT_SRCS "${TX_LINUX_PORT_DIR}/src/*.c")

add_library(aeolus_threadx_linux_kernel STATIC
    ${TX_COMMON_SRCS}
    ${TX_PORT_SRCS}
)

target_include_directories(aeolus_threadx_linux_kernel
    SYSTEM PUBLIC
        "${AEOLUS_THREADX_DIR}/common/inc"
        "${TX_LINUX_PORT_DIR}/inc"
)

target_compile_definitions(aeolus_threadx_linux_kernel PRIVATE _GNU_SOURCE)

find_package(Threads REQUIRED)
target_link_libraries(aeolus_threadx_linux_kernel PUBLIC Threads::Threads)

add_executable(aeolus_threadx_integration_test
    threadx_integration_test.cpp
)

target_link_libraries(aeolus_threadx_integration_test
    PRIVATE
        aeolus::threadx
        aeolus_threadx_linux_kernel
)

aeolus_apply_common_warnings(aeolus_threadx_integration_test)
aeolus_apply_sanitizers(aeolus_threadx_integration_test)

add_test(NAME aeolus_threadx_integration_test COMMAND aeolus_threadx_integration_test)
set_tests_properties(aeolus_threadx_integration_test PROPERTIES TIMEOUT 30)
