# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(aeolus_threadx INTERFACE)
add_library(aeolus::threadx ALIAS aeolus_threadx)

target_link_libraries(aeolus_threadx INTERFACE aeolus::core)

target_include_directories(aeolus_threadx
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

if(TARGET threadx)
    target_link_libraries(aeolus_threadx INTERFACE threadx)
endif()

set_target_properties(aeolus_threadx PROPERTIES
    EXPORT_NAME threadx
)

install(TARGETS aeolus_threadx
    EXPORT aeolusTargets
)

install(DIRECTORY include/aeolus
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

if(AEOLUS_BUILD_TESTS AND DEFINED AEOLUS_THREADX_DIR AND EXISTS "${AEOLUS_THREADX_DIR}/common/inc/tx_api.h")
    add_subdirectory(tests)
endif()
