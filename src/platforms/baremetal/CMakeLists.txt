# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(aeolus_baremetal INTERFACE)
add_library(aeolus::baremetal ALIAS aeolus_baremetal)

target_link_libraries(aeolus_baremetal INTERFACE aeolus::core)

target_include_directories(aeolus_baremetal
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

set_target_properties(aeolus_baremetal PROPERTIES
    EXPORT_NAME baremetal
)

install(TARGETS aeolus_baremetal
    EXPORT aeolusTargets
)

install(DIRECTORY include/aeolus
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
