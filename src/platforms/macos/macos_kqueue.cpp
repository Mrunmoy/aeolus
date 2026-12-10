// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/platforms/macos_kqueue.hpp"

#include <sys/event.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <ctime>

namespace aeolus::macos_platform
{

namespace
{

constexpr std::uintptr_t k_wakeup_ident = 1U;
constexpr int k_max_kevent_batch = 32;

timestamp_ns monotonic_now_ns(void* /*ctx*/) noexcept
{
    struct timespec ts{};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
    {
        return 0U;
    }
    return (static_cast<timestamp_ns>(ts.tv_sec) * 1'000'000'000ULL) +
           static_cast<timestamp_ns>(ts.tv_nsec);
}

void* pack_udata(std::uint32_t index, std::uint32_t generation) noexcept
{
    const std::uintptr_t packed =
        (static_cast<std::uintptr_t>(generation) << 32U) | static_cast<std::uintptr_t>(index);
    return reinterpret_cast<void*>(packed);
}

} // namespace

clock_ops monotonic_clock_ops() noexcept
{
    return clock_ops{&monotonic_now_ns, nullptr};
}

kqueue_reactor::~kqueue_reactor() noexcept
{
    if (m_initialized)
    {
        [[maybe_unused]] const status st = deinit();
    }
}

status kqueue_reactor::init(executor& exec,
                            fd_watch_slot* slots,
                            std::uint32_t max_watches) noexcept
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_initialized)
    {
        return status::already_initialized;
    }
    if ((max_watches > 0U) && (slots == nullptr))
    {
        return status::invalid_argument;
    }

    const int kq = kqueue();
    if (kq < 0)
    {
        return status::platform_error;
    }

    struct kevent kev{};
    EV_SET(&kev, k_wakeup_ident, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);
    if (kevent(kq, &kev, 1, nullptr, 0, nullptr) != 0)
    {
        close(kq);
        return status::platform_error;
    }

    for (std::uint32_t i = 0U; i < max_watches; ++i)
    {
        slots[i] = fd_watch_slot{};
    }

    m_exec = &exec;
    m_slots = slots;
    m_max_watches = max_watches;
    m_kq_fd = kq;
    m_initialized = true;
    return status::ok;
}

status kqueue_reactor::deinit() noexcept
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    for (std::uint32_t i = 0U; i < m_max_watches; ++i)
    {
        if (m_slots[i].active)
        {
            if ((m_exec != nullptr) && m_exec->initialized())
            {
                [[maybe_unused]] const status st = m_exec->unregister_source(m_slots[i].source);
            }
            m_slots[i].active = false;
            m_slots[i].fd = -1;
            m_slots[i].generation = next_generation(m_slots[i].generation);
        }
    }
    if (m_kq_fd >= 0)
    {
        close(m_kq_fd);
        m_kq_fd = -1;
    }
    m_exec = nullptr;
    m_slots = nullptr;
    m_max_watches = 0U;
    m_initialized = false;
    return status::ok;
}

wait_ops kqueue_reactor::ops() noexcept
{
    return wait_ops{&wait_until_bridge, &wake_bridge, nullptr, this};
}

result<fd_watch_id> kqueue_reactor::watch_fd(int fd,
                                             event_mask interest,
                                             source_callback callback,
                                             void* context) noexcept
{
    if ((fd < 0) || (callback == nullptr) || (interest == events::k_none))
    {
        return status::invalid_argument;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized || (m_exec == nullptr))
    {
        return status::not_initialized;
    }

    for (std::uint32_t i = 0U; i < m_max_watches; ++i)
    {
        if (!m_slots[i].active)
        {
            const auto src_res = m_exec->register_source(callback, context);
            if (!src_res.ok())
            {
                return src_res.error();
            }

            struct kevent changes[2]{};
            int nchanges = 0;
            void* udata = pack_udata(i, m_slots[i].generation);
            if ((interest & events::k_readable) != 0U)
            {
                EV_SET(&changes[nchanges++], static_cast<std::uintptr_t>(fd), EVFILT_READ,
                       EV_ADD | EV_ENABLE, 0, 0, udata);
            }
            if ((interest & events::k_writable) != 0U)
            {
                EV_SET(&changes[nchanges++], static_cast<std::uintptr_t>(fd), EVFILT_WRITE,
                       EV_ADD | EV_ENABLE, 0, 0, udata);
            }

            if ((nchanges > 0) && (kevent(m_kq_fd, changes, nchanges, nullptr, 0, nullptr) != 0))
            {
                [[maybe_unused]] const status ust = m_exec->unregister_source(src_res.value());
                return status::platform_error;
            }

            m_slots[i].fd = fd;
            m_slots[i].source = src_res.value();
            m_slots[i].interest = interest;
            m_slots[i].active = true;
            return fd_watch_id{i, m_slots[i].generation};
        }
    }
    return status::capacity_exhausted;
}

status kqueue_reactor::unwatch_fd(fd_watch_id id) noexcept
{
    if (!id.valid())
    {
        return status::invalid_argument;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized || (id.index >= m_max_watches))
    {
        return status::invalid_argument;
    }

    fd_watch_slot& slot = m_slots[id.index];
    if (!slot.active || (slot.generation != id.generation))
    {
        return status::stale_handle;
    }

    struct kevent changes[2]{};
    int nchanges = 0;
    if ((slot.interest & events::k_readable) != 0U)
    {
        EV_SET(&changes[nchanges++], static_cast<std::uintptr_t>(slot.fd), EVFILT_READ, EV_DELETE,
               0, 0, nullptr);
    }
    if ((slot.interest & events::k_writable) != 0U)
    {
        EV_SET(&changes[nchanges++], static_cast<std::uintptr_t>(slot.fd), EVFILT_WRITE, EV_DELETE,
               0, 0, nullptr);
    }
    if (nchanges > 0)
    {
        kevent(m_kq_fd, changes, nchanges, nullptr, 0, nullptr);
    }
    [[maybe_unused]] const status ust = m_exec->unregister_source(slot.source);

    slot.active = false;
    slot.fd = -1;
    slot.source = source_id{};
    slot.interest = events::k_none;
    slot.generation = next_generation(slot.generation);
    return status::ok;
}

status kqueue_reactor::wait_until_bridge(void* ctx,
                                         timestamp_ns deadline_ns,
                                         bool has_deadline) noexcept
{
    auto* self = static_cast<kqueue_reactor*>(ctx);
    struct timespec ts{};
    const struct timespec* ts_ptr = nullptr;
    if (has_deadline)
    {
        const timestamp_ns now_ns = monotonic_now_ns(nullptr);
        if (!deadline_reached(now_ns, deadline_ns))
        {
            const duration_ns rem = deadline_ns - now_ns;
            ts.tv_sec = static_cast<time_t>(rem / 1'000'000'000ULL);
            ts.tv_nsec = static_cast<long>(rem % 1'000'000'000ULL);
        }
        ts_ptr = &ts;
    }

    struct kevent batch[k_max_kevent_batch]{};
    int n = 0;
    do
    {
        n = kevent(self->m_kq_fd, nullptr, 0, batch, k_max_kevent_batch, ts_ptr);
    } while ((n < 0) && (errno == EINTR));

    if (n < 0)
    {
        return status::platform_error;
    }

    for (int i = 0; i < n; ++i)
    {
        if (batch[i].filter == EVFILT_USER)
        {
            continue;
        }

        const auto packed = reinterpret_cast<std::uintptr_t>(batch[i].udata);
        const auto idx = static_cast<std::uint32_t>(packed & 0xFFFFFFFFU);
        const auto gen = static_cast<std::uint32_t>(packed >> 32U);

        event_mask mask = events::k_none;
        if (batch[i].filter == EVFILT_READ)
        {
            mask |= events::k_readable;
        }
        else if (batch[i].filter == EVFILT_WRITE)
        {
            mask |= events::k_writable;
        }
        if ((batch[i].flags & EV_EOF) != 0U)
        {
            mask |= events::k_hangup;
        }
        if ((batch[i].flags & EV_ERROR) != 0U)
        {
            mask |= events::k_error;
        }

        source_id target{};
        {
            std::lock_guard<std::mutex> lock(self->m_mutex);
            if ((idx < self->m_max_watches) && self->m_slots[idx].active &&
                (self->m_slots[idx].generation == gen))
            {
                target = self->m_slots[idx].source;
            }
        }
        if (target.valid() && (mask != events::k_none))
        {
            [[maybe_unused]] const status nst = self->m_exec->notify(target, mask);
        }
    }

    return status::ok;
}

void kqueue_reactor::wake_bridge(void* ctx) noexcept
{
    auto* self = static_cast<kqueue_reactor*>(ctx);
    if (self->m_kq_fd >= 0)
    {
        struct kevent kev{};
        EV_SET(&kev, k_wakeup_ident, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
        kevent(self->m_kq_fd, &kev, 1, nullptr, 0, nullptr);
    }
}

} // namespace aeolus::macos_platform
