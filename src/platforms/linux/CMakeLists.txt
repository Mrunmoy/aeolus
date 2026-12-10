# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(aeolus_linux STATIC
    linux_epoll.cpp
)
add_library(aeolus::linux ALIAS aeolus_linux)

target_link_libraries(aeolus_linux PUBLIC aeolus::core)

target_include_directories(aeolus_linux
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(aeolus_linux PUBLIC cxx_std_20)
aeolus_apply_common_warnings(aeolus_linux)
aeolus_apply_sanitizers(aeolus_linux)

set_target_properties(aeolus_linux PROPERTIES
    EXPORT_NAME linux
)

install(TARGETS aeolus_linux
    EXPORT aeolusTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

install(DIRECTORY include/aeolus
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

if(AEOLUS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
