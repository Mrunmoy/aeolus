# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(aeolus_freertos INTERFACE)
add_library(aeolus::freertos ALIAS aeolus_freertos)

target_link_libraries(aeolus_freertos INTERFACE aeolus::core)

target_include_directories(aeolus_freertos
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

if(TARGET freertos_kernel)
    target_link_libraries(aeolus_freertos INTERFACE freertos_kernel)
endif()

set_target_properties(aeolus_freertos PROPERTIES
    EXPORT_NAME freertos
)

install(TARGETS aeolus_freertos
    EXPORT aeolusTargets
)

install(DIRECTORY include/aeolus
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

if(AEOLUS_BUILD_TESTS AND DEFINED AEOLUS_FREERTOS_KERNEL_DIR AND EXISTS "${AEOLUS_FREERTOS_KERNEL_DIR}/tasks.c")
    add_subdirectory(tests)
endif()
