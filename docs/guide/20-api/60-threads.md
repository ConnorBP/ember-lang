# Threads (`ext_thread`)

The optional `thread` extension exposes cooperative in-context OS threads to scripts running in hosts that explicitly initialize it (it is **not** enabled in the sandboxed Ember Pocket console).

## Signatures

| Function | Description |
|---|---|
| `thread_spawn(entry: fn(i64) -> i64, arg: i64) -> i64` | Spawns a worker running `entry(arg)` and returns a generation-tagged handle (`0` on failure). |
| `thread_join(handle: i64) -> i64` | Waits for the worker to finish and returns its result, `TRAP_SENTINEL` if it trapped, or `0` on invalid/duplicate/self join. |
| `thread_trap_reason(handle: i64) -> i64` | Reads the trap reason code recorded by the worker (safe to call after `thread_join`). |

`thread_spawn` requires a recorded function handle signature matching exactly `fn(i64) -> i64`. Cross-module handles are rejected.

## Legacy Worker Serialization

In legacy (shared-context) mode (`thread_init(ctx, dispatch_base, slot_count)`), the host's single `context_t` is shared across the caller and every spawned worker:

- **One script runs at a time:** `ctx->call_mutex` serializes execution. A worker spawned by `thread_spawn` blocks on `ctx->call_mutex` until the caller yields the lock.
- **How `thread_join` avoids deadlock:** before waiting on the worker's completion condition variable, `thread_join` snapshots the caller's per-stack execution state (`catch_depth`, trap checkpoint, call depth/limit, GC shadow-stack chain head, and `last_error`) into a fixed stack struct (`ContextSwitchState`), publishes the caller's GC chain on `ctx->gc_blocked_joiners`, releases `ctx->call_mutex`, waits and joins the thread, re-acquires `ctx->call_mutex`, unlinks the blocked-joiner node, and restores the caller's state.
- **Shared budget:** the execution budget is shared across threads and is not restored across `thread_join`.
- **Because execution is serialized**, legacy workers do **not** run script instructions in parallel with the caller; use them to isolate blocking work or structure concurrent state machines against `ext_sync` atomics/queues. A self-join returns `0` immediately rather than deadlocking.
- **Livelock caveat:** because `ctx->call_mutex` is non-FIFO, a busy-looping worker that repeatedly releases and re-acquires the lock can starve other threads waiting on the same context.

## Keyed Per-Runtime Threads

In keyed mode (`thread_init_keyed(inst)`), each worker owns its own `context_t` and captures a `std::shared_ptr<ModuleInstance>` for lifetime safety, so `thread_join` does not release or re-acquire a shared `call_mutex`. Keyed thread execution is currently supported only on GNU x86-64 non-Linux targets with a valid keyed dispatch record and recorded entry shapes; elsewhere `thread_init_keyed` returns `false` and the natives fail closed.

## Reset and Cleanup

Hosts call `ext_thread::thread_reset()` when tearing down a script store. It snapshots joinable worker slots under `g_setup_mutex` (marking slots not already claimed by `thread_join`), releases the lock, and joins every non-self worker before returning (detaching only if called from the worker thread itself). Hosts should call `thread_reset()` before freeing executable JIT pages or destroying the `context_t`.
