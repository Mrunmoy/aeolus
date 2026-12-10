# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

include_guard(GLOBAL)

function(aeolus_apply_common_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4)
        if(AEOLUS_WERROR)
            target_compile_options(${target_name} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target_name} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wsign-conversion
            -Wshadow
            -Wdouble-promotion
            -Wformat=2
            -ffunction-sections
            -fdata-sections
        )
        if(AEOLUS_WERROR)
            target_compile_options(${target_name} PRIVATE -Werror)
        endif()
    endif()
endfunction()

function(aeolus_apply_freestanding_flags target_name)
    aeolus_apply_common_warnings(${target_name})
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /GR- /EHs-c-)
    else()
        target_compile_options(${target_name} PRIVATE
            -fno-exceptions
            -fno-rtti
            -fno-unwind-tables
            -fno-asynchronous-unwind-tables
        )
        if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_NAME STREQUAL "Generic")
            target_compile_options(${target_name} PRIVATE -fno-threadsafe-statics)
        endif()
    endif()
endfunction()

function(aeolus_apply_sanitizers target_name)
    if(AEOLUS_ENABLE_ASAN_UBSAN AND AEOLUS_ENABLE_TSAN)
        message(FATAL_ERROR "AEOLUS_ENABLE_ASAN_UBSAN and AEOLUS_ENABLE_TSAN are mutually exclusive.")
    endif()

    if(AEOLUS_ENABLE_ASAN_UBSAN)
        target_compile_options(${target_name} PRIVATE
            -fsanitize=address,undefined
            -fno-sanitize=vptr
            -fno-omit-frame-pointer
        )
        target_link_options(${target_name} PRIVATE
            -fsanitize=address,undefined
            -fno-sanitize=vptr
        )
    elseif(AEOLUS_ENABLE_TSAN)
        target_compile_options(${target_name} PRIVATE
            -fsanitize=thread
            -fno-omit-frame-pointer
        )
        target_link_options(${target_name} PRIVATE
            -fsanitize=thread
        )
    endif()
endfunction()
