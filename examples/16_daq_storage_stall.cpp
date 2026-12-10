// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Representative Workload: 1 kHz DMA Acquisition During a 2.5-Second Storage Stall
// - External caller-owned descriptor ring decouples completed DMA frames from Aeolus queue size.
// - Storage I/O uses non-blocking asynchronous completion (never stalls the executor thread).
// - Uses aeolus::virtual_clock so >5.5 s of 1 kHz DAQ + 2.5 s stall runs deterministically in <100
// ms.

#include "aeolus/aeolus.hpp"

#include <array>
#include <cstdint>
#include <cstdio>

namespace
{

constexpr aeolus::duration_ns k_dma_period_ns = 1'000'000ULL;       // 1 kHz (1 ms)
constexpr aeolus::duration_ns k_normal_write_ns = 2'000'000ULL;     // 2 ms healthy NVMe/SD write
constexpr aeolus::duration_ns k_stall_write_ns = 2'500'000'000ULL;  // 2.5 s storage stall
constexpr aeolus::timestamp_ns k_stall_start_ns = 1'000'000'000ULL; // Stall begins at t = 1.0 s
constexpr aeolus::timestamp_ns k_stall_end_ns = 3'500'000'000ULL;   // Stall ends at t = 3.5 s
constexpr std::uint32_t k_target_frames = 5500U;                    // 5.5 seconds at 1 kHz
constexpr std::uint32_t k_descriptor_ring_cap = 4096U;
constexpr std::uint32_t k_max_write_batch = 32U;

struct dma_descriptor
{
    std::uint32_t sequence = 0U;
    aeolus::timestamp_ns acquired_at_ns = 0U;
    std::uint32_t checksum = 0U;
};

struct daq_system
{
    aeolus::virtual_clock clock{0U};
    aeolus::executor* exec = nullptr;

    aeolus::source_id dma_src{};
    aeolus::source_id storage_done_src{};
    aeolus::timer_id dma_timer{};

    // Externally stored completed-data descriptors (caller-owned ring buffer, zero heap).
    std::array<dma_descriptor, k_descriptor_ring_cap> ring{};
    std::uint32_t ring_head = 0U;
    std::uint32_t ring_tail = 0U;
    std::uint32_t ring_count = 0U;
    std::uint32_t peak_ring_occupancy = 0U;

    // Non-blocking async storage state.
    bool storage_in_flight = false;
    std::uint32_t in_flight_batch = 0U;
    bool stall_injected = false;

    // Telemetry and invariants.
    std::uint32_t acquired_frames = 0U;
    std::uint32_t frames_during_stall = 0U;
    std::uint32_t written_frames = 0U;
    std::uint32_t dropped_frames = 0U;
    aeolus::timestamp_ns prev_acq_ns = 0U;
    aeolus::duration_ns max_acq_gap_ns = 0U;
    bool error = false;
};

void start_async_storage_write(daq_system& sys) noexcept;

void on_async_storage_complete_timer(const aeolus::timer_event&, void* raw_ctx) noexcept
{
    auto* sys = static_cast<daq_system*>(raw_ctx);
    // Completion interrupt signals executor via coalescing source (non-blocking).
    if (sys->exec->notify_from_isr(sys->storage_done_src, aeolus::events::k_ready) !=
        aeolus::status::ok)
    {
        sys->error = true;
    }
}

void start_async_storage_write(daq_system& sys) noexcept
{
    if (sys.storage_in_flight || (sys.ring_count == 0U))
    {
        return;
    }

    const std::uint32_t batch =
        (sys.ring_count < k_max_write_batch) ? sys.ring_count : k_max_write_batch;
    sys.storage_in_flight = true;
    sys.in_flight_batch = batch;

    aeolus::duration_ns write_latency_ns = k_normal_write_ns;
    const aeolus::timestamp_ns now_ns = sys.clock.now();
    if (!sys.stall_injected && (now_ns >= k_stall_start_ns))
    {
        sys.stall_injected = true;
        write_latency_ns = k_stall_write_ns;
    }

    // Schedule non-blocking async completion; executor continues servicing 1 kHz DMA ticks!
    if (!sys.exec
             ->register_relative_timer(write_latency_ns, 0U, aeolus::timer_policy::one_shot,
                                       &on_async_storage_complete_timer, &sys)
             .ok())
    {
        sys.error = true;
    }
}

void on_dma_tick(const aeolus::timer_event& ev, void* raw_ctx) noexcept
{
    auto* sys = static_cast<daq_system*>(raw_ctx);
    if (sys->acquired_frames >= k_target_frames)
    {
        return;
    }

    if (sys->acquired_frames > 0U)
    {
        const aeolus::duration_ns gap = ev.actual_ns - sys->prev_acq_ns;
        if (gap > sys->max_acq_gap_ns)
        {
            sys->max_acq_gap_ns = gap;
        }
    }
    sys->prev_acq_ns = ev.actual_ns;

    if ((ev.actual_ns >= k_stall_start_ns) && (ev.actual_ns < k_stall_end_ns))
    {
        ++sys->frames_during_stall;
    }

    if (sys->ring_count >= k_descriptor_ring_cap)
    {
        ++sys->dropped_frames;
    }
    else
    {
        dma_descriptor& desc = sys->ring[sys->ring_head];
        desc.sequence = sys->acquired_frames;
        desc.acquired_at_ns = ev.actual_ns;
        desc.checksum = sys->acquired_frames * 2654435761U;
        sys->ring_head = (sys->ring_head + 1U) % k_descriptor_ring_cap;
        ++sys->ring_count;
        if (sys->ring_count > sys->peak_ring_occupancy)
        {
            sys->peak_ring_occupancy = sys->ring_count;
        }
    }

    ++sys->acquired_frames;
    if (sys->exec->notify_from_isr(sys->dma_src, aeolus::events::k_ready) != aeolus::status::ok)
    {
        sys->error = true;
    }

    if (sys->acquired_frames >= k_target_frames)
    {
        [[maybe_unused]] const aeolus::status cst = sys->exec->cancel_timer(sys->dma_timer);
    }
}

void on_dma_ready(aeolus::source_id, aeolus::event_mask, void* raw_ctx) noexcept
{
    auto* sys = static_cast<daq_system*>(raw_ctx);
    // If storage is currently stalled/busy, descriptors stay safely in the external ring.
    start_async_storage_write(*sys);
}

void on_storage_done(aeolus::source_id, aeolus::event_mask, void* raw_ctx) noexcept
{
    auto* sys = static_cast<daq_system*>(raw_ctx);
    const std::uint32_t completed = sys->in_flight_batch;
    sys->ring_tail = (sys->ring_tail + completed) % k_descriptor_ring_cap;
    sys->ring_count -= completed;
    sys->written_frames += completed;
    sys->in_flight_batch = 0U;
    sys->storage_in_flight = false;

    if (sys->ring_count > 0U)
    {
        start_async_storage_write(*sys);
    }
    else if (sys->acquired_frames >= k_target_frames)
    {
        [[maybe_unused]] const aeolus::status sst = sys->exec->stop();
    }
}

aeolus::status virtual_wait_until(void* raw_ctx, aeolus::timestamp_ns deadline_ns,
                                  bool has_deadline) noexcept
{
    auto* sys = static_cast<daq_system*>(raw_ctx);
    if (!has_deadline)
    {
        return aeolus::status::unsupported;
    }
    if (aeolus::deadline_before(sys->clock.now(), deadline_ns))
    {
        sys->clock.set(deadline_ns);
    }
    return aeolus::status::ok;
}

void virtual_wake(void*) noexcept
{
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "16_daq_storage_stall FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    daq_system sys{};
    aeolus::static_storage<4U, 16U, 8U> storage{};
    aeolus::executor exec{};
    sys.exec = &exec;

    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 8U;
    cfg.default_policy = aeolus::execution_policy::bounded(32U, 0U);
    cfg.sync = aeolus::simulated_isr_sync_ops();
    cfg.clock = sys.clock.ops();
    cfg.wait = aeolus::wait_ops{&virtual_wait_until, &virtual_wake, &virtual_wake, &sys};

    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "init"))
    {
        return 1;
    }

    const auto dma_res = exec.register_source(&on_dma_ready, &sys);
    const auto stg_res = exec.register_source(&on_storage_done, &sys);
    if (!check(dma_res.ok() && stg_res.ok(), "register sources"))
    {
        return 1;
    }
    sys.dma_src = dma_res.value();
    sys.storage_done_src = stg_res.value();

    const auto tmr_res =
        exec.register_relative_timer(k_dma_period_ns, k_dma_period_ns,
                                     aeolus::timer_policy::periodic_catch_up, &on_dma_tick, &sys);
    if (!check(tmr_res.ok(), "register 1 kHz DMA timer"))
    {
        return 1;
    }
    sys.dma_timer = tmr_res.value();

    if (!check(exec.run() == aeolus::status::ok, "run simulation"))
    {
        return 1;
    }

    const aeolus::executor_stats stats = exec.stats();

    if (!check(!sys.error, "no runtime errors"))
    {
        return 1;
    }
    if (!check(sys.stall_injected, "2.5 s storage stall occurred"))
    {
        return 1;
    }
    if (!check(sys.acquired_frames == k_target_frames, "acquired all 5500 frames"))
    {
        return 1;
    }
    if (!check(sys.frames_during_stall == 2500U,
               "1 kHz DMA continued uninterrupted for all 2500 ms of stall"))
    {
        return 1;
    }
    if (!check(sys.max_acq_gap_ns == k_dma_period_ns, "zero missed 1 ms DMA periods"))
    {
        return 1;
    }
    if (!check(sys.written_frames == k_target_frames && sys.ring_count == 0U,
               "storage recovered and flushed all 5500 frames"))
    {
        return 1;
    }
    if (!check(sys.dropped_frames == 0U, "zero dropped frames"))
    {
        return 1;
    }
    if (!check(stats.timers_missed_periods == 0U, "zero missed timer periods"))
    {
        return 1;
    }

    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("16_daq_storage_stall: PASS (acquired=%u, during_stall=%u, peak_ring=%u, "
                "written=%u, max_gap_us=%llu, sim_ms=%llu)\n",
                sys.acquired_frames, sys.frames_during_stall, sys.peak_ring_occupancy,
                sys.written_frames, static_cast<unsigned long long>(sys.max_acq_gap_ns / 1000ULL),
                static_cast<unsigned long long>(sys.clock.now() / 1'000'000ULL));
    return 0;
}
