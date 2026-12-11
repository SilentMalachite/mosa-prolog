English | [日本語](review-2026-12-11-phase-a-b.ja.md)

# Post-Merge Adversarial Review of Phase A and Phase B, 2026-12-11

Post-merge code review of integrated **Phase A** (interpreter `BuiltinTable` dispatch and `embody_leaf` stack staging) and **Phase B** ([ADR 0031](adr/0031-native-registers-and-tail-loop.md): O(1) unit resolution, 16-argument register frames, and bounded self-tail loops) on `main` (`6d3e0116..2aa09cbc`, 95 changed files), audited against [ADR 0031](adr/0031-native-registers-and-tail-loop.md), [ADR 0009](adr/0009-native-code.md), [ADR 0010](adr/0010-gc-heap-growth.md), [ADR 0016](adr/0016-call-cleanup.md), [ADR 0028](adr/0028-debugger-box.md), [SPEC.md](SPEC.md) section 6, and [AGENTS.md](../AGENTS.md).

- **Conclusion & Verdict**:
  - **Findings**: Critical 0, Important 1 (`AB2-I01`), Minor 5 (`AB2-m01`–`AB2-m05`).
  - **Phase A (`mosa` interpreter dispatch & `embody_leaf`)**: **Approve** — zero defects across all 180 built-in procedures, control constructs, hooks, and leaf-frame allocation paths.
  - **Phase B (`mosac` native registers & bounded self-tail loops)**: **Approve with targeted fixes (`With fixes`)** — every `mosac`-emitted code path, register/spill boundary, GC root scan, and H-05 logical update view path is sound, as are all 16 fixes from the prior reviews. One Important memory-safety and GC-invariant defect (`AB2-I01`) remains on the handwritten C++ `rt::call_goal` arity-mismatch fallback path and should be fixed before the next release.

Relationship to the 2026-12-10 reviews: [review-2026-12-10.md](review-2026-12-10.md) (`PB-I01`–`PB-I04`, `PB-m01`–`PB-m04`) and [review-2026-12-10-phase-a-b.md](review-2026-12-10-phase-a-b.md) (`AB-I01`, `AB-m01`–`AB-m07`) audited the two branches prior to merge. Commit `2aa09cbc` merged Phase B into `main` and resolved all 16 prior items. This audit inspects the merged `main` tree from scratch, verifies all 16 closures, and drills into C++ runtime entry points reachable by handwritten callers and embedding hosts.

## Summary Table — Only One Handwritten C++ Boundary Defect Requires a Production Fix

| ID | Phase | Severity | Item | Where | Status |
| --- | --- | --- | --- | --- | --- |
| AB2-I01 | Phase B | Important | `rt::call_goal` stamps `callee.arity` and schedules `callee.proc` on a frame sized for `args.size()` when `args.size() != callee.arity`, causing OOB heap reads or GC frame-mark corruption; `native_tail_test` masks it via `drop_run` without `run_loop` | `src/machine/native.cpp:475-509`, `tests/cpp/native_tail_test.cpp:129-130`, `162-169` | done (`473d5cce`) |
| AB2-m01 | Phase B | Minor | Heap branches of `rt::arg` and `rt::frame_module` lack `words[frame] != 0` / arity debug `assert`s, and `rt::call_goal` / `rt::interpret_clause` index `regs.unit` without null or bounds `assert`s | `include/mosa/runtime.hpp:182-189`, `215-219`, `src/machine/native.cpp:477`, `551` | done (`2f533306`) |
| AB2-m02 | Phase B | Minor | In-place `attach` over an already-attached predicate (empty-source C++ `install_unit` overlay) overwrites `native`/`native_unit` without `hold_native_scans`, orphaning open `Pick::Native` choice points from `scan_log` | `src/machine/native.cpp:152-168`, `236-251` | done (`da78e445`) |
| AB2-m03 | Phase B | Minor | `native_tail_test` links `mosa_lib` both before and transitively after `mosa_pl_lists`, triggering `ld: warning: ignoring duplicate libraries: 'libmosa.a'` on Apple `ld` | `tests/tests.cmake:549`, `CMakeLists.txt:265-266` | done (`fb566465`) |
| AB2-m04 | Phase B | Minor | Three Phase B C++ test files (`777`, `772`, `750` lines) exceed the 749-line split threshold tracked for `lgt_exec.cpp` in `STATUS.md` and `open-items.md` | `tests/cpp/native_tail_test.cpp`, `tests/cpp/native_reg_test.cpp`, `tests/cpp/native_test.cpp`, `docs/open-items.md:103` | done (`37300b8b`) |
| AB2-m05 | Docs | Minor | Unbackticked `operator new[](...)` / `operator delete[](...)` signatures in the 2026-12-10 fix plan parse as 9 broken relative Markdown links | `docs/superpowers/plans/2026-12-10-phase-a-b-review-fixes.md` | done (this commit) |

---

## Important — `rt::call_goal` Builds a Corrupt Heap Frame on Arity Mismatch

### AB2-I01. `rt::call_goal` mismatches allocated word count against header arity and `native_next` dispatch when `args.size() != callee.arity`, masked by a false-positive test

- **Status**: done (`473d5cce`)
- **Where**: `src/machine/native.cpp:475-509` (specifically lines `480`, `494`, `497`, `505-508`), `tests/cpp/native_tail_test.cpp:114-118`, `129-130`, `162-169` (related: `src/machine/gc_mark.cpp:123-124`, `137`, `146`, `src/machine/choice.cpp:168`, `src/machine/debug_box.cpp:68`, `include/mosa/runtime.hpp:237`)
- **Note on `mosac` impact**: `mosac` codegen statically derives `NativeCallee::arity` from each call site's argument vector, so compiler-generated units always satisfy `args.size() == callee.arity`. The defect affects handwritten C++ `NativeUnit` callers — an API surface explicitly supported and tested by `check_always_choice_prefers_heap_and_arity_guard`.
- **Problem & counterexample trace**:
  1. Line 480 guards the register fast path with `args.size() == callee.arity`, intentionally routing mismatched handwritten calls to the heap-frame fallback at lines 494–508.
  2. Line 494 allocates `kFrameHead + args.size()` words (`at = machine.heap.allocate_words(4 + args.size())`), yet line 497 stamps `callee.arity` rather than `args.size()` into the goal header (`words[1] = pack_goal_word(callee.arity, callee.module)`). Worse, line 505 computes `direct = callee.proc != nullptr && !(machine.debug_on && machine.debug.console)` without requiring `args.size() == callee.arity`, setting `machine.native_next = callee.proc`.
  3. **Under-allocation (`args.size() < callee.arity`, e.g., the test's 1-argument call to `det/2`)**: `allocate_words(5)` reserves `words[at..at+4]`, while `words[1]` claims arity 2 (`words[at..at+5]`) and `native_next` dispatches straight into the 2-argument `NativeProc`:
     - Any 2-argument `NativeProc` reading `rt::arg(r, frame, 1)` (such as `bind42_proc` at `native_tail_test.cpp:173`, `enter_clause` at `choice.cpp:168`, or `copy_frame` at `debug_box.cpp:68` under `trace`) reads `heap[at + 5]` past `heap.size()`. Because `Heap` backs uncommitted tail pages with `PROT_NONE` (`src/core/heap.cpp`), `at + 5 == committed_words_` crashes immediately with `SIGSEGV`; mid-page, it reads stale or uninitialized memory as a live `Cell`.
     - If another frame is allocated at `at + 5` before a GC safe point (for instance, `settle_cleanups` chaining a cleanup frame at `at + 5` whose `words[at + 5]` is `0`), `Marker::mark_frame(at)` (`gc_mark.cpp:137, 146`) reads `count = goal_word_arity(info) == 2` and stamps `marks_[at + 5] = WordKind::Cell`. When `Marker::drain()` later visits the frame at `at + 5`, `mark_frame(at + 5)` sees `marked(at + 5) == true` (`gc_mark.cpp:124`) and returns immediately without marking its `ExtrasIndex`, variables, or continuation chain, causing sliding compaction to drop live frames.
  4. **Over-allocation (`args.size() > callee.arity`)**: Trailing arguments `args[callee.arity .. args.size() - 1]` are never marked by `Marker::mark_frame`, leaving dangling pointers after compaction, and `args.size() > kMaxFunctorArity` lacks the `throw ResourceLimit("heap_limit")` guard enforced by `rt::put_struct` (`runtime.hpp:237`).
  5. **Why the existing test missed it**: In `native_tail_test.cpp:162-168`, `guard_proc` (`lines 114-118`) never reads `rt::arg(r, frame, 1)`, and line 168 calls `mosa::drop_run(impl)` without ever calling `mosa::run_loop(impl)` or `collect_garbage(impl)`.
- **Fix**:
  - In `rt::call_goal` (`src/machine/native.cpp:475-509`), guard `if (args.size() > kMaxFunctorArity) throw ResourceLimit("heap_limit");`, write the actual argument count `const auto arity = static_cast<std::uint16_t>(args.size());` into `words[1] = pack_goal_word(arity, callee.module);`, and gate `direct` on `args.size() == callee.arity`:
    ```cpp
    const bool direct = callee.proc != nullptr && args.size() == callee.arity &&
                        !(machine.debug_on && machine.debug.console);
    ```
    A mismatched call then produces a self-consistent `callee.module:callee.name/arity` heap goal frame and falls through `step` → `enter_user` (raising ISO `existence_error(procedure, det/1)` when `det/1` is undefined).
  - Strengthen `check_always_choice_prefers_heap_and_arity_guard` (`tests/cpp/native_tail_test.cpp:162-169`) so `det/2`'s handler reads both arguments, trigger GC while the mismatched frame sits on `ip`, and run `mosa::run_loop(impl)` to assert `StopKind::Exception` (`existence_error(procedure, det/1)`).

---

## Minor — Defensive Assertions, Empty-Source Re-Attach, Linker Warning, and File Headroom

### AB2-m01. Asymmetric debug `assert`s in `include/mosa/runtime.hpp` and unchecked `regs.unit` indexing in `src/machine/native.cpp`

- **Status**: done (`2f533306`)
- **Where**: `include/mosa/runtime.hpp:182-189`, `215-219`; `src/machine/native.cpp:477`, `551`
- **Problem**: `PB-m02` (`c35345a6`) added `assert(regs.words[frame] == 0)` to `Ctrl::Native`-only accessors `rt::var` and `rt::frame_cut`, but the goal-frame-only heap branches of `rt::arg` (`runtime.hpp:187-188`) and `rt::frame_module` (`runtime.hpp:217-218`) omit `regs.words[frame] != 0` (and `index < goal_word_arity(regs.words[frame + 1])` in `rt::arg`), allowing an accidental `rt::arg(r, frame, 0)` on a continuation frame to read the raw `NativeProc` pointer at `words[frame + 4]` as a `Cell`. Likewise, `rt::can_tail_loop` and `rt::lookup_dispatch` check `regs.unit != nullptr` and vector bounds, whereas `rt::call_goal` (`native.cpp:477`) and `rt::interpret_clause` (`native.cpp:551`) dereference `regs.unit` unchecked even though `rt::regs` returns `unit == nullptr` for unregistered tags (`native.cpp:438`).
- **Fix**: Assert `regs.words[frame] != 0 && index < goal_word_arity(regs.words[frame + 1])` in `rt::arg`, `regs.words[frame] != 0` in `rt::frame_module`, `regs.unit != nullptr && number < regs.unit->calls.size()` in `rt::call_goal`, and `regs.unit != nullptr && entry < regs.unit->entries.size()` in `rt::interpret_clause`.

### AB2-m02. In-place `attach` over an already-attached predicate skips `hold_native_scans`

- **Status**: done (`da78e445`)
- **Where**: `src/machine/native.cpp:152-168`, `236-251`
- **Problem**: Standard `mosac` loads pass non-empty `unit.source` through `load_source` → `take_over` → `detach_native` before `attach_unit`, recording parked choice points in `scan_log`. However, if an embedding C++ caller installs an overlay unit with `unit.source == ""` and a matching fingerprint onto a predicate already attached to an earlier unit `U1` while a `U1` `Pick::Native` choice point `E1` is parked (`cursor == kNoClause`), `attach` overwrites `predicate.native` and `predicate.native_unit` directly. A later `detach_native` then rejects `E1` in `clause_alternative` (`entry.native_unit != predicate.native_unit`), omitting `E1` from `scan_log` so `retire_clauses` can sweep unread fallback clauses of `E1`.
- **Fix**: At the start of `attach` (`src/machine/native.cpp:152`), call `if (predicate.native != nullptr) hold_native_scans(machine, predicate);` before overwriting `predicate.native` and `predicate.native_unit`.

### AB2-m03. Duplicate `libmosa.a` link argument emits an Apple `ld` warning on `native_tail_test`

- **Status**: done (`fb566465`)
- **Where**: `tests/tests.cmake:549`, `CMakeLists.txt:265-266`
- **Problem**: `mosa_pl_lists` links `PRIVATE mosa_lib` (`CMakeLists.txt:266`), so CMake appends `$<LINK_ONLY:mosa_lib>` after `pl/libmosa_pl_lists.a`. Because `tests/tests.cmake:549` specifies `PRIVATE mosa_lib mosa_pl_lists`, the linker command passes `libmosa.a pl/libmosa_pl_lists.a libmosa.a`, producing `ld: warning: ignoring duplicate libraries: 'libmosa.a'` in both Release and ASan builds.
- **Fix**: Reorder `tests/tests.cmake:549` to `target_link_libraries(native_tail_test PRIVATE mosa_pl_lists mosa_lib)` so `mosa_lib`'s public include/warning usage requirements remain active while CMake deduplicates `libmosa.a` cleanly.

### AB2-m04. Three native C++ test files (`777`, `772`, `750` lines) approach the 800-line hard limit

- **Status**: done (`37300b8b`)
- **Where**: `tests/cpp/native_tail_test.cpp` (777 lines), `tests/cpp/native_reg_test.cpp` (772 lines), `tests/cpp/native_test.cpp` (750 lines); `docs/STATUS.md:9`, `docs/open-items.md:103`
- **Problem**: [AGENTS.md](../AGENTS.md) enforces an 800-line ceiling per file. [STATUS.md](STATUS.md) and [open-items.md](open-items.md) track `src/machine/lgt_exec.cpp` at 749 lines under "Split before next edit", whereas `native_tail_test.cpp` (777 lines) has only 23 lines of headroom — adding the regression test for `AB2-I01` will cross 800 lines unless split first.
- **Fix**: Record `native_tail_test.cpp`, `native_reg_test.cpp`, and `native_test.cpp` under "Split before next edit" in [open-items.md](open-items.md), and split `native_tail_test.cpp` before expanding its test cases.

### AB2-m05. Unescaped array `operator new[]` / `delete[]` prose in `2026-12-10-phase-a-b-review-fixes.md` parses as broken Markdown links

- **Status**: done (this commit; already wrapped in inline backticks for GFM, converted to fenced `cpp` blocks for regex link scanners)
- **Where**: `docs/superpowers/plans/2026-12-10-phase-a-b-review-fixes.md`
- **Problem**: Nine occurrences of `operator new[](std::size_t size)` / `operator delete[](void* block)` / `::operator new[](32)` appear outside backticks in prose, causing Markdown parsers and link checkers to treat `[](...)` as broken empty-label relative file links.
- **Fix**: Wrap those C++ operator signatures in inline backticks if automated link checkers scan `docs/superpowers/`.

---

## Phase-by-Phase Audit, Prior Fix Verification, and Methodology

### Verification Methodology & Executed Gates

All commands were executed against commit `2aa09cbc` on macOS (`AppleClang`, `macos-clang` preset and isolated ASan/UBSan build under `tests/tmp/build-asan` with `-fsanitize=address,undefined -fno-sanitize-recover=all`):

1. **Release build & Phase A/B C++ unit tests**: `cmake --build --preset macos-clang` (0 warnings) followed by `builtin_dispatch_test`, `embody_alloc_test`, `native_reg_test`, `native_tail_test`, `native_test`, and `codegen_test` — all 6 passed.
2. **GC-stress unit runs**: `MOSA_GC_STRESS=1` on `native_reg_test`, `native_tail_test`, `embody_alloc_test`, and `native_test` — all 4 passed.
3. **ASan + UBSan unit runs**: Rebuilt all 6 Phase A/B test binaries in Debug + ASan/UBSan mode and ran them to completion — 6/6 passed with 0 memory errors, leaks, or undefined behavior.
4. **Prolog, debugger, manual, conformance, and differential suites**:
   - `ctest --test-dir build -j 4 -R "^(prolog_|suite_super|debugger|assert_shared|goal_shared)"` — `22/22` passed.
   - `ctest --test-dir build -R "^manual_"` — `16/16` passed (including `manual_en_ja` in 19.54 s).
   - `ctest --test-dir build -j 4 -R "^(mosac_debug_trace|diff_tests_pl)$"` — `2/2` passed (19.26 s, `7,416/7,416` interpreter/`mosac` agreement preserved).
   - `ctest --test-dir build -R "reattach_tail"` (`standalone_reattach_tail`) — passed (2.41 s).
   - `./build/mosatest --suite tests/conformance` — passed (ISO `2317/2334`, library `600/605` preserved; working tree remained clean).
5. **Mechanical `AGENTS.md` rule & link scan**: Automated AST/line/regex scan across all 95 changed files in `6d3e0116..2aa09cbc` confirmed 0 files over 800 lines (max 777), 0 functions over 60 lines (max 58 in `src/machine/choice.cpp:backtrack`), 0 raw `new`/`delete`, `reinterpret_cast`, C arrays, macros, compiler extensions, or stray `#ifdef _WIN32` outside `src/platform/` (the global `operator new`/`delete` replacements in `tests/cpp/embody_alloc_test.cpp` are standard allocation hooks using `std::malloc`/`std::free`), [ADR 0031](adr/0031-native-registers-and-tail-loop.md) <= 3 physical lines per section in both languages, and [STATUS.md](STATUS.md) at 10 lines (max 99 chars/line).

### What Verified Cleanly

- **Phase A (`BuiltinTable`, 61 direct handlers, `embody_leaf`)**: `valid_builtin_specs()` now enforces non-null handler slots, exclusive `kNone` usage on the 6 control constructs, and zero orphan handlers at compile time (`AB-m03`). All 180 built-in procedures, `^^/1` (`Skip` fallthrough and `M:'^^'(X)` module stripping), `:-/1,2` (`neck_static`), and 9 `$...` internal predicates (including `named_as` error contexts on `$once/1` and `$not/1`) match pre-Phase-A semantics identically. `embody_leaf`'s `std::array<Cell, 16>` fast path is GC-safe because `Heap` commits pages inside a fixed virtual `AddressRange` without relocating cells outside `run_loop` safe points; `@<` variable ordering, `SharedTable` structural sharing, `ResourceLimit("heap_limit")` safety, and MSVC `/MTd` counter calibration (`AB-m02`) are all intact.
- **Phase B (`UnitState*`, register invariant, 5 spill boundaries, GC, tail loop, H-05)**:
  - `native_reg_active == (ip == rt::kRegFrame)` (`src/machine/engine.cpp:370`) holds at every `run_loop` iteration, across all 5 spill boundaries (`push_alternative`, `interpret_clause`, `settle_cleanups`, `park_exec`, `load_once`), and across nested `run_loop` entries (`write_portray.cpp`, `load_directive.cpp`), `catch`/`throw`, `call_cleanup`, `abort`, and `halt`.
  - `Impl::native_regs` reuse is non-reentrant on the C++ call stack (`call_native` returns to `run_loop` before any nested query or directive runs).
  - `visit_roots` marks `native_args[0..native_arity)` only, preventing dead upper registers from retaining garbage, and `Ctrl::Native` 10-bit packed unit slots plus the `WordKind::Raw` extended slot word (`slot >= 1023`) survive sliding compaction.
  - `emit_self_tail_call` stages arguments in C++ locals before writing registers (preventing aliasing bugs such as `swap(X, Y)`), `kTailLoopBudget = 64` bounds safepoint latency, and definition-site `PredKey` stamping plus dual `proc`/`unit` checks in `can_tail_loop` defeat linker ICF collisions and dynamic re-attachment mid-body.
- **Closure of all 16 prior review items**: Every item in [review-2026-12-10.md](review-2026-12-10.md) (`PB-I01`–`PB-I04`, `PB-m01`–`PB-m04`) and [review-2026-12-10-phase-a-b.md](review-2026-12-10-phase-a-b.md) (`AB-I01`, `AB-m01`–`AB-m07`) was re-checked line by line on `2aa09cbc`. In particular, `tl_len_3` (`tests/cpp/native_tail_test.cpp:630-700`) now sets `r.tail_budget = rt::kTailLoopBudget`, preserves `cont` via `rt::set_reg_cont`, proves untraced execution stays inside the self-tail loop (`g_dbg_tail_entries == 1` on both succeeding and failing continuations), and proves `trace` exits the loop on every step (`g_dbg_tail_entries == 3`).

## Verification Limits and Recommended Next Steps

- **Verification limits**: This review ran on macOS (`arm64`, Apple Clang) inside a local workspace. Linux GCC/Clang, Windows MSVC (`/MTd` Debug STL and linker ICF `/OPT:ICF`), and the `ulimit -s 1024` 1 MiB small-stack execution (`stack_deep_meta`, restricted by local macOS sandbox `EPERM`) were audited statically rather than executed on native Linux/Windows runners.
- **Recommended next steps**:
  1. Split `tests/cpp/native_tail_test.cpp` (currently 777 lines, `AB2-m04`) into two focused test targets so new regression tests stay well below the 800-line ceiling.
  2. Fix `rt::call_goal` for mismatched `args.size() != callee.arity` (`AB2-I01`) together with the four `assert` guards (`AB2-m01`) and the one-line `hold_native_scans` guard in `attach` (`AB2-m02`), and verify under ASan + `MOSA_GC_STRESS=1` with an actual `run_loop` test.
  3. Reorder `mosa_pl_lists mosa_lib` in `tests/tests.cmake:549` (`AB2-m03`) to silence the Apple `ld` duplicate-library warning before cutting `mosa 0.5.4`.
