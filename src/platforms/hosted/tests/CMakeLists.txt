# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_executable(aeolus_hosted_tests
    hosted_test.cpp
)

target_link_libraries(aeolus_hosted_tests
    PRIVATE
        aeolus::hosted
        GTest::gtest_main
)

aeolus_apply_common_warnings(aeolus_hosted_tests)
aeolus_apply_sanitizers(aeolus_hosted_tests)

include(GoogleTest)
gtest_discover_tests(aeolus_hosted_tests
    DISCOVERY_MODE PRE_TEST
)
