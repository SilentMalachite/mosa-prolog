English | [日本語](review-2026-12-12-phase-a-b-round5.ja.md)

# Review of the Round 4 Follow-up Fixes and Full Re-audit for Phase A and Phase B, 2026-12-12 (Round 5)

Review of the commits made after [review-2026-12-11-phase-a-b-round4.md](review-2026-12-11-phase-a-b-round4.md) was closed (`9719f694..9519a8c0`: `79b029cb`, `55c8238e`, `e24837df`, `ca885c1b`, `7ac5509f`, `9519a8c0`), together with a full re-audit of Phase A and Phase B (`6d3e0116..9519a8c0`, 113 files) against [ADR 0031](adr/0031-native-registers-and-tail-loop.md), [SPEC.md](SPEC.md) section 6, and [AGENTS.md](../AGENTS.md).

- **Verdict**: **Approve**. Critical 0, Important 0, Minor 3 (`AB6-m01`–`AB6-m03`).
- **What was verified**:
  - **Phase A (`e24837df` and full diff)**: `valid_builtin_specs()` uses an open-addressing FNV-1a table (`seen` size `2 * N = 362`, load factor `0.5`) with explicit operator precedence, unsigned promotion, bounded probing, and exact `(arity, name)` collision checks; all 180 built-in procedures, 61 direct `builtin_*` handlers, `^^/1` non-built-in hook, `:-/1,2` `neck_static`, 9 internal `$...` built-ins, and 16-argument stack staging in `embody_leaf` preserve semantics, heap allocation order, GC safety, and `ResourceLimit("heap_limit")` exception safety.
  - **Phase B (`ca885c1b`, `7ac5509f`, and full diff)**: Computing `allow_tail_loop` once per predicate in `emit_predicate` is logically equivalent to the per-call check with no boolean inversion at any call site; reusing an immutable bundled library's `UnitState` via `state.bundled == &unit` in `attach_bundled_library` is safe across failed parent loads because `BundledLibrary` owns deep copies in a process-lifetime `std::deque`, `AtomTable` is append-only across `reject_load`, `rollback_preds` detaches erased predicates, and `attach_native_unit` refreshes incoming and outgoing `NativeCall` slots.
  - **Release & Debug + ASan/UBSan test gates**:
    - Release (`build`): 0 compiler warnings, 283/283 core CTest targets (excluding `diff` and small-stack tests where the review sandbox blocks `ulimit -s`), 9/9 scale tests, `MOSA_GC_STRESS=1` unit tests, `mosatest --diff tests/pl` (4,223/4,223 agreement, 0 differences), `mosatest --suite tests/conformance` (ISO 2317/2334, library 600/605), and `mosatest --manual docs/manual --all-tables` (268 checked, 40 skipped, 0 failed).
    - Debug + ASan/UBSan (`build-asan`): 0 compiler warnings, 11/11 focused targets (`builtin_dispatch`, `embody_alloc`, `native`, `native_reg`, `native_tail`, `native_reattach`, `codegen`, `choice_exit`, `portray_halt`, `debugger`, `diff_codegen_smoke`), plus 7 focused targets and `diff_codegen_smoke` under `MOSA_GC_STRESS=1`.
  - **Mutation & generated-code checks** (source restored afterward):
    - Disabling the outgoing `state.calls` resolution loop in `attach_unit` (`src/machine/native.cpp:185-190`) causes `native_reattach` to fail on both initial attach and reused bundled `UnitState` retry after `AB6-m02`.
    - Inspecting generated `u0_0.cpp` from `diff_codegen_smoke` after `AB6-m01` confirms direct emission of `rt::push_soft`, `rt::soft_commit`, and `kCalls` entries for `sm_choice`, `sm_meta_choice`, `sm_keyed`, and `sm_soft`.
  - **Static `AGENTS.md` audit**: 0 files > 800 lines, 0 functions > 60 lines, 0 forbidden constructs, bilingual document pairs synchronized, ADR 0031 sections within 3 lines each, and `STATUS.md` within 15 lines.

## Summary Table

| ID | Phase | Severity | Item | Where | Status |
| --- | --- | --- | --- | --- | --- |
| AB6-m01 | Phase B | Minor | `diff_codegen_smoke` passes compound and choice goals to `findall/3` as data terms, bypassing generated `push_soft`/`soft_commit` and direct `prefers_heap` `call_goal` paths | `tests/mosac/diff_smoke/smoke.pl:32-53` | done (`15057310`) |
| AB6-m02 | Phase B | Minor | Bundled unit reuse test registers an empty outgoing `calls` span and does not verify outgoing `state.calls` clearing and rebinding on the reused `UnitState` | `tests/cpp/native_reattach_test.cpp:84-158` | done (`f7478b4f`) |
| AB6-m03 | Phase A/B | Minor | Commits `e24837df..9519a8c0` have no bilingual Round 5 review document or item ID trace | `docs/STATUS.md:7-8`, commits `e24837df..9519a8c0` | done (this commit) |

---

### AB6-m01. `diff_codegen_smoke` wraps goals in `findall/3` data terms

- **Status**: done (`15057310`)
- **Where**: `tests/mosac/diff_smoke/smoke.pl:32-53`
- **Problem**:
  1. `sm_soft(L) :- findall(X, ((X = 1 ; X = 2) *-> true ; X = 3), L).` compiles the second argument of `findall/3` as a heap data term via `rt::put_struct`, so generated C++ emits neither `rt::push_soft` nor `rt::soft_commit` despite the comment at line 36, executing `*->` through the interpreter instead.
  2. `sm_heap_choice` and `sm_meta_heap` also pass `sm_choice(7, R)` and `sm_meta_choice(sm_ok, R)` inside `findall/3`, omitting both predicates from `kCalls` and skipping the native-to-native `callee.prefers_heap` direct heap-frame path in `rt::call_goal`.
- **Fix**: Compile `*->` inside a standalone predicate `sm_soft/2` (covering both commit and `else` branches), call `sm_choice/2` and `sm_meta_choice/2` directly as `test/3` goals so `$mosa_diff_goal` invokes them via `rt::call_goal`, and add `sm_keyed/2` called with an unbound first argument to exercise `kRegFrame` spill in `rt::push_alternative` and `redo_native` backtracking.

### AB6-m02. Bundled `UnitState` reuse test leaves outgoing `state.calls` empty

- **Status**: done (`f7478b4f`)
- **Where**: `tests/cpp/native_reattach_test.cpp:84-158` (`check_failed_bundled_load_detaches_erased_preds`)
- **Problem**: `rb_ghost_lib` is registered with an empty `calls` span (`{}`). While caller-side incoming `native_units[0].calls` rebinding is checked, clearing and rebinding of outgoing `state.calls` on the reused bundled `UnitState` (`native_units[1].calls`, refreshed by `attach_unit` in `src/machine/native.cpp:185-190`) is not verified and would pass even if `rt::call_goal` fell back to the interpreter.
- **Fix**: Give `rb_ghost_lib` outgoing `NativeCallee` entries to both an internal bundled helper (`rb_ghost_mod:rb_helper/1`) and a pre-existing caller-unit predicate (`user:rb_caller_ok/1`), assert that rollback clears the internal outgoing slot to `nullptr`, and verify on retry that both outgoing `NativeCall` entries rebind and execute natively.

### AB6-m03. Traceability of commits `e24837df..9519a8c0`

- **Status**: done (this commit)
- **Where**: `docs/STATUS.md:7-8`, commits `e24837df..9519a8c0`
- **Problem**: Like `AB5-m05` in Round 4, the three maintenance commits summarized in `9519a8c0` had no bilingual `docs/review-*.md` record, so rotating `STATUS.md` (15-line cap) would drop their audit history.
- **Fix**: Record the trace of `e24837df..9519a8c0` and the `AB6-*` follow-up hashes in this bilingual Round 5 review document.
- **Trace of `e24837df..9519a8c0`**:
  1. Lightweight `consteval` duplicate check in `valid_builtin_specs()` using open-addressing FNV-1a (`seen` table) to stay well below Clang constexpr step limits: `e24837df`.
  2. Predicate-level `allow_tail_loop` gating in `emit_predicate` so `always_pushes_choice` is not re-scanned per tail call: `ca885c1b`.
  3. Reuse of an immutable bundled library's `UnitState` (`UnitState::bundled`) across retries of failed parent loads: `7ac5509f` (test coverage expanded in `AB6-m02`, `f7478b4f`).
  4. `STATUS.md` summary of the three review maintenance commits and verification runs: `9519a8c0`.
