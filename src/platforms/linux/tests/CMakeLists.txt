# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_executable(aeolus_linux_tests
    linux_epoll_test.cpp
)

target_link_libraries(aeolus_linux_tests
    PRIVATE
        aeolus::linux
        aeolus::hosted
        GTest::gtest_main
)

aeolus_apply_common_warnings(aeolus_linux_tests)
aeolus_apply_sanitizers(aeolus_linux_tests)

include(GoogleTest)
gtest_discover_tests(aeolus_linux_tests
    DISCOVERY_MODE PRE_TEST
)
