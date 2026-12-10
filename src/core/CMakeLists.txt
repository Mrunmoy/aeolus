# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(aeolus_core STATIC
    executor.cpp
)
add_library(aeolus::core ALIAS aeolus_core)

target_include_directories(aeolus_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(aeolus_core PUBLIC cxx_std_20)
aeolus_apply_freestanding_flags(aeolus_core)
aeolus_apply_sanitizers(aeolus_core)

set_target_properties(aeolus_core PROPERTIES
    EXPORT_NAME core
)

install(TARGETS aeolus_core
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
