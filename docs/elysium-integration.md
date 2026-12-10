# Elysium OS Integration Boundary

Aeolus is designed to serve as an internal building block inside Elysium OS (both in selected
kernel execution contexts and in protected Elysium applications) without introducing any circular
dependency between Aeolus and Elysium.

## Ownership Boundaries

- **Elysium OS owns**: task scheduling, preemption, memory protection, kernel notification
  delivery, and context switching.
- **Aeolus owns**: local handler registration, direct dispatch, coalescing readiness, bounded
  deferred work, logical deadlines, and execution fairness/budgets.
- **Aether**: IPC transport and typed communication (not required by Aeolus).
- **Ouroboros**: external data retention / ring buffers (not required by Aeolus).
- **Chronos**: monotonic clock and alarm supply via `aeolus::clock_ops` (not required by Aeolus).
- **Hephaestus**: hardware peripheral/interrupt mechanisms (not required by Aeolus).

## Integration Modes (`aeolus/adapters/elysium_contract.hpp`)

1. **Direct Native Notification Bypass**:
   `aeolus::elysium::integration_boundary::deliver_native_bypass()` allows the Elysium kernel to
   deliver native notifications directly to a handler without instantiating an `aeolus::executor`.
2. **Direct-to-Executor Dispatch**:
   `deliver_direct(exec, source_id, events)` routes an already-delivered kernel notification
   straight into `executor::dispatch_direct()` with zero intermediate queue or syscall.
3. **Incremental Bounded Kernel Stepping**:
   `step_bounded(exec, max_ops, max_duration_ns)` runs a bounded number of deferred operations
   from an existing kernel or service context without requiring a blocking `run()` loop.

## Context Validation Rules

`integration_boundary::make_executor_config()` explicitly rejects unsupported configurations:

- `execution_context::interrupt_handler` cannot own or initialize an executor (`status::unsupported`).
- `execution_context::privileged_kernel` requires `sync_ops.isr_supported() == true` (`status::unsupported` otherwise).
- `execution_context::unprivileged_app` uses app-level `sync_ops` and rejects `*_from_isr` calls.
