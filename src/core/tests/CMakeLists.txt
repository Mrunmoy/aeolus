# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_executable(aeolus_core_tests
    executor_test.cpp
)

target_link_libraries(aeolus_core_tests
    PRIVATE
        aeolus::core
        GTest::gtest_main
)

aeolus_apply_common_warnings(aeolus_core_tests)
aeolus_apply_sanitizers(aeolus_core_tests)

include(GoogleTest)
gtest_discover_tests(aeolus_core_tests
    DISCOVERY_MODE PRE_TEST
)
