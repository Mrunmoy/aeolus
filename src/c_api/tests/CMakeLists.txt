# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_executable(aeolus_c_api_tests
    c_api_test.c
)

target_link_libraries(aeolus_c_api_tests
    PRIVATE
        aeolus::c_api
)

aeolus_apply_common_warnings(aeolus_c_api_tests)
aeolus_apply_sanitizers(aeolus_c_api_tests)

add_test(NAME aeolus_c_api_tests COMMAND aeolus_c_api_tests)
