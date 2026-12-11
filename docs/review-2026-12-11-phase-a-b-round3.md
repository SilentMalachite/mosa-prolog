English | [日本語](review-2026-12-11-phase-a-b-round3.ja.md)

# Review of the Round 2 Fixes for Phase A and Phase B, 2026-12-11 (Round 3)

Review of the five commits that closed [review-2026-12-11-phase-a-b-round2.md](review-2026-12-11-phase-a-b-round2.md) (`AB3-I01`, `AB3-m01`–`AB3-m04`) on `main` (`cff846f3..df859bd0`).

- **Verdict**: **Approve**. Critical 0, Important 0, Minor 5 (`AB4-m01`–`AB4-m05`). None of them blocks a release.
- **What was verified**:
  - `AB3-I01` is fixed. A separate build of `cff846f3` printed `[first-replaced]` for the repro under `mosac run`; `df859bd0` prints `[first-replaced,second-second_ok]`, the same as the interpreter. The `print/1` → `portray/1` path is fixed the same way.
  - A nested run never shrinks the stack below its `Barrier`: failure, exception (`propagate_throw` stops at the `Barrier`), abort (`run_abort_cleanups` trims only down to the `Barrier`) and halt all keep `assert(size >= floor)` true. Of the fields the old copy restored, only the `armed` flags cleared by `disarm` needed restoring; the other in-place updates (`hold_native_scans`, the abolish exhaust, GC relocation) must stay.
  - `run_goal` is the only nested run that restores a stack copy; `run_parked` sets the stack aside with a swap. `prune_scan_log` uses `erase_if`, so the ascending index order of `scan_log` is kept.
  - All callers of the new asserts (`AB3-m01`, `AB3-m02`, and `frame_native_unit`) pass `Ctrl::Native` frames only.
  - `ctest --preset macos-clang` passed except `long_literal`, `stack_deep_meta`, `mosac_deep_file`, `mosac_deep_body` and `mosac_deep_collect`, which failed with `operation not permitted` because the review sandbox cannot change the stack limit. They are unrelated to these changes and must be rerun outside the sandbox.

## Summary Table

| ID | Phase | Severity | Item | Where | Status |
| --- | --- | --- | --- | --- | --- |
| AB4-m01 | Phase B | Minor | The header comment of `write_portray.cpp` is stale and does not list the new test file | `src/builtins/write_portray.cpp:1-6` | done (`6c06508b`) |
| AB4-m02 | Phase B | Minor | `restore_armed` identifies the disarmed `Catch` frames by index only | `src/builtins/write_portray.cpp:25-27`, `97-112` | done (`6c06508b`) |
| AB4-m03 | Phase B | Minor | `native_ab3_with_output_to_abolish` also passes on the pre-fix code | `tests/pl/native.pl:590-591`, `624-630` | done (`5db587ff`) |
| AB4-m04 | Phase B | Minor | `check_null_proc_entry_ignored` reuses one `UnitTag` for two differently named units | `tests/cpp/native_reattach_test.cpp:384-420` | done (`3d6ec54e`) |
| AB4-m05 | Phase A/B | Minor | The Round 2 review document leaves `AB3-m04` as "this commit" and does not mention the `frame_native_unit` assert | `docs/review-2026-12-11-phase-a-b-round2.md:22`, `88`, and its `.ja.md` | done (`eafd0ba0`) |

---

### AB4-m01. Stale header comment in `write_portray.cpp`

- **Status**: done (`6c06508b`)
- **Where**: `src/builtins/write_portray.cpp:1-6`
- **Problem**:
  1. Line 5 says the file was only moved and the behavior is unchanged. `AB3-I01` changed the behavior of `run_goal`, so the sentence is no longer true.
  2. The test line does not list `tests/pl/native.pl`, which now holds the `AB3-I01` regression tests. `AGENTS.md` requires the header to name the test files.
- **Fix**: Remove or rewrite the "only moved" sentence, and add `tests/pl/native.pl` to the test line.

### AB4-m02. `restore_armed` relies on the index alone

- **Status**: done (`6c06508b`)
- **Where**: `src/builtins/write_portray.cpp:25-27` (`Snap::disarmed_catches`), `97-112` (`disarm`, `restore_armed`)
- **Problem**: `disarm` records only the index, and `restore_armed` checks `pick == Pick::Catch` with an `assert` only. In a Release build, if the invariant ever breaks, it sets `armed` on a frame that is not a `Catch`. `armed` has a different meaning on `Pick::DebugBox`, so the damage would be silent. `CatchRecord` and `ScanRecord` already guard the same kind of reference with the index plus `effect_id`.
- **Fix**: Record `{index, effect_id}` in `disarm`, and in `restore_armed` set `armed` only when `index < stack.size()`, `pick == Pick::Catch` and `effect_id` matches. Keep the `assert` for Debug builds.

### AB4-m03. `native_ab3_with_output_to_abolish` does not catch a regression

- **Status**: done (`5db587ff`)
- **Where**: `tests/pl/native.pl:590-591` (comment), `624-630` (test)
- **Problem**: The same goal run on a `cff846f3` build also prints `[1,2]-[10,20]`. The abolished predicate is kept while an open scan still reaches its clause, and the scan's generation hides the new clauses, so the old stack copy changed nothing visible. A variant with a `retract/1` choice point gave the same result before and after the fix. The test is a smoke test, but the comment reads as if it guarded the abolish path of `AB3-I01`.
- **Fix**: Say in the comment that this test only checks that a nested abolish breaks nothing (it does not reproduce `AB3-I01`). Alternatively, replace it with a case whose result differs on the pre-fix code; if no such case exists, say so in the comment.

### AB4-m04. One `UnitTag` shared by two units in `check_null_proc_entry_ignored`

- **Status**: done (`3d6ec54e`)
- **Where**: `tests/cpp/native_reattach_test.cpp:384-420`
- **Problem**: `null_while_attached` and `null_while_detached` are installed with the same `kNullProcBadTag`. The second install therefore goes through the same-tag reinstall path (`PB-I02`), and the test depends on that behavior without saying so, which makes its intent hard to read.
- **Fix**: Give each unit its own `UnitTag`. If the same-tag reinstall is intended, add a comment saying so.

### AB4-m05. Gaps in the Round 2 review document

- **Status**: done (`eafd0ba0`)
- **Where**: `docs/review-2026-12-11-phase-a-b-round2.md:22`, `88`, and the same lines of `docs/review-2026-12-11-phase-a-b-round2.ja.md`
- **Problem**:
  1. The status of `AB3-m04` is "done (this commit)", while the other rows give a commit hash.
  2. Commit `30c10ad7` also added a `kNativeBit` assert to `frame_native_unit` (`src/machine/native_redo.cpp:26-28`), but the `AB3-m02` section does not mention it.
- **Fix**: Replace "this commit" with `df859bd0` in both languages, and add one line about the `frame_native_unit` assert to the `AB3-m02` section.
