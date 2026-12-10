# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

cmake_minimum_required(VERSION 3.20)

project(aeolus_consume_package
    VERSION 0.1.0
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(aeolus REQUIRED CONFIG)

add_executable(aeolus_consume_package
    main.cpp
)

target_link_libraries(aeolus_consume_package
    PRIVATE
        aeolus::core
        aeolus::c_api
)

if(MSVC)
    target_compile_options(aeolus_consume_package PRIVATE /W4 /WX)
else()
    target_compile_options(aeolus_consume_package PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wsign-conversion
        -Wshadow
        -Werror
    )
endif()
