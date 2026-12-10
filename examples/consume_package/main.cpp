// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"
#include "aeolus/c_api/aeolus.h"

#include <cstdint>
#include <cstdio>

namespace
{

void on_cpp_work(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* count = static_cast<std::uint32_t*>(raw_ctx);
    ++(*count);
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "consume_package FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    // Verify C++ core package target (aeolus::core).
    aeolus::static_storage<2U, 4U, 1U> cpp_storage{};
    aeolus::executor_config cpp_cfg{};
    cpp_cfg.max_sources = 2U;
    cpp_cfg.max_work_items = 4U;
    cpp_cfg.max_timers = 1U;
    cpp_cfg.sync = aeolus::null_sync_ops();

    aeolus::executor cpp_exec{};
    if (!check(cpp_exec.init(cpp_cfg, cpp_storage) == aeolus::status::ok, "cpp init"))
    {
        return 1;
    }

    std::uint32_t cpp_ran = 0U;
    if (!check(cpp_exec.post(aeolus::work_item{&on_cpp_work, nullptr, &cpp_ran}).ok(), "cpp post"))
    {
        return 1;
    }
    const aeolus::poll_result pr = cpp_exec.poll();
    if (!check(pr.code == aeolus::status::ok && cpp_ran == 1U, "cpp poll"))
    {
        return 1;
    }
    if (!check(cpp_exec.deinit() == aeolus::status::ok, "cpp deinit"))
    {
        return 1;
    }

    // Verify C API package target (aeolus::c_api).
    aeolus_config_t c_cfg{};
    aeolus_config_default(&c_cfg);
    c_cfg.max_sources = 2U;
    c_cfg.max_work_items = 2U;
    c_cfg.max_timers = 1U;

    const size_t req_bytes = aeolus_storage_size(&c_cfg);
    if (!check(req_bytes > 0U && req_bytes <= 2048U, "c storage size"))
    {
        return 1;
    }

    alignas(std::max_align_t) unsigned char c_backing[2048]{};
    aeolus_executor_t c_exec{};
    if (!check(aeolus_executor_init(&c_exec, &c_cfg, c_backing, sizeof(c_backing)) == AEOLUS_OK,
               "c init"))
    {
        return 1;
    }
    if (!check(aeolus_executor_deinit(&c_exec) == AEOLUS_OK, "c deinit"))
    {
        return 1;
    }

    std::printf("consume_package: PASS (version=%s, cpp_ran=%u)\n", aeolus_version_string(),
                static_cast<unsigned>(cpp_ran));
    return 0;
}
