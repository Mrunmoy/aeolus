# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(aeolus_c_api STATIC
    c_api.cpp
)
add_library(aeolus::c_api ALIAS aeolus_c_api)

target_link_libraries(aeolus_c_api PUBLIC aeolus::core)

target_include_directories(aeolus_c_api
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(aeolus_c_api PUBLIC cxx_std_20)
aeolus_apply_freestanding_flags(aeolus_c_api)
aeolus_apply_sanitizers(aeolus_c_api)

set_target_properties(aeolus_c_api PROPERTIES
    EXPORT_NAME c_api
)

install(TARGETS aeolus_c_api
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
