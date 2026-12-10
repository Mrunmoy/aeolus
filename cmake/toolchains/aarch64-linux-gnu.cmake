# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

find_program(AARCH64_GCC_EXECUTABLE
    NAMES aarch64-unknown-linux-gnu-gcc aarch64-linux-gnu-gcc
    REQUIRED
)
find_program(AARCH64_GXX_EXECUTABLE
    NAMES aarch64-unknown-linux-gnu-g++ aarch64-linux-gnu-g++
    REQUIRED
)

set(CMAKE_C_COMPILER "${AARCH64_GCC_EXECUTABLE}")
set(CMAKE_CXX_COMPILER "${AARCH64_GXX_EXECUTABLE}")

execute_process(
    COMMAND "${AARCH64_GXX_EXECUTABLE}" -print-sysroot
    OUTPUT_VARIABLE AARCH64_SYSROOT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)

find_program(QEMU_AARCH64_EXECUTABLE NAMES qemu-aarch64 qemu-aarch64-static)
if(QEMU_AARCH64_EXECUTABLE)
    if(AARCH64_SYSROOT AND EXISTS "${AARCH64_SYSROOT}/lib")
        set(CMAKE_CROSSCOMPILING_EMULATOR "${QEMU_AARCH64_EXECUTABLE};-L;${AARCH64_SYSROOT}")
    else()
        execute_process(
            COMMAND "${AARCH64_GXX_EXECUTABLE}" -print-file-name=libc.so.6
            OUTPUT_VARIABLE AARCH64_LIBC
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(AARCH64_LIBC AND EXISTS "${AARCH64_LIBC}")
            get_filename_component(AARCH64_LIBDIR "${AARCH64_LIBC}" DIRECTORY)
            get_filename_component(AARCH64_ROOT "${AARCH64_LIBDIR}" DIRECTORY)
            set(CMAKE_CROSSCOMPILING_EMULATOR "${QEMU_AARCH64_EXECUTABLE};-L;${AARCH64_ROOT}")
        else()
            set(CMAKE_CROSSCOMPILING_EMULATOR "${QEMU_AARCH64_EXECUTABLE}")
        endif()
    endif()
endif()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
