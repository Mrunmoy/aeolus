// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include <cstdint>

namespace aeolus
{

enum class status : std::uint8_t
{
    ok = 0,
    invalid_argument,
    not_initialized,
    already_initialized,
    insufficient_storage,
    misaligned_storage,
    capacity_exhausted,
    not_found,
    stale_handle,
    already_running,
    recursive_entry,
    stopped,
    busy,
    unsupported,
    budget_exhausted,
    platform_error
};

[[nodiscard]] constexpr const char* to_string(status code) noexcept
{
    switch (code)
    {
    case status::ok:
        return "ok";
    case status::invalid_argument:
        return "invalid_argument";
    case status::not_initialized:
        return "not_initialized";
    case status::already_initialized:
        return "already_initialized";
    case status::insufficient_storage:
        return "insufficient_storage";
    case status::misaligned_storage:
        return "misaligned_storage";
    case status::capacity_exhausted:
        return "capacity_exhausted";
    case status::not_found:
        return "not_found";
    case status::stale_handle:
        return "stale_handle";
    case status::already_running:
        return "already_running";
    case status::recursive_entry:
        return "recursive_entry";
    case status::stopped:
        return "stopped";
    case status::busy:
        return "busy";
    case status::unsupported:
        return "unsupported";
    case status::budget_exhausted:
        return "budget_exhausted";
    case status::platform_error:
        return "platform_error";
    }
    return "unknown";
}

template <typename T>
class result
{
public:
    constexpr result(const T& val) noexcept
        : m_value(val)
        , m_status(status::ok)
    {
    }

    constexpr result(status err) noexcept
        : m_value{}
        , m_status(err)
    {
    }

    [[nodiscard]] constexpr bool ok() const noexcept
    {
        return m_status == status::ok;
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept
    {
        return ok();
    }

    [[nodiscard]] constexpr status error() const noexcept
    {
        return m_status;
    }

    [[nodiscard]] constexpr const T& value() const noexcept
    {
        return m_value;
    }

    [[nodiscard]] constexpr T& value() noexcept
    {
        return m_value;
    }

private:
    T m_value;
    status m_status;
};

} // namespace aeolus
