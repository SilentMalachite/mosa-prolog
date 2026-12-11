English | [日本語](review-2026-12-11-phase-a-b-round4.ja.md)

# Review of the Round 3 Follow-up Fixes for Phase A and Phase B, 2026-12-11 (Round 4)

Review of the four commits made after [review-2026-12-11-phase-a-b-round3.md](review-2026-12-11-phase-a-b-round3.md) was closed, on `main` (`1e795f00..90c63662`: `60c78671`, `931a08d2`, `86a1bf51`, `90c63662`).

- **Verdict**: **Request changes**. Critical 0, Important 3 (`AB5-I01`–`AB5-I03`), Minor 7 (`AB5-m01`–`AB5-m07`).
- **What was verified**:
  - A separate Debug build (`-DCMAKE_BUILD_TYPE=Debug`, asserts enabled) ran the full `ctest`: 284/293 passed. The 9 failures (`stack_deep_write`, `stack_deep_read`, `stack_deep_builtins`, `stack_deep_collect`, `long_literal`, `stack_deep_meta`, `mosac_deep_file`, `mosac_deep_body`, `mosac_deep_collect`) all failed with `small_stack: code=[operation not permitted]`, because the review sandbox cannot change the stack limit. `diff_tests_pl` and `diff_conformance` passed.
  - Mutation tests (the source was restored afterward):

    | Mutation | Result |
    | --- | --- |
    | Empty the body of `~GoalStackGuard` | `choice_exit` fails (detected) |
    | Empty the `RootScope` visitor in `reattach_hook_proc` | `native_tail` fails (detected) |
    | Empty the `RootScope` visitor in `ov_trigger_proc` | `native_reattach` **passes (not detected)** |

  - `GoalStackGuard` follows the same restore order as the `catch` block of `run_aside`, and it is destroyed before the `RootScope` that roots `Snap`.
  - The padding arithmetic and the overflow check in `alloc_aligned_counted` are correct.

## Summary Table

| ID | Phase | Severity | Item | Where | Status |
| --- | --- | --- | --- | --- | --- |
| AB5-I01 | Phase B | Important | The `RootScope` and `:- garbage_collect.` added to `ov_trigger_proc` are not detected by the test | `tests/cpp/native_reattach_test.cpp:419-431` | done (`97e225b0`) |
| AB5-I02 | Phase B | Important | The NativeProc no-re-entry contract contradicts the tests that rely on direct re-entry | `include/mosa/runtime.hpp:25-26`, `tests/cpp/native_tail_test.cpp:340-360`, `tests/cpp/native_reattach_test.cpp:419-431` | done (`97e225b0`, `79b029cb`) |
| AB5-I03 | Phase B | Important | The new defensive asserts are not evaluated on the generated-code path | `.github/workflows/ci.yml:245`, `tests/mosac_tests.cmake:317`, `include/mosa/runtime.hpp:218-221` | done (`59ecb2dd`) |
| AB5-m01 | Phase B | Minor | `~GoalStackGuard` can throw during unwinding when the invariant is broken | `src/builtins/write_portray.cpp:125-155` | done (`5a896905`) |
| AB5-m02 | Phase B | Minor | Some checks of `check_run_goal_unwinds_on_resource_limit` cannot tell whether the guard is present | `tests/cpp/choice_exit_test.cpp:105-142` | done (`5a896905`) |
| AB5-m03 | Phase B | Minor | Failures after `finish()` are outside the guard, and the comment does not say so | `src/builtins/write_portray.cpp:136`, `267-275` | done (`5a896905`) |
| AB5-m04 | Phase A/B | Minor | The comment on `is_builtin_procedure` says "ISO 7.5.2" but includes non-ISO procedures | `src/machine/internal.hpp:161` | done (`5a896905`, `79b029cb`) |
| AB5-m05 | Phase A/B | Minor | Round 4 has no review document and no item IDs in its commits | `docs/STATUS.md:7`, commits `60c78671..90c63662` | done (`8cd5191a`) |
| AB5-m06 | Phase A | Minor | The `931a08d2` commit message does not match the code, and rejected allocations increment `g_news` | `tests/cpp/embody_alloc_test.cpp:44-60` | done (`f7c733a9`) |
| AB5-m07 | Phase B | Minor | The test builds a goal frame by hand and leaves its head words uninitialized | `tests/cpp/choice_exit_test.cpp:120-123` | done (`5a896905`) |

---

### AB5-I01. The `ov_trigger_proc` protection is not tested

- **Status**: done (`97e225b0`)
- **Where**: `tests/cpp/native_reattach_test.cpp:419-431` (`ov_trigger_proc`)
- **Problem**: `60c78671` saves the continuation, roots it with `RootScope`, and adds `:- garbage_collect.` to the reloaded program. When the visitor of that `RootScope` is emptied, `native_reattach` still passes. Either the GC does not move the frame of `cont`, or the frame is reached from another root. The change cannot be claimed as covered by a test.
- **Fix**: Add a check that the GC really moved `cont` (compare the value before and after, or check the GC count and the relocation), so the test fails without the protection. If no such case can be built, say in the comment that this protection is defensive only and untested.

### AB5-I02. The no-re-entry contract contradicts the tests

- **Status**: done (`97e225b0`, `79b029cb`)
- **Where**: `include/mosa/runtime.hpp:25-26` (the comment on `NativeProc`), `tests/cpp/native_tail_test.cpp:340-360` (`reattach_hook_proc`), `tests/cpp/native_reattach_test.cpp:419-431` (`ov_trigger_proc`)
- **Problem**: `runtime.hpp` now says a NativeProc must not re-enter `install_unit`, `load_program`, `consult` or `query` directly. `reattach_hook_proc` and `ov_trigger_proc` do exactly that, and the new `ReMode::DirectiveGc` case makes the regression tests depend on it even more. The result is a behavior that the documentation forbids, the implementation does not detect, and the tests rely on.
- **Fix**: Choose one.
  - A: Relax the contract to "allowed only when the proc saves `cont` first and does not use `r` afterward (test-only path)", and state the conditions in `runtime.hpp`.
  - B: Add a re-entry detection assert for Debug builds (for example, a trampoline-step flag checked in `install_unit`, `load_program` and `query`), and rewrite the tests to go through `call_goal`.

### AB5-I03. The defensive asserts do not run on the generated-code path

- **Status**: done (`59ecb2dd`)
- **Where**: `.github/workflows/ci.yml:245`, `tests/mosac_tests.cmake:317`, `include/mosa/runtime.hpp:218-221` (`set_reg_cont`)
- **Problem**:
  1. In CI, asserts are enabled only in the `linux-clang-asan` (Debug) job, and that job excludes `diff_tests_pl` and `mosac_run_*`.
  2. With a single-config generator, `diff_tests_pl` passes `CONFIG=Release`, so the generated code is built with `-DNDEBUG`. The inline asserts in `runtime.hpp`, such as `cont != kRegFrame` in `set_reg_cont`, are therefore never evaluated in generated code, even in a Debug build.
  3. The Debug `libmosa` and the `NDEBUG` generated translation units define the same inline functions differently. Strictly, this is an ODR violation.
  4. The "ASan/UBSan pass" in the commit messages does not cover these paths. In this review, the non-inline asserts (`call_goal`, `proceed`, `push_catch`, `resume_frame`) were evaluated by a local Debug run of `diff_tests_pl` and passed.
- **Fix**: Pass the build configuration of the test tree to `diff_tests_pl` (or add one Debug variant), or add to the asan job a small diff test that runs generated code. Record in the commit messages and in `open-items.md` which asserts are evaluated where.

### AB5-m01. `~GoalStackGuard` can throw while unwinding

- **Status**: done (`5a896905`)
- **Where**: `src/builtins/write_portray.cpp:125-155` (`restore_goal_stack`, `~GoalStackGuard`)
- **Problem**: `restore_goal_stack` relies only on `assert(stack.size() >= stack_floor)`. In a Release build, if the invariant ever breaks, `stack.resize(stack_floor)` grows the stack with default `Entry` values, `count_vectors` calls `recount_vectors`, and a throw during unwinding ends in `std::terminate`.
- **Fix**: In the destructor path, shrink only when `stack.size() > stack_floor`, and keep the `assert` for Debug builds.

### AB5-m02. Some checks of the unwind test cannot tell whether the guard is present

- **Status**: done (`5a896905`)
- **Where**: `tests/cpp/choice_exit_test.cpp:105-142` (`check_run_goal_unwinds_on_resource_limit`)
- **Problem**: With the guard disabled, the `extras` check and the native reservation check still pass. Only the stack size and `armed` checks fail. The test does not check:
  - the restore of the heap and the trail,
  - the restore of `failed`, `exception` and `ball`,
  - the cleanup of `pending_cleanups`,
  - a `ResourceLimit` thrown from the `close_cleanups` path.
- **Fix**: Add checks that fail without the guard, or say in the comment that the remaining checks are smoke checks.

### AB5-m03. The guard does not cover failures after `finish()`

- **Status**: done (`5a896905`)
- **Where**: `src/builtins/write_portray.cpp:136` (comment), `267-275` (`run_goal`)
- **Problem**: After `finish()`, `export_term`, `import_term` and `propagate_throw` can still reach the heap limit, and the state is then not restored. The outer `drop_run` cleans it up, so the damage is small. The comment, however, says "always restores".
- **Fix**: State in the comment that the guard covers `run_loop` and `close_cleanups` only, and that the later steps rely on the caller's `drop_run`.

### AB5-m04. Inaccurate comment on `is_builtin_procedure`

- **Status**: done (`5a896905`, `79b029cb`)
- **Where**: `src/machine/internal.hpp:161`
- **Problem**: The comment says "ISO 7.5.2 built-in procedures (including the 6 control constructs)". The 6 `kNone` rows include `*->`/2, which is not in ISO, and the set also includes `false`/0 and `:`/2.
- **Fix**: Remove "ISO 7.5.2" or reword it as "the built-in procedures of this implementation (including the non-ISO `*->`/2)".

### AB5-m05. Round 4 cannot be traced

- **Status**: done (`8cd5191a`)
- **Where**: `docs/STATUS.md:7`, commits `60c78671..90c63662`
- **Problem**: Rounds 1–3 recorded item IDs and completion hashes in `docs/review-*.md` in both languages. Round 4 has no document, and its commits carry no item IDs. Which commit closes each of the "6 items" in `STATUS.md` cannot be traced.
- **Fix**: Use this document for the record, and tie each fix to its ID (`AB5-*`) and commit hash.
- **Trace of `60c78671..90c63662` ("6 items" in prior `STATUS.md`)**:
  1. `NativeProc` re-entry contract comment and test continuation `RootScope` protection: `60c78671` (follow-up: `AB5-I01` / `AB5-I02` in `97e225b0`, `79b029cb`).
  2. Defensive `cont != kRegFrame` and `push_catch` `kNativeBit` asserts: `60c78671` (follow-up: `AB5-I03` in `59ecb2dd`).
  3. Aligned `operator new`/`delete` UB-free padding and rejected-alignment tests in `embody_alloc_test`: `931a08d2` (follow-up: `AB5-m06` in `f7c733a9`).
  4. `GoalStackGuard` RAII unwinding on `ResourceLimit` in `write_portray::run_goal`: `86a1bf51` (follow-up: `AB5-m01` / `AB5-m02` / `AB5-m03` / `AB5-m07` in `5a896905`).
  5. `is_builtin_procedure` comment and `write_goal_frame` assert: `86a1bf51` (follow-up: `AB5-m04` in `5a896905`, `79b029cb`).
  6. `README.md` / `README.ja.md` `7,420/7,420` differential test agreement count sync and `STATUS.md` update: `90c63662`.

### AB5-m06. Commit message and counting in `embody_alloc_test`

- **Status**: done (`f7c733a9`)
- **Where**: `tests/cpp/embody_alloc_test.cpp:44-60` (`alloc_aligned_counted`)
- **Problem**:
  1. The `931a08d2` message says the `uintptr_t` conversion was removed, but `base_addr` still uses `std::bit_cast<std::uintptr_t>`. Using it for the padding is reasonable, but the message is wrong.
  2. `++g_news` runs before the alignment check, so rejected requests also count as allocations.
- **Fix**: Describe the change accurately when it is next recorded. Either increment `g_news` only after the checks, or say in the comment that it counts attempts.

### AB5-m07. Hand-built goal frame in the unwind test

- **Status**: done (`5a896905`)
- **Where**: `tests/cpp/choice_exit_test.cpp:120-123`
- **Problem**: The test fills only the argument words of the frame from `allocate_words` and leaves the head words (`at`, `at + 1`) uninitialized. It depends on `run_builtin` not reading them, so it breaks easily when the frame layout changes.
- **Fix**: Build the frame with `write_goal_frame`.
