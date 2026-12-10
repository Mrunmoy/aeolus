# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(aeolus_header_probe OBJECT
    header_probe.cpp
)
target_link_libraries(aeolus_header_probe PRIVATE aeolus::core aeolus::c_api)
aeolus_apply_freestanding_flags(aeolus_header_probe)

find_package(Python3 REQUIRED COMPONENTS Interpreter)

if(CMAKE_NM AND NOT AEOLUS_ENABLE_ASAN_UBSAN AND NOT AEOLUS_ENABLE_TSAN)
    add_test(
        NAME aeolus_symbol_audit
        COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_SOURCE_DIR}/tools/check_no_alloc.py"
            --nm "${CMAKE_NM}"
            $<TARGET_FILE:aeolus_core>
            $<TARGET_FILE:aeolus_c_api>
            $<TARGET_OBJECTS:aeolus_header_probe>
    )
endif()
