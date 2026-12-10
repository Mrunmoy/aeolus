# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

function(aeolus_add_example name source_file)
    set(target_name "aeolus_example_${name}")
    add_executable(${target_name} "${source_file}")
    target_link_libraries(${target_name} PRIVATE ${ARGN})
    aeolus_apply_common_warnings(${target_name})
    aeolus_apply_sanitizers(${target_name})
    add_test(NAME "example_${name}" COMMAND ${target_name})
endfunction()

aeolus_add_example(01_minimal_baremetal 01_minimal_baremetal.cpp aeolus::core)
aeolus_add_example(02_function_pointer_callbacks 02_function_pointer_callbacks.cpp aeolus::core)
aeolus_add_example(03_coalescing_readiness 03_coalescing_readiness.cpp aeolus::core)
aeolus_add_example(04_deferred_work 04_deferred_work.cpp aeolus::core)
aeolus_add_example(05_multiple_sources 05_multiple_sources.cpp aeolus::core)
aeolus_add_example(06_queue_exhaustion 06_queue_exhaustion.cpp aeolus::core)
aeolus_add_example(07_cancellation 07_cancellation.cpp aeolus::core)
aeolus_add_example(08_periodic_deadlines 08_periodic_deadlines.cpp aeolus::core)
aeolus_add_example(09_bounded_execution 09_bounded_execution.cpp aeolus::core)
aeolus_add_example(10_isr_notification 10_isr_notification.cpp aeolus::core)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET aeolus::linux AND TARGET aeolus::hosted)
    aeolus_add_example(11_linux_descriptor_readiness 11_linux_descriptor_readiness.cpp
        aeolus::linux aeolus::hosted)
endif()

aeolus_add_example(12_c_api_usage 12_c_api_usage.c aeolus::c_api)

if(TARGET aeolus::hosted)
    aeolus_add_example(13_hosted_callable_convenience 13_hosted_callable_convenience.cpp
        aeolus::hosted)
endif()

aeolus_add_example(14_deterministic_host_simulation 14_deterministic_host_simulation.cpp aeolus::core)

if(TARGET aeolus::elysium)
    aeolus_add_example(15_elysium_adapter_integration 15_elysium_adapter_integration.cpp
        aeolus::elysium)
endif()

aeolus_add_example(16_daq_storage_stall 16_daq_storage_stall.cpp aeolus::core)
aeolus_add_example(17_ipc_and_networking_fairness 17_ipc_and_networking_fairness.cpp aeolus::core)

if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND TARGET aeolus::macos AND TARGET aeolus::hosted)
    aeolus_add_example(macos_kqueue macos_kqueue_example.cpp aeolus::macos aeolus::hosted)
elseif(WIN32 AND TARGET aeolus::windows AND TARGET aeolus::hosted)
    aeolus_add_example(win32_iocp win32_iocp_example.cpp aeolus::windows aeolus::hosted)
endif()
