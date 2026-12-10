English | [日本語](review-2026-12-10-phase-a-b.ja.md)

# Review of Phase A and Phase B, 2026-12-10

Adversarial code review covering **Phase A** (`main`, `6d3e0116..88fef6ce`, 8 commits, 40 changed files) and **Phase B** (`phase-b-native-registers`, `31ff0b7a..eb1425fc`, 20 commits, 64 changed files, including re-audit of `fe957f69..eb1425fc` for `PB-I01`–`PB-I04` and `PB-m01`–`PB-m04`), together with 3-way merge compatibility between `main` (`88fef6ce`) and `phase-b-native-registers` (`eb1425fc`), against [ADR 0031](adr/0031-native-registers-and-tail-loop.md), [SPEC.md](SPEC.md) section 6, and [AGENTS.md](../AGENTS.md).

- **Summary**: Critical 0, Important 1 (`AB-I01`), Minor 7 (`AB-m01`–`AB-m07`).
- **Assessment**:
  - **Phase A (`main` `6d3e0116..88fef6ce`)**: **Approve** — zero runtime or semantic defects; 3 minor test-portability and compile-time hardening items (`AB-m02`–`AB-m04`).
  - **Phase B (`phase-b-native-registers` `31ff0b7a..eb1425fc`)**: **Ready to merge with targeted fixes** (`With fixes`) — zero runtime, codegen, or GC defects in production code; fix the false-positive regression test `AB-I01` and update `CHANGELOG` (`AB-m01`) before or during merge to `main`.
- **Verification gates executed**:
  - Phase A (`main` Release build): `builtin_dispatch_test`, `embody_alloc_test`, and `mosatest --manual docs/manual --all-tables` (`268` checked, `40` skipped, `0` failed) all passed.
  - Phase B (Release build): Core CTest suite `271/271` passed (81.6 s), `mosatest --manual docs/manual --all-tables` (`268` checked, `0` failed) passed, and `MOSA_GC_STRESS=1` passed on `native_reg_test`, `native_tail_test`, and `embody_alloc_test`.
  - Phase B (Debug + ASan/UBSan build): `181/181` runnable CTest targets passed (332.0 s, 0 memory or UB errors; `stack_deep_meta` could not run `ulimit -s 1024` only because of macOS sandbox `EPERM`).
  - Static and merge checks: All 40 Phase A files and 64 Phase B files audited mechanically for line/function limits and prohibited constructs; `git merge-tree 31ff0b7a main phase-b-native-registers` confirmed `0` conflicts.

## Summary table

| ID | Phase | Severity | Item | Where | Status |
| --- | --- | --- | --- | --- | --- |
| AB-I01 | Phase B | Important | Regression test `tl_len_3` for `PB-I01` omits `r.tail_budget` and `rt::set_reg_cont`, so `can_tail_loop` exits on `tail_budget == 0` without testing the debugger check and drops continuations when looping | `tests/cpp/native_tail_test.cpp:630-651`, `655-679` | done (`1c3ceacd`) |
| AB-m01 | Cross | Minor | `CHANGELOG.md` / `CHANGELOG.ja.md` `Unreleased` section records Phase B changes only and omits Phase A interpreter dispatch and allocation improvements | `CHANGELOG.md:8-14`, `CHANGELOG.ja.md:9-15` | done (this commit) |
| AB-m02 | Phase A | Minor | `embody_alloc_test.cpp` replaces only scalar throwing `operator new`/`delete` (missing `nothrow` and `new[]`/`delete[]`) and hardcodes `news == 1`, which fails on MSVC Debug STL (`/MTd`) | `tests/cpp/embody_alloc_test.cpp:25-39`, `161` | done (`d166a6a1`) |
| AB-m03 | Phase A | Minor | `consteval valid_builtin_specs()` does not reject `nullptr` entries in `kBuiltinHandlers[1..N-1]`, accidental `kNone` on non-control predicates, or orphan handlers | `src/machine/builtin_dispatch.cpp:446-458` | done (`b6354211`) |
| AB-m04 | Phase A | Minor | High-arity boundary tests (`16`, `32`, `UINT16_MAX`) use an uninterned user atom rather than a pre-interned builtin name, and 6 of 61 direct `builtin_*` handlers retain dead arity guards | `tests/cpp/builtin_dispatch_test.cpp:61-88`, `src/builtins/{case,char_width,format_float,term_text,write_capture}.cpp`, `src/module/qualify.cpp:105` | done (`f055b9f5`) |
| AB-m05 | Phase B | Minor | If `machine.native_unit_ptrs.push_back` throws `std::bad_alloc` after `native_units.push_back`, the two vectors permanently desynchronize across subsequent unit registrations | `src/machine/native.cpp:391-403` | done (`4edf1c94`) |
| AB-m06 | Phase B | Minor | Under an attached `DebugConsole`, flattened `Lib:G` calls inside translated non-library predicates carry `Lib` as frame module and skip the ADR 0028 boundary `DebugBox` (not exposed by CLI `mosac build`) | `src/codegen/emit_walk.cpp:134-138`, `178-181`, `src/machine/debug_box.cpp:208`, `docs/open-items.md` | done (`8b03e741`) |
| AB-m07 | Phase B | Minor | Test comments still cite `ADR 0031 Decision 4` (ADR 0031 has 3 numbered decisions), and untracked `docs/review-2026-12-10.html` remains in the Phase B worktree | `tests/cpp/native_reg_test.cpp:2-3`, `623`, `tests/cpp/codegen_test.cpp:579` | done (`3d884643`) |

---

## Important (Should Fix)

### AB-I01. `PB-I01` regression test `tl_len_3` never reaches the debugger check in `can_tail_loop` and violates the tail-loop continuation contract
- **Status**: done (`1c3ceacd`)
- **Where**: `tests/cpp/native_tail_test.cpp:630-651`, `655-679` (related: `src/machine/native.cpp:509-514`, `src/machine/internal.hpp:533-541`, `src/codegen/emit.cpp:168-178`)
- **Problem & counterexample trace**:
  1. `call_native` initializes `r.tail_budget = 0; r.tail_loop = false;` in `prepare_native_regs` (`internal.hpp:539-540`) before invoking any `NativeProc`. Code generated by `mosac` sets `r.tail_budget = rt::kTailLoopBudget;` at the top of the outer entry wrapper (`emit.cpp:169`), but handwritten `tl_len_3` (`native_tail_test.cpp:630`, added in `fe957f69`) omits this assignment.
  2. Consequently, `rt::can_tail_loop(m, r, &tl_len_3, 0)` at line 642 returns `false` unconditionally on its first line `if (regs.tail_budget == 0) return false;` (`native.cpp:510`) whether the debugger is enabled or disabled. Line 513 (`if (machine.debug_on && machine.debug.console) return false;`) is never executed; deleting line 513 leaves `check_tail_loop_yields_to_debugger_boxes` passing (false positive). Note that the test does exercise the `rt::call_goal` `direct` fix (`native.cpp:503`), only failing to exercise the `can_tail_loop` escape path it purports to test.
  3. In addition, lines 642–648 omit saving `const std::uint64_t cont = rt::frame_cont(r, frame);` before updating registers, calling `rt::set_reg_cont(r, cont);`, and resetting `r.tail_loop = false;`. If `r.tail_budget` is set and `tl_len_3` runs without the debugger on a query with a continuation (e.g. `(tl_len([a, b], [], N), N == [x, x])`), iteration 1 (entered on a heap goal frame) transitions to iteration 2 (`frame = rt::kRegFrame`) without writing `m.native_cont`, so the base case `rt::proceed(m, rt::frame_cont(r, frame))` reads stale `m.native_cont` (`kNoFrame`) and silently drops the continuation goal.
- **Fix**: Align `tl_len_3` with the generated wrapper contract (`emit.cpp:167-178`): set `r.tail_budget = rt::kTailLoopBudget;` at entry, capture `const std::uint64_t cont = rt::frame_cont(r, frame);` before overwriting registers, call `rt::set_reg_cont(r, cont);`, and clear `r.tail_loop = false;` inside the loop. First assert that an untraced query with a trailing goal (`(tl_len([a, b], [], N), N == [x, x]).`) succeeds with `g_dbg_tail_entries == 1` (proving the tail loop actually runs), then enable `trace` and assert `g_dbg_tail_entries == 3` with all Call/Exit boxes emitted.

---

## Minor (Nice to Have)

### AB-m01. `CHANGELOG.md` / `CHANGELOG.ja.md` `Unreleased` omits Phase A interpreter optimizations
- **Status**: done (this commit)
- **Where**: `CHANGELOG.md:8-14`, `CHANGELOG.ja.md:9-15` (compare `docs/bench.md:100`, `docs/bench.ja.md:102`, `README.md:77-86`)
- **Problem**: Phase A landed on `main` after `0.5.3` (`1ade48fb..88fef6ce`: O(1) `BuiltinTable` dispatch for `run_builtin` and `is_builtin_procedure`, 61 direct `builtin_*` handlers, and 16-argument stack-array staging in `embody_leaf`, cutting `mosa` `nrev` by 27.4%) and is already reflected in `docs/bench.{md,ja.md}` and `README.{md,ja.md}`, whereas `CHANGELOG.{md,ja.md}` on `phase-b-native-registers` lists only the two Phase B entries under `Unreleased`.
- **Fix**: Add a bilingual `Unreleased` bullet summarizing Phase A's `mosa` interpreter dispatch and leaf-frame optimizations when merging Phase B into `main`.

### AB-m02. Partial global `operator new`/`delete` replacement and MSVC `/MTd` fragility in `embody_alloc_test.cpp`
- **Status**: done (`d166a6a1`)
- **Where**: `tests/cpp/embody_alloc_test.cpp:25-39`, `161` (related: `CMakeLists.txt:24`)
- **Problem**:
  - Lines 25–39 replace only throwing scalar `operator new(std::size_t)` and scalar `operator delete`, omitting `std::nothrow_t` overloads and array `operator new[]` / `operator delete[]`. Because later checks run full `Machine::query` calls (`std::stable_sort` temporary buffers, etc.), any library path allocating with unreplaced `operator new(size, std::nothrow)` and freeing with replaced `operator delete` triggers `alloc-dealloc-mismatch` under Linux Clang ASan or underflows `g_live`; an accidental `new[]` inside `embody_leaf` would also go uncounted.
  - `CMakeLists.txt:24` builds MSVC Debug with `/MTd` (`_ITERATOR_DEBUG_LEVEL == 2`), where `std::vector<Cell> overflow(count)` allocates twice (one `_Container_proxy` plus the element buffer), causing `check(news == 1, ...)` at line 161 to fail with `got 2`.
- **Fix**: Forward `nothrow` scalar and all `new[]`/`delete[]` overloads (throwing, sized, `nothrow`) to the same `malloc`/`free` counter helpers, and calibrate line 161 against the measured allocation count `expected_news` of constructing one standalone `std::vector<mosa::Cell>(arity)` (`expected_news >= 1 && news == expected_news`).

### AB-m03. Strengthen `consteval valid_builtin_specs()` invariants in `builtin_dispatch.cpp`
- **Status**: done (`b6354211`)
- **Where**: `src/machine/builtin_dispatch.cpp:446-458`
- **Problem**: `valid_builtin_specs()` verifies arity bounds, handler index bounds, and `(name, arity)` uniqueness, but does not check at compile time that (1) `kBuiltinHandlers[0] == nullptr` and every slot `>= 1` is non-null (a null entry would cause UB at `run_builtin` line 507), (2) `handler == kNone` is used exclusively for the 6 control constructs with `is_proc == true`, and (3) every handler slot `>= 1` is referenced by at least one `BuiltinSpec` (no orphan enum/table slot).
- **Fix**: Add these three `consteval` checks inside `valid_builtin_specs()`.

### AB-m04. Missing high-arity tests on pre-interned builtin names and 6 residual dead arity guards in direct handlers
- **Status**: done (`f055b9f5`)
- **Where**: `tests/cpp/builtin_dispatch_test.cpp:61-88`; `src/builtins/case.cpp:38`, `src/builtins/char_width.cpp:33`, `src/builtins/format_float.cpp:123`, `src/builtins/term_text.cpp:120`, `src/builtins/write_capture.cpp:130`, `src/module/qualify.cpp:105`
- **Problem**:
  - In `check_non_builtins_and_neck`, the arity loop runs only on `user_fast_pred`, whose atom ID satisfies `name >= table.rows.size()`, short-circuiting on the left operand before testing `arity >= kBuiltinArityCap`. The right-hand guard that protects `uint16_t proc_mask` and `1u << arity` (32-bit shift UB boundary) when `name < table.rows.size()` is not exercised at `arity = 16, 32, kMaxFunctorArity, UINT16_MAX`.
  - Six of the 61 direct `builtin_*` handlers still contain unreachable `if (goal.arity != N) return false;` checks, unlike the other 55 handlers and the contract documented in `src/machine/builtin_api.hpp:5-6`.
- **Fix**: Test arities `{0, 9, 15, 16, 31, 32, kMaxFunctorArity, UINT16_MAX}` on a pre-interned builtin atom such as `"call"` in `builtin_dispatch_test.cpp`, and remove (or convert to `assert`) the 6 dead arity branches.

### AB-m05. Exception-safety gap between `native_units` and `native_unit_ptrs` in `prepare_native_unit`
- **Status**: done (`4edf1c94`)
- **Where**: `src/machine/native.cpp:391-403`
- **Problem**: Line 400 appends to `machine.native_units` (`std::deque`) before line 401 appends to `machine.native_unit_ptrs` (`std::vector`). Because `is_heap_exhaustion()` (`src/machine/heap_option.cpp:52`) catches `std::bad_alloc` and keeps the `Machine` session alive, a reallocation throw on line 401 leaves `native_units.size() == slot + 1` while `native_unit_ptrs.size() == slot`, permanently shifting `native_unit_ptrs[s]` relative to `state.slot` for every unit registered afterward.
- **Fix**: Call `machine.native_unit_ptrs.reserve(slot + 1);` before `machine.native_units.push_back(std::move(state));`.

### AB-m06. Flattened `Lib:G` calls inside translated non-library predicates skip the ADR 0028 boundary `DebugBox` when a `DebugConsole` is attached
- **Status**: done (`8b03e741`)
- **Where**: `src/codegen/emit_walk.cpp:134-138`, `178-181`, `src/machine/native.cpp:492-506`, `src/machine/debug_box.cpp:208`, `216-223`, `docs/open-items.md:77-78`
- **Problem**: Public CLI binaries produced by `mosac build` (including `--interactive` via `run_prepared_session` in `src/machine/session.cpp:613-624`) do not attach a `DebugConsole`, so end-user CLI behavior is unaffected. However, when an embedding caller or C++ test attaches `impl.debug.console` to a `Machine` with native units (the configuration targeted by `PB-I01`), `flatten_into` (`emit_walk.cpp:178-181`) strips `:` at compile time for startup-loaded library modules (`lists:member(X, [1])`) and emits a direct `GoalRef` with `module = lists`. Under `trace`, `rt::call_goal` allocates a heap frame stamped with `lists` (`Module::library == true`), which `debug_wants_box` (`debug_box.cpp:208`) suppresses via `in_library`, whereas the interpreter executes `:/2` in `user` via `run_qualify` → `debug_box_qualified` and opens one boundary `DebugBox` per ADR 0028.
- **Fix**: Document this limitation alongside the debugger notes in `docs/open-items.md` (and if `mosac build --interactive` later wires up `DebugConsole`, preserve a cross-library qualification flag on `NativeCall` so `rt::call_goal` pushes a `':'(Lib, G)` frame on `ip` when `debug_on && debug.console`).

### AB-m07. Stale `ADR 0031 Decision 4` comment references and untracked HTML file in Phase B worktree
- **Status**: done (`3d884643`)
- **Where**: `tests/cpp/native_reg_test.cpp:2-3`, `623`, `tests/cpp/codegen_test.cpp:579`, plus untracked `.worktrees/phase-b-native-registers/docs/review-2026-12-10.html`
- **Problem**: ADR 0031 (EN/JA) consolidates its `Decision` section into 3 numbered items (`1.`–`3.`) to satisfy the 3-line ADR rule, leaving `Decisions 1–4` / `Decision 4` in three test comments out of sync. The Phase B worktree also contains an untracked snapshot file `docs/review-2026-12-10.html`.
- **Fix**: Update the three comments to `Decisions 1–3` / `Decision 3` and remove the untracked `.html` file before merging.

---

## Re-Audit of Prior Phase B Fixes (`fe957f69..eb1425fc`)

- **`PB-I01` (`fe957f69`)**: Production fix in `src/machine/native.cpp:503-506` (`direct` check suppressing `native_next` when `debug_on && debug.console`) is sound, and `check_debugger_traces_native_to_native_calls` in `native_reg_test.cpp:742-770` properly verifies non-tail native-to-native Call/Exit/Redo ports. Only the self-tail companion test `tl_len_3` needs the `AB-I01` fix above.
- **`PB-I02` (`002c0c01`)**: Append-only `prepare_native_unit` (`std::deque<rt::UnitState>` + `native_unit_ptrs`) and reverse scan in `rt::regs` completely eliminate in-place `UnitState` overwrite UB across same-`UnitTag*` re-installations (verified under ASan; minor `reserve` hardening noted in `AB-m05`).
- **`PB-I03` (`11260ec5`)**: `BundledLibrary` now deep-copies `NativeUnit` strings, `entries`, `atoms`, `calls`, and `dispatches` into `std::deque`-owned storage (`native_library.cpp:27-79`), eliminating dangling `std::span` lifetime hazards regardless of caller storage duration.
- **`PB-I04` (`66747ea4`)**: `rt::frame_cut` is cleanly restricted to `Ctrl::Native` continuation frames (`words[frame] == 0`) with matching `assert` checks and a dedicated multi-step resume test (`cut_outer`/`cut_mid`/`cut_choice` in `native_tail_test.cpp`).
- **`PB-m01`–`PB-m04` (`4fc1b75e`, `c35345a6`, `2059fd6d`)**: All four fixes (`clear_native_call` in `close_cleanups`/`run_abort_cleanups` + `native_pred` reset in `drop_run`, debug `assert` guards in `runtime.hpp`, `Pick::Native` comment update, and post-`apply_imports` `attach_bundled_library` in `load_use.cpp`) are verified sound.

## Verified Strengths, `AGENTS.md` Compliance & Merge Compatibility

- **Phase A architecture & GC safety**: Exact parity across all 180 built-in procedures, `^^/1` non-builtin hook (`Skip` fallthrough and `M:'^^'(X)` qualification), `:-/1,2` (`neck_static`), 6 control constructs (`slot == 0`), and 9 internal `$...` predicates (including `named_as` error `Context` preservation on `$once/1` and `$not/1`). Because `Heap` reserves a fixed virtual `AddressRange` and only commits pages during `embody_leaf` (never relocating cells outside `run_loop` GC safe points), stack-staging `<= 16` `Cell` handles in `std::array<Cell, 16>` is 100% GC-safe, preserves `@<` anonymous-variable ordering and `SharedTable` structural sharing, leaks nothing on `ResourceLimit("heap_limit")`, and reduces C++ stack pressure under 1 MiB small-stack limits.
- **Phase B register invariant, spill closure & GC**: Trampoline invariant `native_reg_active == (ip == rt::kRegFrame)` (`engine.cpp:370`) holds across every consumption, reset, and exception path. All 5 spill boundaries (`push_alternative`, `interpret_clause`, `settle_cleanups`, `park_exec`, `load_once`) preserve semantics, `Impl::native_regs` reuse is non-reentrant on the C++ stack (`call_native` returns immediately before any nested `run_loop`), `visit_roots` scans `native_args[0..native_arity)` so dead upper registers never retain garbage, and `Ctrl::Native` 10-bit packed unit slots plus the `WordKind::Raw` extended slot word (`slot >= 1023`) survive sliding GC compaction intact.
- **Phase B codegen, ICF resilience & H-05**: `always_pushes_choice` matches `_call` `push_alternative` emission (`native.cpp:357-365`, `emit_dispatch.cpp:148-169`), `emit_self_tail_call` stages arguments in locals before mutating registers (`emit_body.cpp:93-109`), linker ICF across identical C++ bodies is neutralized by definition-site `PredKey` stamping and dual `proc`/`unit` checks in `can_tail_loop`, and H-05 logical update view holds across multi-hop `reexport` and `as` alias chains.
- **`AGENTS.md` & 3-way merge audit**: Across all 40 Phase A files and 64 Phase B files, 0 files exceed 800 lines (max 772 lines in `tests/cpp/native_reg_test.cpp`), 0 functions exceed 60 lines (max 58 lines in `src/machine/choice.cpp:backtrack`), 0 prohibited C++ constructs appear, [ADR 0031](adr/0031-native-registers-and-tail-loop.md) keeps all 4 sections <= 3 lines (EN and JA), `docs/STATUS.md` is 10 lines on both branches, interpreter/`mosac` agreement is `7,416/7,416` (`100.0%`), and 3-way merge between `main` (`88fef6ce`) and `phase-b-native-registers` (`eb1425fc`) produces `0` conflicts (the only shared files, `src/codegen/emit.cpp` and `src/machine/internal.hpp`, touch non-overlapping comment lines >50 lines apart).
