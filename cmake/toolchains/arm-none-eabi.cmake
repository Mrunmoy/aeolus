# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

if(NOT DEFINED AEOLUS_ARM_CPU)
    set(AEOLUS_ARM_CPU "cortex-m4" CACHE STRING "Target ARM CPU (cortex-m0plus, cortex-m4, cortex-m7, cortex-a9)")
endif()

find_program(ARM_GCC_EXECUTABLE NAMES arm-none-eabi-gcc REQUIRED)
find_program(ARM_GXX_EXECUTABLE NAMES arm-none-eabi-g++ REQUIRED)
find_program(ARM_OBJCOPY_EXECUTABLE NAMES arm-none-eabi-objcopy REQUIRED)
find_program(ARM_SIZE_EXECUTABLE NAMES arm-none-eabi-size REQUIRED)
find_program(ARM_NM_EXECUTABLE NAMES arm-none-eabi-nm REQUIRED)

set(CMAKE_C_COMPILER "${ARM_GCC_EXECUTABLE}")
set(CMAKE_CXX_COMPILER "${ARM_GXX_EXECUTABLE}")
set(CMAKE_ASM_COMPILER "${ARM_GCC_EXECUTABLE}")
set(CMAKE_OBJCOPY "${ARM_OBJCOPY_EXECUTABLE}" CACHE FILEPATH "objcopy")
set(CMAKE_SIZE "${ARM_SIZE_EXECUTABLE}" CACHE FILEPATH "size")
set(CMAKE_NM "${ARM_NM_EXECUTABLE}" CACHE FILEPATH "nm")

if(AEOLUS_ARM_CPU STREQUAL "cortex-m0" OR AEOLUS_ARM_CPU STREQUAL "cortex-m0plus")
    set(AEOLUS_CPU_FLAGS "-mcpu=${AEOLUS_ARM_CPU} -mthumb -mfloat-abi=soft")
elseif(AEOLUS_ARM_CPU STREQUAL "cortex-m3")
    set(AEOLUS_CPU_FLAGS "-mcpu=cortex-m3 -mthumb -mfloat-abi=soft")
elseif(AEOLUS_ARM_CPU STREQUAL "cortex-m4")
    set(AEOLUS_CPU_FLAGS "-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard")
elseif(AEOLUS_ARM_CPU STREQUAL "cortex-m7")
    set(AEOLUS_CPU_FLAGS "-mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard")
elseif(AEOLUS_ARM_CPU STREQUAL "cortex-a9")
    set(AEOLUS_CPU_FLAGS "-mcpu=cortex-a9 -marm -mfpu=vfpv3-d16 -mfloat-abi=softfp")
else()
    message(FATAL_ERROR "Unsupported AEOLUS_ARM_CPU: ${AEOLUS_ARM_CPU}")
endif()

set(CMAKE_C_FLAGS_INIT "${AEOLUS_CPU_FLAGS} -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS_INIT "${AEOLUS_CPU_FLAGS} -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti -fno-threadsafe-statics")
set(CMAKE_ASM_FLAGS_INIT "${AEOLUS_CPU_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${AEOLUS_CPU_FLAGS} -Wl,--gc-sections --specs=nosys.specs")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
