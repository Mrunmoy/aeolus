# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_executable(aeolus_elysium_tests
    elysium_adapter_test.cpp
)

target_link_libraries(aeolus_elysium_tests
    PRIVATE
        aeolus::elysium
        GTest::gtest_main
)

aeolus_apply_common_warnings(aeolus_elysium_tests)
aeolus_apply_sanitizers(aeolus_elysium_tests)

include(GoogleTest)
gtest_discover_tests(aeolus_elysium_tests
    DISCOVERY_MODE PRE_TEST
)
