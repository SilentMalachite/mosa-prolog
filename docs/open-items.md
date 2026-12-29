# Open Items

Details behind [STATUS.md](STATUS.md): open questions, active decisions, known limits, and
maintenance items. English only; delete items once resolved.

## Open questions for the owner

All items below currently run on **default A**.

### ISO & language semantics (see also [iso-notes.md](iso-notes.md))

- **Variable binding direction**: A — bind newer unbound variable to older (avoids long chains;
  changes some REPL variable names); B — revert to left-to-right binding.
- **`max_integer` / `min_integer` under `bounded = false`**: A — keep both flags at 64-bit bounds;
  B — remove both flags.
- **Out-of-range big integer vs. float**: A — convert to float (`float_overflow`); B — compare
  mathematically.
- **`length/2` conformance column**: A — count in library column; B — count in ISO column.
- **`setup_call_cleanup/3` bindings on cut**: A — keep cleanup bindings (ADR 0016); B — discard
  bindings on cut.
- **Debugger details**: A — keep current `spy/1`, `debugging/0`, `max_depth/1`, and `abort`
  cleanup defaults; B — adjust specific behaviors.

### Tools, tests, and reviews

- **Open review items**: 16 pending A/B items in [review-2026-11-20.md](review-2026-11-20.md)
  (including `H-40` gate and `M-59` below) plus 5 in [review-2026-11-23.md](review-2026-11-23.md)
  (`R-M01` shared-cell memory accounting, `R-M09` lone `;` after prefix ops, `R-M14` pretty-printed
  badge JSON, `R-L05` `system:import/1`, `R-N03` hidden `user:op/3` infix; `R-L17` is listed below)
  and 1 open design item (`R-L06`: directive recovery keeping outer load).
- **`mosatest` `->` then-branch under open query**: A — run judge-only `then` in scratch machine
  (keeps open query, but library calls inside `assertion/1` fail); B — run every `then` on main
  machine.
- **`mosatest` legacy lgtunit forms (`succeeds/1`, `fails/1`, `throws/2`, `R-L17`)**: A — keep
  excluded (36 files / 358 tests); B — include in ISO denominator and count load failures per file.
- **Conformance regression gate (`H-40`)**: A — compare pass rates only (SPEC Sec. 8); B — also
  reject smaller pass count or denominator.
- **Release note link base URL (`M-59`)**: A — keep upstream URL in
  `.github/scripts/release_notes.sh`; B — derive from `GITHUB_SERVER_URL` / `GITHUB_REPOSITORY`.

## Active design decisions

- **Core & VM**: Load nesting capped at 64 open files; re-consulting under a choice point is
  refused; failed goal loads print one diagnostic to `user_error`; message rendering runs on an
  isolated `render_only` machine so user modules stay clean; debugger load rollbacks restore
  on/off, mode, and `leash/1` (keeping spy points on surviving modules); choice-point `Entry` split into 160-byte
  move-only `Entry` (POD fields + `unique_ptr<EntryAux>`) plus heap-counted `EntryAux`
  (`aux == nullptr` on `Pick::Native` and clause scans, ADR 0032).
- **Parser & writer**: Invalid UTF-8 bytes in external atoms print by code value as valid UTF-8;
  `max_depth` prints `...` for deep cycles and `_` within depth.
- **`mosac` & tools**: Flat open-addressing dispatch (>=8 keys) on the first non-meta-wrapped
  discriminating argument `key_arg` (lazy keyless merge on arg 0; keyless-free `key_arg >= 1` only
  fails fast on zero candidates and otherwise tries all clauses like the interpreter, ADR 0009,
  0032); zero-allocation 61-bit small-integer arithmetic fast paths and inline basic built-ins
  (`true/0`, `=/2`, 8 unary type tests) with `cleanup_pending` yield (ADR 0009, 0016); `arity <= 16`
  argument registers (`!prefers_heap`, checking `key_arg` eligibility and arg-0 keyless clauses)
  with spill-on-choice/IR/cleanup/park/load, O(1) unit resolution, and `kTailLoopBudget = 64`
  self-tail loops (ADR 0031, 0032); clauses with >2^20 resume frame cells fall back to IR; lockless
  `<hash>/current` build cache; CTest parallel jobs fixed at 4 across all presets; `test/1` counted
  in ISO conformance suite (denominator 2,334).
- **Native runtime assertions** in `runtime.hpp` use `static inline` accessors so generated code
  and `libmosa` can use different `NDEBUG` settings. In particular, `mosac run --debug` enables
  checks in generated code even with a Release runtime. `mosatest --diff` matches the runtime
  configuration (`$<CONFIG>`, falling back to `NDEBUG`). In CI, `linux-asan` exercises both sets
  of checks in Debug builds via the `NativeProc` tests and `diff_codegen_smoke`.

## Known limits

### Runtime, memory, and big integers

- **Cyclic goal detection**: Multi-`if/3` cycles, cycles through built-in meta-predicate arguments,
  and leaf-only cycles of period >32 are not caught before running.
- **Cyclic term unification/comparison**: Coprime-period cyclic terms take quadratic time (stopped
  by `--heap-max`).
- **Deep `catch/3` re-throws**: Re-throwing inside recovery nests on the C++ stack (~2,000 deep on
  a 1 MiB stack).
- **Memory outside `--heap-max`**: Parser frames during `consult`, very long tokens, and radix
  formatting buffers for huge big integers are not fully counted toward `--heap-max`. Big-integer
  arithmetic copies operands, limiting single values to roughly 1/2–1/3 of `--heap-max`, and
  decimal text conversion is quadratic.
- **DCGs**: `assertz/1` does not translate `-->` rules (use `expand_term/2` from `library(dcg)`).

### I/O, REPL, modules, and debugger

- **REPL column tracking**: Answers and prompts bypass `user_output`, so `~N` after a non-newline
  output can emit a blank line.
- **Multiple streams on one file**: At `halt`, the later-opened stream wins (`close/1` and
  `flush_output/1` let the latest write win).
- **Debugger**: Library internals, `system:` goals, and compound `Lib:G` calls are not boxed;
  paused ports read leftover characters from `get_char/1` on the same line. With an attached
  `DebugConsole` (embedded callers or C++ tests), flattened `Lib:G` calls to startup-loaded
  libraries inside translated non-library predicates become direct `GoalRef` calls in `Lib` and
  skip the ADR 0028 boundary `DebugBox`; CLI `mosac build` (including `--interactive`) does not
  attach a `DebugConsole` and is unaffected (future `--interactive` wiring should keep a
  cross-library flag on `NativeCall` to push a `':'(Lib, G)` frame).

### `mosac` and `mosatest`

- **Codegen limits**: Clauses with >64 nested C++ levels, >65,535 resume points, or >2^20
  frame cells run as IR. Japanese predicate names over ~227 characters can hit MSVC's
  2,048-character identifier limit.
- **GC-stress tail loop**: Under `MOSA_GC_STRESS=1` (`gc_trigger == 0`), `can_tail_loop` always
  yields on step 1; this is safe because the tail loop has no safepoint, and the loop path is
  tested under normal runs and `native_tail_test`.
- **Goal-form loads in `mosac`**: Plain-path files in goal loads or untaken `:- if` branches are
  not bundled (read from CWD at runtime); unqualified calls to goal-loaded libraries emit
  undefined-call warnings.
- **Build cache & packaging**: Interrupted builds leave `.mosac-cache/<hash>/w-*` until `--clean`
  or a build a day later; `mosac dist` zip archives do not support Zip64 (>4 GiB).
- **`mosatest` scratch execution**: Plain goals after an open choice point run in a scratch
  machine without library modules and do not propagate bindings back.

## Maintenance and technical debt

- **Split before next edit**: `tests/cpp/stream_budget_test.cpp` (772 lines),
  `tests/cpp/native_reg_test.cpp` (772 lines), `src/machine/manual_check.cpp` (757 lines),
  `tests/cpp/native_test.cpp` (750 lines), and `tests/cpp/choice_slim_test.cpp` (749 lines).
- **Unverified environments**: Clean Windows machine build, Japanese Windows console (`chcp 932`),
  aarch64 Linux, and NMake `--runtime-source` with non-ASCII paths.
- **Performance watch**: Monitor CI sanitizer latency on `message_ops`.
- **Small cleanups**: Centralize `kMaxArity = 1024`, avoid rewriting links inside code spans in
  `.github/scripts/release_notes.sh`, and fix operator leak on failure in `writeq_minus_postfix`.
