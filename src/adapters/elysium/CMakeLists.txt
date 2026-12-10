# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(aeolus_elysium INTERFACE)
add_library(aeolus::elysium ALIAS aeolus_elysium)

target_link_libraries(aeolus_elysium INTERFACE aeolus::core)

target_include_directories(aeolus_elysium
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

set_target_properties(aeolus_elysium PROPERTIES
    EXPORT_NAME elysium
)

install(TARGETS aeolus_elysium
    EXPORT aeolusTargets
)

install(DIRECTORY include/aeolus
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

if(AEOLUS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
