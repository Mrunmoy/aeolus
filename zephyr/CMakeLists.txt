# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CONFIG_AEOLUS)
    zephyr_include_directories(
        ../src/core/include
        ../src/c_api/include
        ../src/adapters/zephyr/include
    )
    zephyr_library_named(aeolus)
    zephyr_library_sources(
        ../src/core/executor.cpp
        ../src/c_api/c_api.cpp
    )
endif()
