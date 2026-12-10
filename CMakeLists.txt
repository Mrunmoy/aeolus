# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

cmake_minimum_required(VERSION 3.20)

project(aeolus
    VERSION 0.1.0
    DESCRIPTION "Aeolus — Portable Event Execution Engine"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(cmake/aeolus.cmake)

option(AEOLUS_WERROR "Treat compiler warnings as errors" ON)
option(AEOLUS_ENABLE_ASAN_UBSAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(AEOLUS_ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(AEOLUS_BUILD_TESTS "Build unit and integration tests" ON)
option(AEOLUS_BUILD_EXAMPLES "Build example programs" ON)
option(AEOLUS_BUILD_BENCHMARKS "Build benchmark executables" OFF)
option(AEOLUS_BUILD_HOSTED "Build hosted platform adapters (Linux/macOS/Windows/portable)" ON)
option(AEOLUS_BUILD_BAREMETAL "Build bare-metal platform adapters" ON)
option(AEOLUS_BUILD_FREERTOS "Build FreeRTOS adapter" OFF)
option(AEOLUS_BUILD_THREADX "Build ThreadX adapter" OFF)
option(AEOLUS_BUILD_ELYSIUM "Build Elysium integration boundary contract" ON)
option(AEOLUS_BUILD_QEMU_FIRMWARE "Build bare-metal Cortex-M QEMU firmware" OFF)

if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_NAME STREQUAL "Generic")
    set(AEOLUS_BUILD_HOSTED OFF CACHE BOOL "" FORCE)
    set(AEOLUS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(AEOLUS_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
endif()

if(AEOLUS_BUILD_TESTS)
    enable_testing()
    find_package(GTest QUIET)
    if(NOT GTest_FOUND)
        include(FetchContent)
        FetchContent_Declare(
            googletest
            GIT_REPOSITORY https://github.com/google/googletest.git
            GIT_TAG v1.14.0
            GIT_SHALLOW TRUE
        )
        set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
        set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(googletest)
    endif()
endif()

add_subdirectory(src/core)
add_subdirectory(src/c_api)

if(AEOLUS_BUILD_BAREMETAL AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/baremetal/CMakeLists.txt")
    add_subdirectory(src/platforms/baremetal)
endif()

if(AEOLUS_BUILD_HOSTED)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/hosted/CMakeLists.txt")
        add_subdirectory(src/platforms/hosted)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/linux/CMakeLists.txt")
        add_subdirectory(src/platforms/linux)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/macos/CMakeLists.txt")
        add_subdirectory(src/platforms/macos)
    elseif(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/windows/CMakeLists.txt")
        add_subdirectory(src/platforms/windows)
    endif()
endif()

if(AEOLUS_BUILD_ELYSIUM AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/adapters/elysium/CMakeLists.txt")
    add_subdirectory(src/adapters/elysium)
endif()

if(AEOLUS_BUILD_FREERTOS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/adapters/freertos/CMakeLists.txt")
    add_subdirectory(src/adapters/freertos)
endif()

if(AEOLUS_BUILD_THREADX AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/adapters/threadx/CMakeLists.txt")
    add_subdirectory(src/adapters/threadx)
endif()

if(AEOLUS_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/symbol_audit/CMakeLists.txt")
    add_subdirectory(tests/symbol_audit)
endif()

if(AEOLUS_BUILD_EXAMPLES AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/CMakeLists.txt")
    add_subdirectory(examples)
endif()

if(AEOLUS_BUILD_QEMU_FIRMWARE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/baremetal_qemu_cortex_m/CMakeLists.txt")
    add_subdirectory(examples/baremetal_qemu_cortex_m)
endif()

if(AEOLUS_BUILD_BENCHMARKS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/CMakeLists.txt")
    add_subdirectory(benchmarks)
endif()

# Install CMake package configuration
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/aeolusConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/aeolusConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/aeolus"
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/aeolusConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(EXPORT aeolusTargets
    FILE aeolusTargets.cmake
    NAMESPACE aeolus::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/aeolus"
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/aeolusConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/aeolusConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/aeolus"
)
