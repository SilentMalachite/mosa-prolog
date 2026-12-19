English | [日本語](0031-native-registers-and-tail-loop.ja.md)

Status: Approved (2026-12-08; amends ADR 0009 calling convention for native-to-native calls and ADR 0010 root set). Amended by ADR 0032 (2026-12-19).

## Context

Under ADR 0009, every native-to-native `rt::call_goal` allocated a heap goal frame (`kFrameHead + arity` words) even on deterministic tail-recursive calls, causing avoidable heap growth and GC cycles.
Every activation also scanned `Impl::native_units` linearly via `rt::regs(m, kUnit)` through a `<proc>_run` wrapper, and self-tail-recursive predicates returned through `run_loop` on every step instead of looping locally.

## Decision

1. O(1) unit resolution: `Impl::native_units` becomes `std::deque<rt::UnitState>` with a flat `native_unit_ptrs` lookup array so `const rt::UnitState*` stays valid across runtime `use_module` loads; `Predicate`, `rt::NativeCall`, `Entry`, and `Impl::native_next_unit` store `UnitState*`, `Ctrl::Native` word 1 bits 53..62 pack the pre-shifted unit slot (sentinel `kNativeUnitUnknown = 0x3FFU` appends one raw unit-slot word to the frame), and `call_native`/`resume_native`/`redo_native` reuse `Impl::native_regs` to pass `rt::Regs&` directly to `NativeProc(Machine::Impl&, Regs&, uint64_t, uint32_t)`.
2. Fixed argument registers & spill boundaries: `Machine::Impl` holds 16 argument registers (`native_args[16]`, `native_arity`, `native_name`, `native_module`, `native_cont`, `native_cut`, `native_reg_active`); for attached calls with `arity <= 16` (`kMaxRegArgs`), matching `args.size() == callee.arity`, `!prefers_heap` (predicates that do not always push a choice point in `_call`), inactive debugger, and empty `pending_cleanups`, `rt::call_goal` sets `ip = rt::kRegFrame` with zero heap allocation, spilling once to a standard heap goal frame at `rt::push_alternative` (before `entry.heap_mark`), `rt::interpret_clause`, `settle_cleanups`, `park_exec`, and `load_once` (before `heap_base`; word 2 stores the callee's cut barrier, which user predicates never read).
3. GC roots & bounded self-tail loop: `visit_roots` scans `native_args[0..native_arity)` and `native_cont` only when `native_reg_active` is true (`Marker::frame` skips `kRegFrame`), while `step`, `drop_run`, `backtrack`, `propagate_throw`, `run_aborted`, `settle_cleanups`, `park_exec`, `load_once`, and the `run_loop` halt/abort exit clear `native_reg_active`; when `!kTrace`, `!always_pushes_choice`, and a true tail call targets the same predicate (`arity <= 16`), generated code evaluates args/cont to locals, checks `rt::can_tail_loop` (`tail_budget > 0`, GC threshold, flags/cleanups/debugger, matching `self` proc/unit and non-`prefers_heap` callee; updates metadata and `cut`), and loops up to `kTailLoopBudget = 64` times without `goto` before falling back to `rt::call_goal`.

## Rejected alternatives

Heap-allocating frames only when a choice point exists at compile time: misses cross-predicate non-determinism and runtime `detach_native`/`interpret_clause` fallbacks unless every call site spills uniformly at runtime boundaries.
Unbounded self-tail loops or `goto` inside generated C++: violates bounded native stack / safe-point GC / `abort_now` responsiveness (ADR 0010, 0011) and ADR 0009's ban on `goto` in generated code.
Scanning `native_units` with a hash table per call: still requires a lookup per step instead of passing an already resolved `Regs&` and stable `UnitState*`.

## Consequences

Deterministic native-to-native calls (`arity <= 16`) allocate zero goal-frame words, `rt::regs` disappears from hot paths, and self-tail-recursive predicates run up to 64 iterations per `run_loop` dispatch while preserving GC safety, `setup_call_cleanup/3` cleanups, debugger tracing (`kTrace`), and logical update view (`detach_native`).
Calls with `arity >= 17`, cross-module imports, built-ins, unattached/dynamic predicates, active debugger, or `pending_cleanups` use standard heap goal frames transparently.
ADR 0009 (Status & calling convention), ADR 0010 (GC root set), and SPEC section 6 (`Execution model`, `Heap & GC`) are amended to reference this ADR; verified by `native_reg_test`, `native_tail_test`, `codegen_test`, `MOSA_GC_STRESS`, ASan/UBSan, and `mosatest --diff`.
