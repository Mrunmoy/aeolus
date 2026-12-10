# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_executable(aeolus_bench
    aeolus_bench.cpp
)

target_link_libraries(aeolus_bench
    PRIVATE
        aeolus::core
        aeolus::hosted
        $<$<STREQUAL:${CMAKE_SYSTEM_NAME},Linux>:aeolus::linux>
)

aeolus_apply_common_warnings(aeolus_bench)
aeolus_apply_sanitizers(aeolus_bench)

add_executable(aeolus_endurance
    aeolus_endurance.cpp
)

target_link_libraries(aeolus_endurance
    PRIVATE
        aeolus::core
        aeolus::hosted
        $<$<STREQUAL:${CMAKE_SYSTEM_NAME},Linux>:aeolus::linux>
)

aeolus_apply_common_warnings(aeolus_endurance)
aeolus_apply_sanitizers(aeolus_endurance)
