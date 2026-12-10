# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

set(FREERTOS_PORT_DIR "${AEOLUS_FREERTOS_KERNEL_DIR}/portable/ThirdParty/GCC/Posix")

add_library(aeolus_freertos_posix_kernel STATIC
    "${AEOLUS_FREERTOS_KERNEL_DIR}/tasks.c"
    "${AEOLUS_FREERTOS_KERNEL_DIR}/list.c"
    "${AEOLUS_FREERTOS_KERNEL_DIR}/queue.c"
    "${AEOLUS_FREERTOS_KERNEL_DIR}/portable/MemMang/heap_3.c"
    "${FREERTOS_PORT_DIR}/port.c"
    "${FREERTOS_PORT_DIR}/utils/wait_for_event.c"
)

target_include_directories(aeolus_freertos_posix_kernel
    SYSTEM PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${AEOLUS_FREERTOS_KERNEL_DIR}/include"
        "${FREERTOS_PORT_DIR}"
        "${FREERTOS_PORT_DIR}/utils"
)

target_compile_definitions(aeolus_freertos_posix_kernel PRIVATE _GNU_SOURCE)

find_package(Threads REQUIRED)
target_link_libraries(aeolus_freertos_posix_kernel PUBLIC Threads::Threads)

add_executable(aeolus_freertos_integration_test
    freertos_integration_test.cpp
)

target_link_libraries(aeolus_freertos_integration_test
    PRIVATE
        aeolus::freertos
        aeolus_freertos_posix_kernel
)

aeolus_apply_common_warnings(aeolus_freertos_integration_test)
aeolus_apply_sanitizers(aeolus_freertos_integration_test)

add_test(NAME aeolus_freertos_integration_test COMMAND aeolus_freertos_integration_test)
set_tests_properties(aeolus_freertos_integration_test PROPERTIES TIMEOUT 30)
