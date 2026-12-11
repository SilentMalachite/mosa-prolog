English | [日本語](review-2026-12-11-phase-a-b-round2.ja.md)

# Post-Fix Strict Review of Phase A and Phase B, 2026-12-11 (Round 2)

Strict adversarial code review of **Phase A** (interpreter `BuiltinTable` dispatch and `embody_leaf` stack staging) and **Phase B** ([ADR 0031](adr/0031-native-registers-and-tail-loop.md): O(1) unit resolution, 16-argument register frames, and bounded self-tail loops) on `main` (`6d3e0116..cff846f3`, 98 changed files) after closing all six items from [review-2026-12-11-phase-a-b.md](review-2026-12-11-phase-a-b.md) (`AB2-I01`, `AB2-m01`–`AB2-m05`). Audited against [ADR 0031](adr/0031-native-registers-and-tail-loop.md), [ADR 0009](adr/0009-native-code.md), [ADR 0010](adr/0010-gc-heap-growth.md), [ADR 0016](adr/0016-call-cleanup.md), [ADR 0028](adr/0028-debugger-box.md), [SPEC.md](SPEC.md) section 6, and [AGENTS.md](../AGENTS.md).

- **Conclusion & Verdict**:
  - **Findings**: Critical 0, Important 1 (`AB3-I01`), Minor 4 (`AB3-m01`–`AB3-m04`).
  - **Phase A (`mosa` interpreter dispatch & `embody_leaf`)**: **Approve** — zero functional defects across all 180 built-in procedures, `^^/1`, `:-/1,2`, internal `$...` predicates, and leaf goal argument staging (2 Minor test/comment items).
  - **Phase B (`mosac` native registers & bounded self-tail loops)**: **Approve with fixes (`With fixes`)** — all 22 fixes from prior reviews (`PB-*`, `AB-*`, `AB2-*`) hold without regression, but one newly discovered Important differential semantic bug (`AB3-I01`) breaks the ISO 7.5.4 logical update view (H-05) for open `Pick::Native` choice points across nested `with_output_to/2` or `print/1,2` (`portray/1`) execution and should be fixed before release.

Relationship to prior reviews: [review-2026-12-10.md](review-2026-12-10.md) (`PB-*`, 8 items), [review-2026-12-10-phase-a-b.md](review-2026-12-10-phase-a-b.md) (`AB-*`, 8 items), and [review-2026-12-11-phase-a-b.md](review-2026-12-11-phase-a-b.md) (`AB2-*`, 6 items) are all verified closed as of `cff846f3`. This audit focuses on cross-subsystem interactions, defensive runtime boundaries, and test/specification rigor.

## Summary Table

| ID | Phase | Severity | Item | Where | Status |
| --- | --- | --- | --- | --- | --- |
| AB3-I01 | Phase B | Important | `with_output_to/2` and `print/1,2` (`portray/1`) overwrite `machine.stack` with a stale `Snap::stack` copy, reverting `hold_native_scans` updates on open `Pick::Native` choice points to `cursor == kNoClause` and silently dropping H-05 fallback clauses (`mosa` vs. `mosac` mismatch) | `src/builtins/write_portray.cpp:82-93`, `183`, `202`; `src/machine/native.cpp:260-297`; `src/builtins/database_sweep.cpp:42-46` | done (`da957efe`) |
| AB3-m01 | Phase B | Minor | `attach_unit` does not reject `NativeEntry::proc == nullptr`, allowing a handwritten unit to clear `predicate.native_ids` and leave `native == nullptr` with `native_unit != nullptr` | `src/machine/native.cpp:148-190`, `302-310` | done (`7f7b7448`) |
| AB3-m02 | Phase B | Minor | `Ctrl::Native`-only accessors `rt::var` and `rt::frame_cut` assert `regs.words[frame] == 0` without checking `kNativeBit` or `vars.size()` bounds, unlike `AB2-m01`'s `rt::arg` guard | `include/mosa/runtime.hpp:182-202` | done (`30c10ad7`) |
| AB3-m03 | Phase A | Minor | `measure_vector_allocs` reads only `probe[0].raw()` (constant `0`) without escaping `probe.data()` against C++20 allocation elision, and `embody_alloc_test` omits C++17 `std::align_val_t` overloads | `tests/cpp/embody_alloc_test.cpp:23-60`, `87-94` | done (`628435c8`) |
| AB3-m04 | Phase A | Minor | Stale pre-`BuiltinTable` linear-dispatch comment remains in `run_format_support`, and public non-`const` `Machine::atoms()` does not document the append-only invariant required by `BuiltinTable` | `src/builtins/format_support.cpp:105-118`, `include/mosa/machine.hpp:50`, `src/codegen/emit.cpp:97` | done (`df859bd0`) |

---

## Important — Nested Goal Snapshot Overwrites Promoted `Pick::Native` Choice Points

### AB3-I01. `write_portray.cpp`'s `machine.stack = saved.stack` wipes `hold_native_scans` metadata on open `Pick::Native` choice points, breaking H-05 logical update view

- **Status**: done (`da957efe`)
- **Where**: `src/builtins/write_portray.cpp:82-93`, `183`, `202` (interaction: `src/machine/native.cpp:260-297`, `src/machine/load_directive.cpp:317-375`, `src/builtins/database_sweep.cpp:42-46`)
- **Problem & root cause**:
  1. An interpreter `Pick::Clauses` choice point records `entry.cursor = id_2` and `entry.generation` (and registers itself in `machine.scan_log`) when created. By contrast, a `mosac` `Pick::Native` choice point `E1` (pushed by `rt::push_alternative`) keeps `entry.cursor == kNoClause` while attached and relies on `detach_native` → `hold_native_scans` (`src/machine/native.cpp:260-297`) to stamp `entry.cursor = predicate.native_ids[number - 1]`, `entry.generation = db_generation`, and `pred_*` in place on `machine.stack` and `machine.parked` when the predicate is later redefined.
  2. When `with_output_to/2` or `print/1,2` (`portray/1`) runs while `E1` is open, `write_portray.cpp:183` takes a full value copy `Snap saved = take_snap(machine);` (`saved.stack = machine.stack;`) while `E1.cursor` is still `kNoClause`.
  3. If the nested goal consults a file whose general directive (`:- (consult('rep.pl'), true).`) runs under `run_parked` (`load_directive.cpp:317-375`) and redefines `p/1`, `take_over` → `detach_native` → `hold_native_scans` properly promotes `E1` inside `machine.parked` and records it in `scan_log`, and `unpark_exec` restores the updated `stack` and `scan_log` to `machine`.
  4. On exit from `with_output_to/2`, `write_portray.cpp:202` executes `machine.stack = saved.stack;`, blindly overwriting `E1` below the `Barrier` with the stale pre-detach snapshot (`cursor == kNoClause`, `generation == 0`), while leaving `machine.scan_log` untouched and inconsistent (note: any in-place `exhaust` update from `abolish/1` on lower frames is likewise reverted).
  5. When `p/1` is next called, `enter_user` → `purge_static` → `scan_reaches` (`database_sweep.cpp:42-46`) sees `E1.cursor == kNoClause`, misclassifies the retired clause `id_2` as unreachable, and erases it. Backtracking into `E1` then enters `rt::interpret_clause` → `native_position`, finds `id_2` missing, and silently fails instead of producing the second solution.
- **Verified minimal reproduction**:
  ```prolog
  % main.pl
  p(first).
  p(X) :- (false -> halt ; X = second).
  :- initialization(main, main).
  main :-
      findall(X-After,
              (p(X),
               (X == first -> with_output_to(atom(_), consult('dir.pl')), p(After)
                            ; After = second_ok)),
              L),
      write(L), nl.
  ```
  With `dir.pl` containing `:- (consult('rep.pl'), true).` and `rep.pl` containing `p(replaced).`:
  - `./build/mosa main.pl` prints `[first-replaced,second-second_ok]` (ISO 7.5.4 compliant).
  - `./build/mosac run main.pl` prints `[first-replaced]` (second solution lost).
- **Fix**:
  - In `src/builtins/write_portray.cpp:202`, do not overwrite `machine.stack` with `saved.stack`. Instead, truncate the nested section with `machine.stack.resize(saved.stack.size());`, restore only the `armed` flags altered by `disarm` (`write_portray.cpp:95-99`) for indices `0 .. saved.stack.size() - 1` from `saved.stack[i].armed`, and call `prune_scan_log(machine);` to drop any scan records above the `Barrier` (lower frames on `machine.stack` are already visited and relocated by GC `visit_roots`, keeping cell and frame addresses current).
  - Add a differential regression test covering `with_output_to/2` plus nested directive redefinition of an open `Pick::Native` predicate in `tests/pl/native.pl` (`mosatest --diff`).

---

## Minor — Runtime Guard Symmetry, Allocation-Test Hardening, and Stale Comments

### AB3-m01. `attach_unit` accepts `NativeEntry::proc == nullptr`, corrupting `native_ids` and `native_unit` invariants

- **Status**: done (`7f7b7448`)
- **Where**: `src/machine/native.cpp:148-190`, `302-310`
- **Problem**: `mosac`-generated units always populate a non-null `NativeEntry::proc`, and `attach` (`native.cpp:158`) guards `always_pushes_choice` with `proc != nullptr`. However, `attach_unit` (`native.cpp:179`) calls `attach` whenever `attachable` matches the fingerprint without checking `unit.entries[index].proc != nullptr`. On the public `include/mosa/runtime.hpp` boundary, a handwritten unit with `proc == nullptr` and a matching fingerprint skips `if (predicate.native != nullptr)` (line 157), clears `predicate.native_ids` (line 163 — silently breaking open detached `Pick::Native` choice points at `native_position`, lines 308–309), and leaves `predicate.native == nullptr` alongside a non-null `predicate.native_unit` (which subsequent `detach_native` calls skip because `predicate.native == nullptr`).
- **Fix**: Guard `attach_unit` (`native.cpp:179`) with `if (unit.entries[index].proc != nullptr && attachable(machine, predicate, unit.entries[index].fingerprint))`, and place `assert(proc != nullptr);` at the entry of `attach` (simplifying line 158 to `always_pushes_choice(predicate)`).

### AB3-m02. `rt::var` and `rt::frame_cut` omit `kNativeBit` and `vars.size()` debug assertions

- **Status**: done (`30c10ad7`)
- **Where**: `include/mosa/runtime.hpp:182-202`, `src/machine/native_redo.cpp:26-28`
- **Problem**: `AB2-m01` strengthened the heap branches of `rt::arg` (`runtime.hpp:187`) with `regs.words[frame] != 0 && index < goal_word_arity(...)`, whereas the `Ctrl::Native`-only accessors `rt::var` (line 195) and `rt::frame_cut` (line 200) check only `regs.words[frame] == 0`. Because `Extra` frames (`src/machine/state_count.cpp:147`) also have `words[frame] == 0` (with `kNativeBit` clear), the assertion does not distinguish `Ctrl::Native` frames from `Extra` frames and does not bounds-check `index` in `rt::var`.
- **Fix**: Strengthen both assertions to require `(regs.words[frame + 1] & kNativeBit) != 0`, and add `index < static_cast<std::size_t>((regs.words[frame + 1] >> 32) & kNativeCountMask)` to `rt::var`.
- **Note**: Commit `30c10ad7` also added the matching `kNativeBit` assertion to `frame_native_unit` (`src/machine/native_redo.cpp:26-28`).

### AB3-m03. `embody_alloc_test.cpp` allocation-elision fragility and missing `std::align_val_t` overloads

- **Status**: done (`628435c8`)
- **Where**: `tests/cpp/embody_alloc_test.cpp:23-60`, `87-94`
- **Problem**:
  1. `measure_vector_allocs` (lines 87–94) reads only `probe[0].raw()` (which is value-initialized to `0`) into a `volatile` scalar without escaping `probe.data()`. Under C++20 new-expression elision (`[expr.new]/13`), more aggressive optimizers or LTO can constant-fold `probe[0].raw() == 0` and elide the allocation entirely (`expected_news == 0`).
  2. The global allocation hooks (lines 23–60) replace the 10 non-aligned `operator new` / `operator delete` signatures but omit the 10 C++17 `std::align_val_t` overloads. While current runtime types (`Cell`, 8-byte aligned) are unaffected, any standard-library over-aligned allocation would bypass `g_news`/`g_live`.
- **Fix**: Escape `probe.data()` via `const void* volatile keep_ptr = probe.data();` in `measure_vector_allocs` (matching `check_harness_self_test`), and optionally note or cover the `std::align_val_t` overloads if over-aligned allocations are ever introduced.

### AB3-m04. Stale pre-`BuiltinTable` comment in `format_support.cpp` and undocumented `Machine::atoms()` invariant

- **Status**: done (`df859bd0`)
- **Where**: `src/builtins/format_support.cpp:105-118`, `include/mosa/machine.hpp:50`, `src/codegen/emit.cpp:97`
- **Problem**:
  1. `run_format_support` (`format_support.cpp:106`) retains the pre-Phase-A linear-dispatch comment ("every goal passes through here, so reject by arity before looking up the name"), which is no longer true now that `BuiltinTable` routes only `$stream_column/2` and `$format_radix/4` here.
  2. `Machine::atoms()` (`machine.hpp:50`) exposes a non-`const` `AtomTable&`. Because `BuiltinTable` binds pre-interned atom IDs during `Impl` construction (and `ClauseText` in `emit.cpp:97` relies on matching initialization order), replacing or overwriting `machine.atoms()` from an embedding host would silently desynchronize `BuiltinTable`.
- **Fix**: Update the stale comment in `format_support.cpp:106`, and either document `Machine::atoms()` as append-only or restrict `AtomTable` copy/move assignment to internal callers.

---

## Verification Summary

All checks were executed cleanly against `cff846f3` on macOS (`arm64`, Apple Clang) with zero working-tree modifications:

1. **Release build & core tests**: `cmake --build --preset macos-clang` (0 warnings); `builtin_dispatch`, `embody_alloc`, `native_reg`, `native_tail`, `native_reattach`, `codegen`, `debugger`, `mosac_debug_trace`, `standalone_reattach_tail`, `diff_tests_pl` (`10/10` pass).
2. **GC stress runs**: `MOSA_GC_STRESS=1` on `native_reg_test`, `native_tail_test`, `native_reattach_test`, `embody_alloc_test`, `native_test` (`5/5` pass).
3. **Debug + ASan/UBSan build & runs** (isolated `/tmp` build dir, cleaned up after): `-DCMAKE_BUILD_TYPE=Debug -fsanitize=address,undefined -fno-sanitize-recover=all` on all 7 Phase A/B unit binaries plus `MOSA_GC_STRESS=1` on the 3 native register/tail/reattach tests (`0` errors, `0` leaks, `0` UB).
4. **Manual & mechanical `AGENTS.md` checks**: `./build/mosatest --manual docs/manual --all-tables` (`268 checked, 40 skipped, 0 failed`); automated scan across all 98 changed files in `6d3e0116..cff846f3` confirmed 0 files > 800 lines (max: `tests/cpp/native_reg_test.cpp` at 772, `tests/cpp/native_test.cpp` at 750), 0 functions > 60 lines (max: `src/machine/choice.cpp:backtrack` at 58), 0 forbidden constructs, ADR 0031 <= 3 lines/section, and `docs/STATUS.md` at 10 lines (max 98 chars/line).

## Recommended Next Steps

1. Fix `AB3-I01` in `src/builtins/write_portray.cpp` (`resize` + `armed`-only restore + `prune_scan_log`) and add the `with_output_to/2` + nested directive redefinition test to `tests/pl/native.pl` (`mosatest --diff`).
2. Apply the targeted guard and comment cleanups in `AB3-m01`–`AB3-m04` (splitting `tests/cpp/native_reg_test.cpp` or `tests/cpp/native_test.cpp` first if new unit tests are added there, per `docs/STATUS.md`).
