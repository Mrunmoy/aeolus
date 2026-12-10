// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/platforms/linux_epoll.hpp"

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cerrno>
#include <ctime>
#include <limits>

namespace aeolus::linux_platform
{

namespace
{

constexpr std::uint64_t k_wakeup_token = std::numeric_limits<std::uint64_t>::max();
constexpr int k_max_epoll_batch = 32;

timestamp_ns clock_monotonic_now_ns(void* /*ctx*/) noexcept
{
    struct timespec ts{};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
    {
        return 0U;
    }
    return (static_cast<timestamp_ns>(ts.tv_sec) * 1'000'000'000ULL) +
           static_cast<timestamp_ns>(ts.tv_nsec);
}

std::uint32_t to_epoll_events(event_mask mask) noexcept
{
    std::uint32_t ev = EPOLLRDHUP;
    if ((mask & events::k_readable) != 0U)
    {
        ev |= EPOLLIN;
    }
    if ((mask & events::k_writable) != 0U)
    {
        ev |= EPOLLOUT;
    }
    return ev;
}

event_mask from_epoll_events(std::uint32_t ev) noexcept
{
    event_mask mask = events::k_none;
    if ((ev & EPOLLIN) != 0U)
    {
        mask |= events::k_readable;
    }
    if ((ev & EPOLLOUT) != 0U)
    {
        mask |= events::k_writable;
    }
    if ((ev & EPOLLERR) != 0U)
    {
        mask |= events::k_error;
    }
    if ((ev & (EPOLLHUP | EPOLLRDHUP)) != 0U)
    {
        mask |= events::k_hangup;
    }
    return mask;
}

std::uint64_t pack_token(std::uint32_t index, std::uint32_t generation) noexcept
{
    return (static_cast<std::uint64_t>(generation) << 32U) | static_cast<std::uint64_t>(index);
}

} // namespace

clock_ops monotonic_clock_ops() noexcept
{
    return clock_ops{&clock_monotonic_now_ns, nullptr};
}

epoll_reactor::~epoll_reactor() noexcept
{
    if (m_initialized)
    {
        [[maybe_unused]] const status st = deinit();
    }
}

status epoll_reactor::init(executor& exec,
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

    const int epfd = epoll_create1(EPOLL_CLOEXEC);
    if (epfd < 0)
    {
        return status::platform_error;
    }

    const int evfd = eventfd(0U, EFD_NONBLOCK | EFD_CLOEXEC);
    if (evfd < 0)
    {
        close(epfd);
        return status::platform_error;
    }

    struct epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.u64 = k_wakeup_token;
    if (epoll_ctl(epfd, EPOLL_CTL_ADD, evfd, &ev) != 0)
    {
        close(evfd);
        close(epfd);
        return status::platform_error;
    }

    for (std::uint32_t i = 0U; i < max_watches; ++i)
    {
        slots[i] = fd_watch_slot{};
    }

    m_exec = &exec;
    m_slots = slots;
    m_max_watches = max_watches;
    m_epoll_fd = epfd;
    m_event_fd = evfd;
    m_initialized = true;
    return status::ok;
}

status epoll_reactor::deinit() noexcept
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
            if (m_slots[i].fd >= 0)
            {
                epoll_ctl(m_epoll_fd, EPOLL_CTL_DEL, m_slots[i].fd, nullptr);
            }
            if ((m_exec != nullptr) && m_exec->initialized())
            {
                [[maybe_unused]] const status st = m_exec->unregister_source(m_slots[i].source);
            }
            m_slots[i].active = false;
            m_slots[i].fd = -1;
            m_slots[i].generation = next_generation(m_slots[i].generation);
        }
    }

    if (m_event_fd >= 0)
    {
        close(m_event_fd);
        m_event_fd = -1;
    }
    if (m_epoll_fd >= 0)
    {
        close(m_epoll_fd);
        m_epoll_fd = -1;
    }

    m_exec = nullptr;
    m_slots = nullptr;
    m_max_watches = 0U;
    m_initialized = false;
    return status::ok;
}

bool epoll_reactor::initialized() const noexcept
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_initialized;
}

wait_ops epoll_reactor::ops() noexcept
{
    return wait_ops{&wait_until_bridge, &wake_bridge, nullptr, this};
}

result<fd_watch_id> epoll_reactor::watch_fd(int fd,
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

            struct epoll_event ev{};
            ev.events = to_epoll_events(interest);
            ev.data.u64 = pack_token(i, m_slots[i].generation);
            if (epoll_ctl(m_epoll_fd, EPOLL_CTL_ADD, fd, &ev) != 0)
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

status epoll_reactor::modify_fd(fd_watch_id id, event_mask interest) noexcept
{
    if (!id.valid() || (interest == events::k_none))
    {
        return status::invalid_argument;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (id.index >= m_max_watches)
    {
        return status::invalid_argument;
    }

    fd_watch_slot& slot = m_slots[id.index];
    if (!slot.active || (slot.generation != id.generation))
    {
        return status::stale_handle;
    }

    struct epoll_event ev{};
    ev.events = to_epoll_events(interest);
    ev.data.u64 = pack_token(id.index, slot.generation);
    if (epoll_ctl(m_epoll_fd, EPOLL_CTL_MOD, slot.fd, &ev) != 0)
    {
        if (errno == ENOENT)
        {
            if (epoll_ctl(m_epoll_fd, EPOLL_CTL_ADD, slot.fd, &ev) != 0)
            {
                return status::platform_error;
            }
        }
        else
        {
            return status::platform_error;
        }
    }

    slot.interest = interest;
    return status::ok;
}

status epoll_reactor::unwatch_fd(fd_watch_id id) noexcept
{
    if (!id.valid())
    {
        return status::invalid_argument;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (id.index >= m_max_watches)
    {
        return status::invalid_argument;
    }

    fd_watch_slot& slot = m_slots[id.index];
    if (!slot.active || (slot.generation != id.generation))
    {
        return status::stale_handle;
    }

    // Ignore EBADF/ENOENT if the caller already closed the fd before unwatch_fd.
    epoll_ctl(m_epoll_fd, EPOLL_CTL_DEL, slot.fd, nullptr);
    [[maybe_unused]] const status ust = m_exec->unregister_source(slot.source);

    slot.active = false;
    slot.fd = -1;
    slot.source = source_id{};
    slot.interest = events::k_none;
    slot.generation = next_generation(slot.generation);
    return status::ok;
}

status epoll_reactor::poll_ready_fds() noexcept
{
    return wait_internal(0);
}

status epoll_reactor::wait_until_bridge(void* ctx,
                                        timestamp_ns deadline_ns,
                                        bool has_deadline) noexcept
{
    auto* self = static_cast<epoll_reactor*>(ctx);
    int timeout_ms = -1;
    if (has_deadline)
    {
        const timestamp_ns now_ns = clock_monotonic_now_ns(nullptr);
        if (deadline_reached(now_ns, deadline_ns))
        {
            timeout_ms = 0;
        }
        else
        {
            const duration_ns remaining_ns = deadline_ns - now_ns;
            const duration_ns ms = (remaining_ns + 999'999ULL) / 1'000'000ULL;
            constexpr duration_ns k_max_int =
                static_cast<duration_ns>(std::numeric_limits<int>::max());
            timeout_ms = static_cast<int>(ms > k_max_int ? k_max_int : ms);
        }
    }
    return self->wait_internal(timeout_ms);
}

void epoll_reactor::wake_bridge(void* ctx) noexcept
{
    auto* self = static_cast<epoll_reactor*>(ctx);
    if (self->m_event_fd >= 0)
    {
        const std::uint64_t one = 1ULL;
        const ssize_t written = write(self->m_event_fd, &one, sizeof(one));
        [[maybe_unused]] const bool ok = (written == static_cast<ssize_t>(sizeof(one)));
    }
}

void epoll_reactor::drain_eventfd() noexcept
{
    std::uint64_t val = 0ULL;
    while (read(m_event_fd, &val, sizeof(val)) == static_cast<ssize_t>(sizeof(val)))
    {
    }
}

status epoll_reactor::wait_internal(int timeout_ms) noexcept
{
    if (!m_initialized || (m_epoll_fd < 0))
    {
        return status::not_initialized;
    }

    struct epoll_event batch[k_max_epoll_batch]{};
    int nfds = 0;
    do
    {
        nfds = epoll_wait(m_epoll_fd, batch, k_max_epoll_batch, timeout_ms);
    } while ((nfds < 0) && (errno == EINTR));

    if (nfds < 0)
    {
        return status::platform_error;
    }

    for (int i = 0; i < nfds; ++i)
    {
        const std::uint64_t token = batch[i].data.u64;
        if (token == k_wakeup_token)
        {
            drain_eventfd();
            continue;
        }

        const auto slot_idx = static_cast<std::uint32_t>(token & 0xFFFFFFFFULL);
        const auto slot_gen = static_cast<std::uint32_t>(token >> 32U);
        const event_mask mask = from_epoll_events(batch[i].events);
        if (mask == events::k_none)
        {
            continue;
        }

        source_id target{};
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if ((slot_idx < m_max_watches) && m_slots[slot_idx].active &&
                (m_slots[slot_idx].generation == slot_gen))
            {
                target = m_slots[slot_idx].source;
            }
        }

        if (target.valid() && (m_exec != nullptr))
        {
            [[maybe_unused]] const status nst = m_exec->notify(target, mask);
        }
    }

    return status::ok;
}

} // namespace aeolus::linux_platform
