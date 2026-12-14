English | [日本語](review-2026-12-14-round2.ja.md)

# Repository code review, round 2 (2026-12-14)

This review examined the whole repository on `main` at `d8b3ef06` (`mosa 0.5.5` plus the R01–R14 fixes from the [first review](review-2026-12-14.md)). Excluding items already documented in [open-items.md](open-items.md), [iso-notes.md](iso-notes.md), and pending questions from earlier reviews, it records **25 findings to fix** (4 P1, 19 P2, and 2 P3).

Recommended order: fix the four P1 issues first (standard-input hang, permanent REPL heap lockout, and two `mosatest` crashes), then address CR-05 through CR-08 where `mosa` and `mosac` disagree. Three items (CR-19, CR-21, and CR-25) include an A/B design or policy choice to settle before implementation.

In the [AGENTS.md](../AGENTS.md) audit, every hand-written source file is at or below 800 lines, every C++ function is at or below 60 lines, and there are zero uses of raw `new`/`delete`, `reinterpret_cast`, macros, C arrays, OS `#ifdef`s outside `src/platform/`, untagged `TODO`s, or raw error-atom literals outside the error helpers. No defects were found in the 64-bit `Cell` representation, Mark-and-Compact GC root/relocation handling, `BigInt` canonical normalization and arithmetic, ADR 0031 argument registers and self-tail loops, or the 170-key parity between [messages_en.pl](../lib/messages_en.pl) and [messages_ja.pl](../lib/messages_ja.pl).

| ID | Severity | Area | Finding | Fix required |
| --- | :---: | --- | --- | --- |
| CR-01 | P1 | Lexer / Reader | A lexical error inside quotes leaves the closing quote unconsumed | Advance inside quote rules to the matching closing quote or raw newline |
| CR-02 | P1 | Heap / GC | `nb_setval/2` ignores `Heap::state()`, overwriting values and locking out the REPL | Add `state()` to `held_past_limit` and reset vector high-water marks on `drop_run` |
| CR-03 | P1 | `mosatest` | Expectation matching crashes (`SIGSEGV`) on cyclic and deep terms | Make `same_shape`, `subsumes`, `fold_minus`, and `binding_pairs` iterative with cycle memo |
| CR-04 | P1 | `mosatest` | Uncaught `ResourceLimit` in `suite.cpp` / `roundtrip.cpp` aborts (`SIGABRT`) the run | Catch `is_heap_exhaustion()` per test/file and in `main_mosatest.cpp` |
| CR-05 | P2 | `mosac` | Overwriting first-seen head variable slots reverses standard variable order | Use `rt::unify` instead of direct assignment when `state.allocated` is true |
| CR-06 | P2 | `mosac` | Re-exporting an aliased built-in or imported predicate fails `export_warnings` | Resolve module imports and built-in aliases in `export_warnings` |
| CR-07 | P2 | `mosac` | Symlinks in `$MOSA_LIB` fail standalone goal loads and can escape `library/` | Bundle requested library alias names and keep embedded keys under `library/` |
| CR-08 | P2 | `mosac` | Building `CMakeFiles.pl` (`cmakefiles.pl`) collides with CMake's directory | Place generated CMake runtime outputs in a separate subdirectory |
| CR-09 | P2 | Reader | Defining `op/3` on bracket characters turns unquoted brackets into operators | Exclude `TokenKind::Solo` brackets from operator lookup |
| CR-10 | P2 | Lexer | `char_conversion` alters `0'c` character-code bodies and escape sequences | Enable `FlagScope raw(raw_, true)` inside `Lexer::scan_char_code` |
| CR-11 | P2 | Reader | High-priority prefix `;` breaks `\+ ; b.` due to fixed `1200` in `can_start` | Pass the operand priority bound into `Reader::can_start` |
| CR-12 | P2 | Loader / VM | Re-consulting inside `with_output_to/2` or `once/1` fails with `predicate_running` | Skip `Pick::Capture` and `Pick::Once` in `take_over` |
| CR-13 | P2 | Modules / DB | `as (:-)` imports succeed, and `assertz/1` on an aliased `(:-)/2` raises `type_error` | Check `neck_static` in `add_import` and before head rewriting in `run_assert` |
| CR-14 | P2 | Modules | Re-exported built-ins lack `exported` in `predicate_property/2` and conflict on import | Check module exports for built-ins and set `Export::from` to `system` |
| CR-15 | P2 | Debugger | Aliases of unboxed built-ins get `DebugBox`es, and failed loads leave `SpyKey::via` stale | Check resolved names for boxing/`+` and call `respell_spies` in `reject_load` |
| CR-16 | P2 | REPL / I/O | `peek_char/1` after `read/1` causes the prompt to consume the returned newline | Coordinate returned-newline dropping and stream position updates with `user_input` |
| CR-17 | P2 | CLI (`-g`) | `-g` reads only the first term, turning `""` into `false.` and ignoring trailing tokens | Require `outcome.term` and verify the second `next()` reaches `eof` |
| CR-18 | P2 | Loader | File-loading predicates/directives and `library(...)` accept embedded NUL (`\0`) | Reject `'\0'` at the shared source-path entry points and `find_library_file` |
| CR-19 | P2 | Built-ins | `atom_number/2`, `number_chars/2`, and `number_codes/2` are not steadfast on `1.5NaN` | Choose A (both succeed) or B (both fail) and unify all three predicates |
| CR-20 | P2 | `lib/*.pl` | Early output unification breaks steadfastness in `lists`, `apply`, `ordsets`, `strings` | Build output lists before unifying and handle partial lists in `ord_selectchk/3` |
| CR-21 | P2 | `mosatest` | `japanese_punctuation` / `char_conversion` cause false passes; `--roundtrip` passes 0 cases | Use `query_exported`, reset lexical flags in `--diff`, and choose A/B for `--roundtrip` |
| CR-22 | P2 | Platform | Windows version probes omit `vcvarsall` `env`, and process logs follow symlinks | Pass `env` + check exit codes in `probe_version`; add `FILE_FLAG_OPEN_REPARSE_POINT` |
| CR-23 | P2 | Build / CI | CMake custom commands lack `VERBATIM`; CI skips `agreement.md`; `bench_compare.sh` order | Add `VERBATIM`, diff `docs/agreement.md` in CI, and read `mosac toolchain` |
| CR-24 | P3 | C++ API | `Machine::next()` ignores `halt_pending` set by `Machine::halt(code)` | Check and clear `halt_pending` at the start of `Machine::next()` |
| CR-25 | P3 | Docs | `qiita-optimization.md` lacks a language pair and cites 7,420 diff comparisons | Choose A (add exception to `AGENTS.md`) or B (add translation) and update count |

---

## P1 — Hangs, crashes, and REPL lockout

### CR-01  A lexical error inside a quoted token leaves its closing quote unconsumed, hanging `read/1` on `user_input` and swallowing later terms

When `Lexer::quoted_body` at `src/read/lexer_literal.cpp:388–423` encounters an invalid UTF-8 byte (`InvalidUtf8`), a bad escape such as `\z` (`BadEscape`), or a raw tab/newline (`IllegalCharacter`), it exits `FlagScope raw(raw_, true)` and fails immediately without consuming the rest of the quoted literal. `Reader::absorb_full_stop` (`src/read/reader.cpp:310–329`) then scans subsequent tokens outside quote mode, treating the token's own closing quote as a **new opening quote**.

As a result, the real full stop `.` and any following term are absorbed into an unterminated quote:

```sh
./build/mosa -g "open_string('X = ''a\\\\zb''. ok.', S), catch(read(S, _), E, true), read(S, Next), writeq(Next), nl" -t halt
```

The second `read(S, Next)` returns `end_of_file` instead of `ok`. The same occurs for a raw tab inside quotes, and inside `:- if(fail).` it swallows `:- endif.`.

On an open pipe or terminal (`user_input`), `intake_term` (`src/builtins/read_pred.cpp:462–505`) sees `consumed == slice.size()` because `. \n` was swallowed, so it never returns to `deliver` and blocks indefinitely in `pull_to_mark` until EOF. Even under `set_prolog_flag(invalid_utf8, replace)`, sending `X = 'a\xff'. \n` over an open pipe hangs instead of reading `X = 'a\uFFFD'`.

After recording an error in `quoted_body`, continue scanning under quote rules up to a raw newline or the matching closing quote (accounting for doubled quotes) before returning the failure.

### CR-02  `check_held_swap` omits `Heap::state()`, overwriting `nb_setval/2` values on stop and permanently locking out the REPL

`stop_past_limit` at `src/machine/gc.cpp:226–230` stops when `heap.size() + heap.held() + heap.state() > limit`, whereas `held_past_limit` (`src/machine/gc.cpp:261–277`, used by `check_held_swap` and `hold_answer_words`) checks only `heap.size() + held > limit` without `heap.state()`.

At the same time, `give_back` (`src/machine/state_count.cpp:76–83`) never shrinks or lowers `CountedVectors` when `capacity() <= kKeptItems` (64), and `drop_run` (`src/machine/engine.cpp:460–479`) does not reset `counted_vectors`. Once choice points or extras are used, up to ~2,880 words remain permanently in `Heap::state()`.

When `size + new_held <= limit < size + new_held + state`, `nb_setval/2` passes `check_held_swap`, overwrites the stored global value, and immediately hits `stop_past_limit` on the next safe point. Beyond violating the rollback guarantee on `nb_setval/2`, `held + state > limit` remains true after `drop_run`:

```sh
python3 -c '
lit20 = "[" + ",".join(f"X{j}" for j in range(20)) + "]"
lines = ["assertz(p(0)).", "assertz((p(N) :- N > 0, (M is N - 1, p(M) ; true))).", "once(p(55))."] \
  + [f"length(L, 1000), nb_setval(k{i}, L)." for i in range(1, 8)] \
  + [f"nb_setval(s{i}, {lit20})." for i in range(1, 14)] \
  + ["write(alive_check), nl.", "X = 1.", "nb_setval(k1, a).", "halt."]
print("\n".join(lines))
' | LANG=C MOSA_TRANSCRIPT=1 ./build/mosa --heap-max 1
```

After `nb_setval(s13, ...)` stops, every subsequent query—including `write(alive_check), nl.`, `X = 1.`, and even `nb_setval(k1, a).` to free memory—stops at step 0 until the process is restarted. Above capacity 64, `counted_vectors` also keeps up to 4× phantom peak words after a cut (`!`), causing an ~8.5 MiB live query after cutting 52,000 choice points to abort under `--heap-max 16`.

Include `machine.heap.state()` in `held_past_limit` and lower `counted_vectors` to actual live vector usage on `drop_run` and vector reclamation.

### CR-03  `lgt_same_shape` / `lgt_subsumes` and `fold_minus` / `binding_pairs` crash `mosatest` (`SIGSEGV`) on cyclic and deep terms

`same_shape` (`src/machine/lgt_shape.cpp:39–61`) and `subsumes` (`134–169`) recurse on the C++ stack without tracking visited pairs. If an expected `error(...)` or `ball(...)` pattern repeats a variable matched against a cyclic term, `same_shape(heap, X, X)` recurses infinitely:

```prolog
test(cyc, (X = f(X), throw(g(X, X))), ball(g(Y, Y))).
```

Running `./build/mosatest` on this file crashes with `SIGSEGV` (exit -11). The same path is reachable from `true(X == Y)` and `subsumes/2` in `src/machine/lgt_check.cpp:61, 84`.

In addition, while R14 made variable collection iterative in `make_exam`, `fold_minus` and `binding_pairs` (`src/machine/suite.cpp:168–217`) and `lgt_subsumes` still recurse natively on term depth; a 200,000-deep `f(f(...(1)...))` inside `ball(...)` also crashes `mosatest` with `SIGSEGV`. Convert these walkers to explicit stacks and record visited pairs in `same_shape` and `subsumes`.

### CR-04  Uncaught heap-limit exceptions in `mosatest <file|dir>` and `--roundtrip` abort the process (`SIGABRT`)

Unlike `iso_suite.cpp` and `diff.cpp`, `src/machine/suite.cpp:316–372` (`run_one`, `run_suite`), `src/main_mosatest.cpp:48–94`, `src/read/roundtrip.cpp:182–196`, and `src/machine/manual_check.cpp:555–583` do not catch `ResourceLimit` (`is_heap_exhaustion()`).

With `test(boom, (_X is 1 << 40000000000), true).` in `a.pl` and `test(after, fail, true).` in `b.pl`, `./build/mosatest <dir>` terminates with `SIGABRT` on `a.pl` and never runs `b.pl`. Catch `is_heap_exhaustion()` around each test/file and at the outer `main` boundary so `mosatest` reports a failure and continues.

---

## P2 — `mosa` / `mosac` disagreements and standalone build failures

### CR-05  Overwriting first-seen head variable slots in `mosac` reverses standard variable order

The clause compiler (`src/machine/compile.cpp:582–593`) numbers slots body-first, head-second, and both `mosa` (`enter_clause`) and `mosac` (`emit_slot_cells`) pre-allocate unbound REF cells in ascending slot address order. However, `match_var` at `src/codegen/emit_head.cpp:163–175` replaces a pre-allocated slot seen for the first time at depth ≥ 1 (`state.allocated == true`) via `v<slot> = <expr>;` instead of `rt::unify`.

```prolog
:- initialization(main, main).
p(f(Y, X), f(Z, _)) :- compare(O, Z, X), write(O), nl.
main :- p(A, A).
```

Unifying the first argument binds the caller's unbound `A` to `f(Y, X)`. In the second argument, `Y` extracted from `A` has a **newer** heap address than `Z`'s pre-allocated slot. `mosa` binds newer `Y` to older `Z` and prints `<`, whereas `mosac run` discards `Z` for `Y` and prints `>`. When `state.allocated` is true, unify via `rt::unify(machine, v<slot>, <expr>)`.

### CR-06  `mosac` rejects modules that re-export an aliased built-in (R08) or imported predicate

While `call_warnings` (`src/codegen/check.cpp:133–137`) checks `resolve_pred`, `export_warnings` (`169–172`) checks only `find_pred`, `declared_only`, and `is_builtin_procedure`. If `mid.pl` has `:- module(mid, [len/2]). :- use_module(library(lists), [length/2 as len]).` and `app.pl` calls `mid:len([a, b], N)`, `./build/mosa app.pl` prints `2` (exit 0), whereas `./build/mosac run app.pl` fails with `mid.pl:1:1: exported procedure mid:len/2 is not defined` (exit 1). Resolve module imports and built-in aliases in `export_warnings`.

### CR-07  Symlinks inside `$MOSA_LIB` fail standalone goal loads and can escape the `library/` key prefix

1. When `$MOSA_LIB/alias.pl` is a symlink to `helper.pl`, goal-form `use_module(library(alias))` records only the canonical `helper.pl` in `FileNote` (`src/machine/load_note.cpp:41, 49–54`) and has no parent `opening` for `embed_link`, emitting only `bundle_library("helper", ...)`. A standalone executable built with `mosac build` fails at runtime with `existence_error(source_sink, library(alias))` (`mosa` prints `ok`).
2. When a symlink inside `$MOSA_LIB` points outside `$MOSA_LIB` (e.g. `../real/helper.pl`), `embed_keys` (`src/codegen/project.cpp:124–137`) does not guard against a leading `..` from `lexically_relative`, producing `"library/../real/helper.pl"` (normalizing to `"real/helper.pl"`), which can collide with user files or fail `locate_bundled_plain` (`src/machine/native_library.cpp:126–136`). Register requested library alias names in the bundle table and keep all library embedded keys under `library/`.

### CR-08  Building `CMakeFiles.pl` (or `cmakefiles.pl` on macOS/Windows) fails due to CMake directory collision

R11 moved cached executables to `<work>/bin/`, but `cmake_head` (`src/codegen/project_main.cpp:168`) and `build_cmake` (`src/codegen/build.cpp:196–211`) still emit the intermediate binary at `<work>/build/<target>`. Because `target_name` (`src/codegen/project.cpp:293–307`) does not reserve `CMakeFiles`, running `./build/mosac run cmakefiles.pl` on macOS/Windows (or `CMakeFiles.pl` on Linux) collides with `<work>/build/CMakeFiles` and fails with `mosac_internal_error`. Set `RUNTIME_OUTPUT_DIRECTORY` to a dedicated subdirectory or use a fixed CMake target name.

---

## P2 — Lexer, reader, VM, modules, debugger, and CLI

### CR-09  Defining operators on bracket characters treats unquoted brackets as operators, breaking normal syntax and round-tripping

Under ISO/IEC 13211-1 6.4.2 and 6.5.3, the only unquoted solo characters that form name tokens are `;` and `!` (plus infix `|`); unquoted `(`, `)`, `[`, `]`, `{`, `}` (`TokenKind::Solo`) are bracket tokens. Because `Reader::follow` (`src/read/reader.cpp:291–294`) and `Reader::can_start` (`167–173`) look up operators on `TokenKind::Solo` brackets, `op(500, xf, ')')` breaks `f(a).` and the `writeq(')'((a,b)))` round-trip (`(a,b)')'`) with `syntax_error(unexpected_token)`, while `op(500, xfx, '(')` accepts unclosed `1 ( 2.` as `1'('2`. Restrict operator lookup to `TokenKind::Name` tokens, never `TokenKind::Solo` brackets.

### CR-10  `char_conversion` is applied to `0'c` character-code literals and their escape sequences

Under ISO 6.1.2(b) and 6.4.4, characters and escapes following `0'` are single-quoted characters exempt from `char_conversion`. `Lexer::scan_char_code` (`src/read/lexer_literal.cpp:207–235`) sets `FlagScope literal(fullwidth_, false)` without `FlagScope raw(raw_, true)`. With `char_conversion` on, `char_conversion(a, b)` turns `0'a` into `98` (while `'a'` stays `a`), and `char_conversion(n, x)` turns `0'\n.` into `syntax_error(bad_escape)`. Add `FlagScope raw(raw_, true)` in `scan_char_code`.

### CR-11  Adding a looser prefix operator on `;` breaks `\+ ; b.` due to fixed `1200` in `Reader::can_start`

By default `\+ ; b.` parses as `';'(\+, b)` with bare `\+` (priority 900, `fy`) as left operand. After `op(1000, fx, ';')`, prefix `;` cannot start an operand of `\+` (bound 900), yet `Reader::can_start` (`src/read/reader.cpp:167–173`, called from `parse_name` at `241–243`) checks `find_prefix(";", 1200)` with a fixed `1200` and pushes `\+` as a prefix frame, failing at `b` with `syntax_error(unexpected_token)`. Pass the allowed operand priority bound to `can_start`.

### CR-12  Re-consulting inside `with_output_to/2` (R03 regression) or `once/1` fails with `predicate_running`

`take_over` (`src/machine/load_clauses.cpp:34–42`) rejects replacing predicates under open choice points by scanning `machine.stack`, skipping only `Cleanup`, `Catch`, `CallCleanup`, `DebugBox`, and `DebugRedo`. `Pick::Capture` (introduced by R03 for `with_output_to/2`) and `Pick::Once` (`once/1`) hold no alternative solutions (`has_more` ignores them), yet are not skipped. Re-consulting inside `with_output_to/2` or `once/1` therefore fails with `predicate_running`. Skip `Pick::Capture` and `Pick::Once` in `take_over`.

### CR-13  `as (:-)` imports bypass built-in collision checks, and `assertz/1` on an aliased `(:-)/2` raises `type_error`

1. `add_import` (`src/module/import.cpp:124–126`) checks `is_builtin_procedure` for `as` aliases without `neck_static` (`(:-)/1,2`), allowing `use_module(library(lists), [reverse/2 as (:-)]), ':-'([1,2], X)` to succeed with `X = [2,1]`.
2. Importing `[(:-)/2 as neck2]` from `:- module(m_neck, [(:-)/2]).` and calling `assertz(neck2(1, 2))` rewrites the fact in `named_head` (`src/builtins/database.cpp:280`) into the rule `1 :- 2` before `compile_asserted`, raising `type_error(callable, neck2(1, 2))` instead of `permission_error(modify, static_procedure, (:-)/2)`. Handle `neck_static` consistently in `add_import` and `run_assert`.

### CR-14  Re-exported built-ins lack `exported` in `predicate_property/2` and conflict across modules

1. The `if (builtin)` branch of `run_predicate_property` (`src/builtins/module_prop.cpp:127–139`) does not check `exported_by`, so `predicate_property(lists:length(_,_), exported)` fails even though `module_property(lists, exports(Ex))` lists `length/2`.
2. `add_keys` (`src/module/qualify.cpp:76–82`) sets `Export::from` to the exporting module rather than `system` for built-ins, so importing two modules that both export `length/2` raises `permission_error(import_into, procedure, ...)` in `add_import` (`src/module/import.cpp:132–137`). Check `exported_by` for built-ins and record `system` as `Export::from`.

### CR-15  Aliases of unboxed built-ins receive `DebugBox`es, and failed loads leave `SpyKey::via` stale

1. `debug_wants_box` (`src/machine/debug_box.cpp:185–211`) checks `unboxed` on the unaliased `goal.name`. Importing `[(!)/0 as my_cut, call/1 as my_call]` boxes both under `trace`: `my_cut` trims its own `DebugBox` without an `Exit` port, and pressing `+` at `my_call(true)` registers `% Spy point on call/1` because `spy_command` (`src/builtins/debugger_pred.cpp:470–478`) lacks `debug_has_ports`.
2. When a reload updates `SpyKey::via` via `apply_imports` → `respell_spies` and then fails (e.g. `:- fail.`), `reject_load` (`src/machine/load.cpp:47–58`) restores `machine.modules` without calling `respell_spies(machine)`, leaving `SpyKey::via` pointing at the rolled-back name so `debug` (leap) misses the existing spy point.

### CR-16  `peek_char/1` right after `read/1` causes the prompt to consume the returned newline (R09 interaction)

`give_back` (`src/builtins/read_pred.cpp:414–420`) returns the newline read past a full stop to the console's `returned` buffer, where `Cursor::answer` (`src/machine/session.cpp:67–75`) normally drops it via `standard_input_drop_returned_line()`. If the same query runs `read(T), peek_char(C)`, `peek_char` moves that `\n` into `user_input`'s buffer (`streams.front().bytes`), so `standard_input_drop_returned_line()` finds nothing and `Cursor::line` (`38–47`) consumes `\n` as an Enter response to the `;` prompt:

```sh
printf 'foo.\n;\nhalt.\n' | LANG=C MOSA_TRANSCRIPT=1 ./build/mosa -g 'read(T), peek_char(C), (X = 1 ; X = 2)'
```

This stops at `X = 1.` instead of backtracking to `X = 2.` (`Cursor::line` also advances `input.cursor` without updating `line`, `line_pos`, or `char_no`). Synchronize returned-newline tracking and stream position accounting with `user_input`.

### CR-17  `-g` reads only the first term, turning `""` into `false.` and ignoring trailing syntax errors or extra goals

`command_goal` (`src/machine/session.cpp:289–317`) and `start_query` (`src/machine/query.cpp:51–61`) call `reader.next()` once. `-g ""` (or whitespace/comments only) passes `command_goal` with `outcome.eof == true` and exits 1 with `false.` instead of a syntax error (exit 2), while `-g "true. )))"` and `-g "true. throw(boom)"` ignore everything past the first period and exit 0 with `true.`. Require `outcome.term`, verify a second `reader.next()` reaches `eof` without error, and truncate the probe heap.

---

## P2 — Built-ins, standard libraries, test runner, OS, and build

### CR-18  File-loading predicates/directives and `library(...)` lack embedded-NUL (`\0`) checks

R01 added a `'\0'` check to `open/3,4` (`src/builtins/streams.cpp:443`), but `src/machine/consult.cpp:152–193`, `src/machine/load_use.cpp:128–154`, and `src/module/library_path.cpp:15–22` still pass NUL-containing strings through `std::filesystem::path`, where the OS truncates at `\0` and loads `'lib/lists.pl\0.nope'` or `library('lists.pl\0.nope')` as `lib/lists.pl`. Reject `'\0'` in all source-path and library-path entry points.

### CR-19  `atom_number/2`, `number_chars/2`, and `number_codes/2` are not steadfast on `1.5NaN`

`1.5NaN` round-trips lexically, while `do_unify(1.5NaN, 1.5NaN)` fails ([iso-notes.md](iso-notes.md) 7.2.2). In `src/builtins/atoms_number.cpp:224–234, 265–302`, `atom_number(A, 1.5NaN), A = '1.5NaN'` succeeds whereas `atom_number('1.5NaN', 1.5NaN)` fails; likewise `number_chars(1.5NaN, ['1','.','5','N','a',C]), C = 'N'` succeeds whereas `number_chars(1.5NaN, ['1','.','5','N','a','N'])` fails.

- Option A: succeed when both arguments are ground and the spelling matches `1.5NaN`.
- Option B: align with `NaN` non-unification so formatting a `NaN` into an unbound output also fails (or raises an error).

### CR-20  Early output unification breaks steadfastness in `library(lists)`, `apply`, `ordsets`, and `strings`

1. `list_to_set/2` (`lib/lists.pl:106–116`), `include/3` and `exclude/3` (`lib/apply.pl:121–139`), and the set operations in `lib/ordsets.pl:62–226` unify output cells element-by-element during traversal, binding shared input variables early: `list_to_set([X,a], S), S = [a]` fails while `list_to_set([Y,a], [a])` succeeds with `Y = a`.
2. `ord_selectchk/3` (`lib/ordsets.pl:90–105`) branches on `var(Set)` only, so for a partial list `ord_selectchk(b, S, [a,c]), S = [a|T]` succeeds with `T = [b,c]` while `S = [a|T], ord_selectchk(b, S, [a,c])` fails (and `ord_selectchk(b, [a|T], R)` does not terminate).
3. `chars_atoms/2` (`lib/strings.pl:42, 79, 119–122`) passes caller output elements directly to `atom_chars/2`, so `atomic_list_concat([1,Y], ',', '1,2')` raises `error(type_error(atom, 1), context(atom_chars/2, _))` instead of failing unification.

Construct result lists in fresh variables before unifying with the output argument, and handle partial-list tails in `ord_selectchk/3`.

### CR-21  `mosatest` and `--diff` mishandle `japanese_punctuation` and `char_conversion`, and `--roundtrip` passes on 0 cases

1. `canonical_options()` in `src/machine/suite.cpp:61–79, 270` and `src/machine/diff.cpp:65–70, 108–111` writes with `options.fullwidth = false`, leaving `'（'` unquoted as `atom(（)`. If an earlier test turns on `japanese_punctuation`, `test(t2, atom('（'), fail).` hits a syntax error in `query_written` that maps to `StopKind::Failure`, turning a failing test into a pass (exit 0). A file starting with `:- set_prolog_flag(japanese_punctuation, true).` passes `mosatest` but fails `--diff` with a syntax error on the appended clauses.
2. `diff.cpp:103–112` appends `exam.canonical` (already char-converted once) without resetting `char_conversion`, applying conversion a second time so chained conversions (`p -> q`, `q -> r`) compare identical `existence_error`s on `r/1` without running `q/1`. Also, `head_text` (`40–43`) places all named variables as arguments of `'$mosa_diff_goal'`, exceeding `max_arity` (1024) at 1,024 named variables.
3. `src/read/roundtrip.cpp:44–72, 182–196` ignores lines before `% case: ` and exits 0 when `examples.empty()`, so `./build/mosatest --roundtrip tests/pl/japanese.pl` checks 0 terms and exits 0.

Switch `suite.cpp` to `query_exported`, emit flag-reset directives before `--diff` clauses (packing many variables into a single list argument), and choose for `--roundtrip`:

- Option A: round-trip every term of ordinary `.pl` files when no `% case:` markers exist (matching [manual chapter 14](manual/en/14-reference.md)) and fail on 0 terms.
- Option B: keep `% case:` fixture syntax only, fail when 0 cases are found, and update manual chapter 14.

### CR-22  Windows toolchain version probes omit `vcvarsall` environment, and process log creation follows symlinks

1. In `src/platform/toolchain.cpp:450–470`, `find_toolchain` obtains the `vcvarsall.bat` environment `env` via `msvc_environment()`, but `probe_version(found->cxx)` and the `cmake --version` call invoke `capture` (`259–276`) without passing `env` (and MSVC `probe_version` at `298` does not check `!exited_abnormally(captured->code)`).
2. In `src/platform/process.cpp:134–139`, `inheritable` opens log files with `CREATE_ALWAYS` without `FILE_FLAG_OPEN_REPARSE_POINT` (unlike `create_private_file` at `212–213`), allowing callers that do not pre-create the file (`diff_tool.cpp:70`, `manual_check.cpp:360`) to overwrite a symlink target.

### CR-23  Missing `VERBATIM` in `CMakeLists.txt`, missing `docs/agreement.md` check in CI, and compiler order mismatch in `bench_compare.sh`

1. `mosa_lib_dir` (`CMakeLists.txt:51–54`) and `mosa_pl_units` (`258–265`) omit `VERBATIM` and path quotes, breaking Ninja shell invocations when paths contain spaces or parentheses.
2. `Check badges` in `.github/workflows/ci.yml:51` diffs `docs/agreement.json` without `docs/agreement.md`.
3. `detect_compiler` in `tools/bench_compare.sh:47–57` searches `clang++ g++ c++`, while `mosac build` defaults to `g++` before `clang++` on Linux (`toolchain.cpp:92`), misreporting the compiler when both are installed. Read the compiler from `mosac toolchain`.

---

## P3 — Embedding C++ API and documentation rules

### CR-24  `Machine::next()` ignores `halt_pending` set by `Machine::halt(code)`

`Machine::halt(int code)` (`src/machine/engine.cpp:452–456`) sets `halt_pending = true`. `open_query` (`src/machine/query.cpp:65–69`) checks `halt_pending`, whereas `Machine::next()` (`132–141`) checks only `halt_now` and `abort_now`. Check and clear `halt_pending` at the top of `Machine::next()`.

### CR-25  `docs/qiita-optimization.md` lacks an English/Japanese pair and cites the pre-R01 diff count (7,420)

[AGENTS.md](../AGENTS.md) requires English primary `*.md` files paired with `*.ja.md` translations outside its explicit exception list. `docs/qiita-optimization.md` (and the initial specification handoff document in `docs/`) is Japanese-only under a `.md` name, and line 13 still cites 7,420 differential comparisons instead of the current 7,435.

- Option A: list standalone articles/handoff notes as explicit exceptions in `AGENTS.md` (and `AGENTS.ja.md`) and update or date-qualify the count.
- Option B: provide paired `.md` and `.ja.md` files.

---

## Scope and verification method

- All tracked files were checked automatically against the line, function-length, prohibited-construct, built-in header, and translation-pair rules, followed by subsystem reviews across (1) core/heap/GC/BigInt, (2) lexer/reader/writer/Unicode, (3) VM/loader/modules/debugger/CLI, (4) built-ins/streams/standard libraries, (5) `mosac` codegen/native runtime, and (6) `mosatest`/platform/build/CI/docs.
- 22 findings (CR-01 through CR-21 and CR-25) were reproduced on macOS using the built Release binaries (`./build/mosa`, `./build/mosac`, `./build/mosatest`) and disposable temporary directories. CR-22 (Windows-only paths), CR-23 (CMake/CI/Linux environment), and CR-24 (C++ embedding `halt` → `next` sequence) were verified by code inspection.
- Native Linux/Windows builds and full-suite ASan/UBSan or `MOSA_GC_STRESS=1` runs were not executed during this review. Open items already tracked in `docs/review-2026-11-20.md` and `docs/review-2026-11-23.md` (such as `m:p --> [a]` defining `(:)/4`) were excluded to avoid duplication.
