# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(aeolus_hosted STATIC
    hosted.cpp
)
add_library(aeolus::hosted ALIAS aeolus_hosted)

target_link_libraries(aeolus_hosted PUBLIC aeolus::core)

target_include_directories(aeolus_hosted
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(aeolus_hosted PUBLIC cxx_std_20)
aeolus_apply_common_warnings(aeolus_hosted)
aeolus_apply_sanitizers(aeolus_hosted)

set_target_properties(aeolus_hosted PROPERTIES
    EXPORT_NAME hosted
)

install(TARGETS aeolus_hosted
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
