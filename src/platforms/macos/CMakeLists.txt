# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(aeolus_macos STATIC
    macos_kqueue.cpp
)
add_library(aeolus::macos ALIAS aeolus_macos)

target_link_libraries(aeolus_macos PUBLIC aeolus::core)

target_include_directories(aeolus_macos
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(aeolus_macos PUBLIC cxx_std_20)
aeolus_apply_common_warnings(aeolus_macos)
aeolus_apply_sanitizers(aeolus_macos)

set_target_properties(aeolus_macos PROPERTIES
    EXPORT_NAME macos
)

install(TARGETS aeolus_macos
    EXPORT aeolusTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

install(DIRECTORY include/aeolus
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
