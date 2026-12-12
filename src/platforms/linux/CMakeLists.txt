# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

include(CheckCXXSourceCompiles)
include(CMakePushCheckState)

add_library(aeolus_linux STATIC
    linux_epoll.cpp
)
add_library(aeolus::linux ALIAS aeolus_linux)

target_link_libraries(aeolus_linux PUBLIC aeolus::core)

# Detect whether the target toolchain requires libatomic for 64-bit std::atomic operations
# used by epoll_reactor (e.g., ARM32 / armv7l) and propagate it transitively on aeolus::linux.
set(_aeolus_linux_atomic64_probe "
#include <atomic>
#include <cstdint>
int main()
{
    std::atomic<std::uint64_t> counter{0U};
    counter.store(1U, std::memory_order_release);
    counter.fetch_add(1U, std::memory_order_relaxed);
    return static_cast<int>(counter.load(std::memory_order_acquire) != 2U);
}
")

cmake_push_check_state(RESET)
set(CMAKE_REQUIRED_FLAGS "-std=c++20")
check_cxx_source_compiles("${_aeolus_linux_atomic64_probe}" AEOLUS_LINUX_HAS_BUILTIN_ATOMIC64)
if(NOT AEOLUS_LINUX_HAS_BUILTIN_ATOMIC64)
    set(CMAKE_REQUIRED_LIBRARIES atomic)
    check_cxx_source_compiles("${_aeolus_linux_atomic64_probe}" AEOLUS_LINUX_NEEDS_LIBATOMIC)
    if(AEOLUS_LINUX_NEEDS_LIBATOMIC)
        target_link_libraries(aeolus_linux PUBLIC atomic)
    else()
        cmake_pop_check_state()
        message(FATAL_ERROR
            "aeolus::linux requires 64-bit std::atomic support, but neither builtin atomics "
            "nor linking with 'atomic' succeeded."
        )
    endif()
endif()
cmake_pop_check_state()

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
