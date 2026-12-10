# Aeolus Architecture

## Design Objective

Aeolus (`aeolus::executor`) is a platform-independent, zero-allocation, exception-free, RTTI-free
C++20 event execution engine. It separates **execution semantics** from **OS scheduling, IPC
transport, memory allocation, and hardware drivers**.

```mermaid
flowchart TD
    subgraph Core["aeolus::core (Freestanding C++20, Zero Heap)"]
        EX["aeolus::executor"]
        DIR["Direct Dispatch Path\ndispatch_direct()"]
        COAL["Coalescing Notifications\nnotify() / notify_from_isr()"]
        WORK["Bounded Work Queue\npost() / cancel_work()"]
        TMR["Earliest-Deadline Min-Heap\nregister_timer() / cancel_timer()"]
        FAIR["Fair Round-Robin + Op/Time Budgets\npoll_one() / poll() / run_once() / run()"]
        EX --> DIR
        EX --> COAL
        EX --> WORK
        EX --> TMR
        EX --> FAIR
    end

    subgraph Contracts["Injected Contracts"]
        SYNC["sync_ops (Critical Section)"]
        CLK["clock_ops (Monotonic ns)"]
        WAIT["wait_ops (Sleep / Wake)"]
        STOR["Caller-Owned Storage\nstatic_storage<S, W, T>"]
    end

    Core --> Contracts

    subgraph Adapters["Optional Platform & RTOS Adapters"]
        BM["Bare-Metal\nCortex-M PRIMASK + WFI\nCortex-A9 CPSR + WFI"]
        RTOS["RTOS\nFreeRTOS / ThreadX / Zephyr"]
        ELY["Elysium OS\nDirect Bypass + Kernel Step"]
        DESK["Desktop\nLinux epoll / macOS kqueue / Win32 IOCP"]
    end

    Contracts --> Adapters
```

## Three Distinct Execution Paths

1. **Direct execution (`dispatch_direct`)**: O(1) index + generation check + direct callback
   invocation with zero intermediate queue, allocation, data copy, or syscall. Intended for
   already-delivered native events (Elysium kernel/service notifications, bare-metal handlers).
2. **Coalescing notifications (`notify` / `notify_from_isr`)**: Bounded, allocation-free readiness
   signaling. Repeated notifications OR their `event_mask` bits into the source slot without
   losing readiness; the producer retains its own data (e.g., DMA descriptors or external ring
   buffers). Notifications arriving while a handler executes are captured cleanly for the next
   cycle.
3. **Individually queued deferred work (`post` / `post_from_isr`)**: Bounded ring buffer returning
   `status::capacity_exhausted` on backpressure. Never overwrites or silently drops accepted items.
   Every accepted item has an exact terminal outcome (`executed_work` or `cancelled_work` via
   `on_cancel`), preserving `accepted_work == executed_work + cancelled_work + current_pending_work`.

## Concurrency, Lifecycle & Safety Matrix

| API | Owner Context | Concurrent Producer | ISR Context |
| --- | --- | --- | --- |
| `init` / `deinit` / `reset_stop` | Safe (quiescent) | Unsafe | Forbidden |
| `dispatch_direct` / `poll_one` / `poll` / `run_once` / `run` | Single owner only | Rejected (`already_running` / `recursive_entry`) | Forbidden |
| `notify` / `post` / `cancel_work` / `stop` / `shutdown` | Safe | Safe (with thread-safe `sync_ops`) | Use `*_from_isr` |
| `notify_from_isr` / `post_from_isr` | Safe | Safe | Safe iff `sync_ops.isr_supported()` |
| `register_source` / `unregister_source` / `register_timer` / `cancel_timer` | Safe (including self-unregistration in callback) | Safe (with thread-safe `sync_ops`) | Forbidden |

### Lost-Wakeup Prevention

`aeolus::executor` maintains a critical-section-protected `wait_state` (`active` -> `sleeping` ->
`woken`). Before entering `wait_ops::wait_until`, the executor checks `stop_requested` and
`has_ready_work_locked` inside the critical section and transitions to `sleeping`. Any concurrent
`notify`, `post`, `cancel_work`, `register_timer`, or `shutdown` observes `sleeping`, transitions
to `woken`, exits the critical section, and invokes `wait_ops::wake` (or `wake_from_isr`).

### Fairness & Cooperative Budgets

- Category round-robin rotates across timers, coalesced sources, and queued work on every step.
- A persistent source cursor prevents a continuously-ready source from starving other sources.
- `execution_policy::max_operations` bounds work per pass; `max_duration_ns` is a cooperative
  between-callback time budget (Aeolus never preempts a running callback).
