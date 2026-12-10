# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(aeolus_windows STATIC
    win32_iocp.cpp
)
add_library(aeolus::windows ALIAS aeolus_windows)

target_link_libraries(aeolus_windows PUBLIC aeolus::core)

target_include_directories(aeolus_windows
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(aeolus_windows PUBLIC cxx_std_20)
aeolus_apply_common_warnings(aeolus_windows)
aeolus_apply_sanitizers(aeolus_windows)

set_target_properties(aeolus_windows PROPERTIES
    EXPORT_NAME windows
)

install(TARGETS aeolus_windows
    EXPORT aeolusTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

install(DIRECTORY include/aeolus
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
