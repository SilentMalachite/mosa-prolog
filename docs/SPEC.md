English | [日本語](SPEC.ja.md)

# Mosa Prolog Specification (SPEC)

Technical specification for **Mosa Prolog** (`mosa-prolog`), an ISO/IEC 13211-1 Prolog system written in C++20. Agent workflow rules and repository layout live in [AGENTS.md](../AGENTS.md).

## 1. Goals and non-goals

**Naming**: commands `mosa` (interpreter), `mosac` (compiler), `mosatest` (test runner); runtime `libmosa`; public headers `include/mosa/`; C++ namespace `mosa`; environment variable prefix `MOSA_`.

**Goals (in priority order)**

1. Conform to ISO/IEC 13211-1 (core + Cor.1–3) with a high pass rate on public conformance suites.
2. Support Japanese and UTF-8 natively across atoms, identifiers, I/O, and file paths (code-point semantics).
3. Provide a practical predicate-based module system (13211-2 syntax, SWI-Prolog semantics).
4. Compile Prolog programs via portable C++20 into standalone executables in a single `mosac` command.
5. Run the interactive interpreter (`mosa`) and compiled executables (`mosac`) on the same runtime so results always match.

**Non-goals**

- CLP(FD), tabling, multithreading / parallel execution
- External libraries beyond the C++20 standard library and CMake (no ICU, Boost, or GMP)
- GUI, IDE plugins, or cross-compilation
- OS-specific code outside `src/platform/`

## 2. Deliverables and build environments

All deliverables are built from a single CMake project:

| Deliverable | Role | Form |
| --- | --- | --- |
| `libmosa` | Runtime (terms, heap, GC, unification, solver, built-ins, streams, modules) | Static library |
| `mosa` | Interactive interpreter (REPL, `consult/1`, `-g`, `-t halt`, scripts, debugger) | Executable |
| `mosac` | Prolog-to-C++20 compiler (`build`, `run`, `emit`, `dist`, `toolchain`) | Executable |
| `mosatest` | Test runner (unit/Prolog tests, conformance suite, differential tests, manual check, benchmarks) | Executable |
| `mosa-mcp` | MCP server over stdio JSON-RPC 2.0 (`check_kb`, `reason`, `diagnose`, `what_if`; ADR 0033) | Executable |

**Supported build environments (CI on all three OSes)**

| OS | Compiler | Notes |
| --- | --- | --- |
| macOS 26+ (Apple Silicon) | Xcode 26+ / Command Line Tools (Apple Clang 17) | Primary dev environment |
| Linux (Ubuntu 24.04) | GCC 13+ or Clang 17+ | Reference CI environment |
| Windows 11 (x64) | MSVC 2022 (v17.8+) | Requires `/utf-8 /permissive- /Zc:__cplusplus` |

- Standard: C++20 (`-std=c++20` / `/std:c++20`), no compiler extensions (`__int128`, GNU extensions, etc.).
- Required tools: CMake 3.25+ and a compiler above (Ninja recommended on macOS/Linux).
- Warnings: `-Wall -Wextra -Wpedantic` (`/W4` on MSVC), treated as errors in CI.
- Generated C++ obeys the same rules and includes only `<mosa/runtime.hpp>`.
- All text files use UTF-8 without BOM.

## 3. Language scope

The core follows **ISO/IEC 13211-1:1995** with Cor.1 (2007), Cor.2 (2012), and Cor.3 (2017) (Corrigenda take precedence). Interpretation notes are recorded in [iso-notes.md](iso-notes.md).

### ISO core coverage

- **Syntax (Ch. 6)**: tokenization, operator precedence (`op/3`), quoted atoms, escapes (`\x...\`, `\uXXXX`, `\UXXXXXXXX`), `0'c`, `{}`/`[]`, `end_of_file`.
- **Terms & unification (7.3)**: standard unification without occurs check, plus `unify_with_occurs_check/2`, `subsumes_term/2`, `acyclic_term/1`.
- **Execution (7.7)**: SLD resolution, cut (`!`), `catch/3`/`throw/1`, local cuts in `call/1..8`.
- **Errors (7.12)**: `error(Formal, Context)` covering all ISO Formal error terms.
- **Arithmetic (Ch. 9)**: arbitrary-precision integers (`bounded = false`, ADR 0025), IEEE 754 double floats, and all ISO/Cor.2 evaluable functors.
- **Built-ins (Ch. 8)**: full ISO built-in set (see Section 7).
- **Flags (7.11)**: ISO flags (`bounded`, `max_integer`, `min_integer`, `integer_rounding_function`, `char_conversion`, `debug`, `max_arity`, `unknown`, `double_quotes`) plus `encoding` (`'UTF-8'`), `version`, `version_data`, `dialect` (`mosa`), `iso` (`true`), `japanese_punctuation`, `message_language`, `invalid_utf8`, `trace_gc`, and `argv`.
- **Directives (7.4.2)**: `dynamic/1`, `discontiguous/1`, `multifile/1`, `op/3`, `char_conversion/2`, `initialization/1`, `set_prolog_flag/2`, `include/1`, `ensure_loaded/1`.

### Grammar rules (DCGs)

- `Head --> Body` clauses are translated at load time (ADR 0024, modeled on ISO/IEC 13211-3).
- `phrase/2,3` are built into `system`; `expand_term/2` is in `library(dcg)` (`term_expansion/2` and `goal_expansion/2` are not provided).
- `Name//Arity` is supported in module export/import lists and `dynamic`/`discontiguous`/`multifile` directives; `*->` works as soft cut in grammar bodies.

### Conditional compilation

Follows SWI-Prolog's conditional compilation model (ADR 0027) on every file-loading path (`mosa` and `mosac`):

| Directive | Behavior |
| --- | --- |
| `:- if(Goal)` | Evaluates `Goal` once in the current module (unless inside a skipped block); reads following terms if true, otherwise skips to matching `elif`/`else`/`endif`. |
| `:- elif(Goal)` | Evaluates `Goal` only if no earlier branch in the block matched. |
| `:- else` | Reads following terms if no earlier branch matched. |
| `:- endif` | Closes the conditional block. |

- Failing conditions are false; throwing conditions or `halt/0,1` fail/stop the load.
- Skipped branches do not execute directives or add clauses; syntax errors inside skipped branches are ignored up to the next `.` unless they leave a block unclosed.
- `if`/`endif` must balance within a single file. `:- module/2` must still be the first term of a module file.

### Implementation-defined decisions

| Item | Behavior |
| --- | --- |
| `max_arity` | `1024` |
| `double_quotes` default | `codes` (scoped per file/module) |
| `unknown` default | `error` (`error` and `fail` supported) |
| Character domain | Unicode scalar values U+0000–U+10FFFF (no surrogates) |
| Strings | No distinct string type; `"..."` follows `double_quotes` |
| Float formatting | Shortest round-trip (`std::to_chars`); `1.5NaN`, `1.0Inf`, `-1.0Inf` round-trip |
| Integer syntax | `0b`, `0o`, `0x`, `0'c`, `_` digit separators |
| Integers | Arbitrary precision (`bounded = false`); `max_integer`/`min_integer` remain 64-bit signed bounds. Results are bounded only by `--heap-max`; converting an out-of-range big integer to float raises `evaluation_error(float_overflow)` |

### Intentional deviations from ISO

- **Modules**: 13211-2 syntax with SWI-Prolog predicate-based semantics (Section 5).
- **Full-width symbols**: optional `japanese_punctuation` flag, off by default (Section 4).
- **Non-ISO predicates**: placed in `library(...)` modules and imported explicitly with `use_module`.
- The read-only `iso` flag (`true`) indicates ISO core semantics; there is no separate strict mode.

## 4. Japanese and Unicode support

Every character is a single Unicode scalar value (never a UTF-8 byte or UTF-16 code unit).

### Representation and character classes

- Atoms store UTF-8 bytes without NFC/NFD normalization; an ASCII-only flag enables O(1) indexing in `sub_atom/5`.
- Unicode tables (`src/unicode_tables.inc`) are generated offline by `tools/gen_unicode_tables.py` from `UnicodeData.txt` (version pinned in [unicode-version.md](unicode-version.md)) so builds do not require Python or ICU.

| ISO class | Unicode categories | Examples |
| --- | --- | --- |
| Lowercase (atom start) | `Ll`, `Lo`, `Lm`, `Nl`, plus `Mn`/`Mc` (non-initial) | `親`, `たろう`, `カタカナ`, `ß` |
| Uppercase (variable start) | `Lu`, `Lt` | `X`, `Ä`, `Σ` |
| Digits | ASCII `0`–`9` only | `123` |
| Symbol characters | 12 ISO graphic chars + non-ASCII `Sm`, `So`, `Pd`, `Po` | `+`, `→`, `≠`, `∧` |
| Layout (whitespace) | `Zs`, `Zl`, `Zp` + ASCII layout controls | includes U+3000 |

- Because Japanese has no letter case, `太郎` is an **atom**; Japanese variable names begin with `_` (e.g. `_太郎`).
- Default `char_conversion/2` is the identity map.

### Full-width symbol mode (`japanese_punctuation`, default `false`)

When `true`, the lexer maps the following full-width characters to ASCII equivalents (`writeq/1` always emits ASCII):

| Full-width | ASCII |
| --- | --- |
| `（` `）` | `(` `)` |
| `［` `］` | `[` `]` |
| `，` `、` | `,` |
| `。` | `.` (clause terminator only, not decimal point) |
| `：` | `:` |
| `「` `」` | `'` `'` (quoted atom, non-nesting) |

### I/O and display width

- Text streams default to `encoding('UTF-8')` (accepting `'UTF-8'`, `utf8`, and `'utf-8'` as input), and text file streams support `open/4` `bom(true/false)` (default `true` on read, `false` on write; ignored on append and binary). Invalid UTF-8 raises `representation_error(character)` (or substitutes U+FFFD when `invalid_utf8` is `replace`).
- On Windows, `src/platform/console.cpp` configures UTF-8 console I/O (`SetConsoleCP(65001)`, `ReadConsoleW`) and binary mode on standard streams so line endings and `0x1A` match POSIX. File paths use `std::filesystem::path` with full Unicode support.
- `syntax_error` reports line and code-point column numbers. `format/2,3` tab stops (`~t~|`, `~+`) account for East Asian display width (`W`/`F` = width 2).

## 5. Module system and standard libraries

One file defines one module. Semantics follow SWI-Prolog's predicate-based modules.

### Declarations

```prolog
:- module(family, [parent/2, grandparent/2, op(700, xfx, is_a)]).
:- use_module(library(lists)).
:- use_module(names, [split_name/3 as split]).
:- use_module(names, except([reading/2])).
:- reexport(library(pairs)).
:- meta_predicate all_match(1, ?).
:- export(extra_pred/1).
```

### Resolution and scoping

1. `system` (built-in predicates and control constructs; cannot be redefined).
2. The calling module's own and imported predicates (import name conflicts raise `permission_error` at load time).
3. The module's default import source (normally `user`, whose default is `system`).

- `M:G` executes `G` in module `M` (`existence_error(module, M)` if unknown).
- `meta_predicate/1` (`:`, `0`–`9`, `^`, `//`) qualifies arguments with the caller's module.
- `op/3` is module-local; exported operators (`op(P, T, N)`) propagate on `use_module/1`, `except/1`, and `reexport/1`. `user` operators are visible everywhere except when loading `library(...)` files.
- `double_quotes` and `japanese_punctuation` are saved and restored per loaded file.
- `use_module/1,2` and `ensure_loaded/1` work both as directives (relative to the loaded file) and as goals (relative to the working directory; failed goal loads print a diagnostic once to `user_error` and fail).
- `reexport/1,2` re-exports predicates pointing directly to their defining module so diamond imports do not conflict (ADR 0026).
- Nested file loads are capped at 64 open files; cyclic loads and heap-limit aborts roll back cleanly.

### Module introspection (`system`)

| Predicate | Mode | Summary |
| --- | --- | --- |
| `strip_module/3` | `(?Term, ?Module, ?Plain)` | Strips leading `M:` qualifiers (defaults to context module). |
| `context_module/1` | `(?M)` | Unifies `M` with the current context module. |
| `module_property/2` | `(?M, ?Prop)` | Enumerates `file(F)`, `exports(L)`, and `exported_operators(L)` for `module/2` modules. |
| `import/1` | `(+M:PI)` | Imports one exported predicate from `M` into the context module. |

### Standard libraries (`lib/`)

Libraries are written in Prolog and searched in `$MOSA_LIB` and `lib/` next to the executable (or bundled inside `mosac` executables):

| Module | Key predicates |
| --- | --- |
| `library(lists)` | `append/3`, `member/2`, `memberchk/2`, `length/2`, `nth0/3`, `nth1/3`, `last/2`, `reverse/2`, `msort/2`, `sum_list/2`, `max_list/2`, `list_to_set/2` |
| `library(apply)` | `maplist/2..5`, `foldl/4..6`, `include/3`, `exclude/3` |
| `library(between)` | `between/3`, `succ/2`, `plus/3` |
| `library(format)` | `format/1,2,3` (`~w`, `~p`, `~q`, `~k`, `~W`, `~a`, `~d`, `~D`, `~r`, `~R`, `~f`, `~e`, `~E`, `~g`, `~G`, `~s`, `~c`, `~i`, `~n`, `~N`, `~t`, `~\|`, `~+`) |
| `library(strings)` | `atomic_list_concat/2,3`, `split_atom/4`, `upcase_atom/2` |
| `library(json)` | `json_atom/2`, `json_codes/2`, `json_read/2`, `json_write/2` |
| `library(svg)` | `svg_atom/2`, `svg_codes/2`, `svg_write/2`, `svg_file/2` |
| `library(html_canvas)` | `html_canvas_atom/2`, `html_canvas_codes/2`, `html_canvas_write/2`, `html_canvas_file/2` |
| `library(dcg)` | `expand_term/2` |
| `library(japanese)` | `ひらがな_カタカナ/2`, `全角_半角/2`, `読み幅/2` |
| `library(pairs)` | `pairs_keys_values/3`, `pairs_keys/2`, `pairs_values/2`, `group_pairs_by_key/2`, `transpose_pairs/2`, `map_list_to_pairs/3` |
| `library(assoc)` | 18 AVL-tree predicates (`empty_assoc/1`, `list_to_assoc/2`, `get_assoc/3,5`, `put_assoc/4`, `del_assoc/4`, `map_assoc/2,3`, ...) |
| `library(ordsets)` | 20 ordered-set predicates (`is_ordset/1`, `list_to_ord_set/2`, `ord_union/2..4`, `ord_intersection/2..4`, `ord_subtract/3`, ...) |

## 6. Architecture

### Pipeline

1. **Lexer** (`src/read/`): UTF-8 to tokens using Unicode character tables.
2. **Reader** (`src/read/`): iterative frame-based Pratt parser supporting deep terms and `read_term/3` options.
3. **Loader** (`src/machine/`): directives, conditional compilation, modules, and DCG translation.
4. **Clause compiler** (`src/machine/`): lowers clauses to shared IR with first-argument indexing.
5. **Execution**: `mosa` interprets the IR directly; `mosac` generates C++20 from the same IR.

### Runtime (`libmosa`)

| Component | Design |
| --- | --- |
| `Cell` | 64-bit tagged value (3-bit tag: `REF`, `ATOM`, `INT` 61-bit immediate, `STR`, `LIS`, `FLT`, `BIG`; out-of-range int64s are boxed). ADR 0001, 0002, 0025. |
| Heap & GC | Contiguous reserved virtual address space committed on demand (default limit 4 GiB, `--heap-max` / `MOSA_HEAP_MAX`). Reclaimed on backtracking and by a safe-point sliding mark-and-compact GC (ADR 0010, 0031, 0032). |
| Trail & choice points | Conditional trailing; choice points store continuation, trail/heap marks, clause cursor, and cut barrier (cold fields split into `EntryAux`, ADR 0032). |
| Execution model | Binarization + explicit continuations in a non-recursive trampoline loop (ADR 0003, 0009, 0011, 0031, 0032). |
| Exceptions | Prolog `throw/1` unwinds `catch` frames on the choice point stack. C++ exceptions are reserved for fatal runtime limits (`heap_limit`). |
| Streams | Tagged `Stream` value structs supporting files (chunked reads), standard I/O, and memory streams (ADR 0005). |

### Compiler (`mosac`)

- Generates one C++ unit per module (`u0.cpp`/`u0.hpp`, `u1.cpp`/`u1.hpp`, ...; ADR 0030) plus `main.cpp` and `CMakeLists.txt`. Prebuilt standard libraries use mangled module names (`mosa_gen::mlists`, etc.).
- Static predicates compile to C++ state machines (`rt::NativeProc`); dynamic/asserted clauses run via IR on the same `Machine`.
- Subcommands: `build` (default, static `-O2` / `/MT`), `run`, `emit`, `dist` (self-contained release archive, ADR 0023), `toolchain`.
- Compiler search order: `--cxx` → `MOSA_CXX` → `CXX` → OS default (`clang++`, `g++`, or MSVC via `vswhere`). CMake is optional; `mosac` invokes the compiler directly when CMake is absent.
- Conditional compilation evaluates conditions at build time to choose translated units and again at startup so executables always match `mosa` (ADR 0027).

### Debugger (`mosa`)

- Active only in the `mosa` CLI session via `DebugConsole` (ADR 0028); `mosac` executables, `mosatest`, and embedded `Machine` instances have zero output change.
- Uses box sentinels (`Pick::DebugBox`, `Ctrl::DebugExit`, `Pick::DebugRedo`) to trace `call`, `exit`, `redo`, `fail`, and `exception` ports with minimal overhead when disabled or leaping.
- `abort` (`a`) raises `StopKind::Abort`, running pending `setup_call_cleanup/3` cleanups before returning to the prompt.
- Port display uses `write_term` with `max_depth(10)`.

### Source layout

| Directory | Contents |
| --- | --- |
| `include/mosa/` | Public headers (`runtime.hpp` for generated code, `mosa.hpp` for embedding) |
| `src/core/` | `Cell`, heap, GC, trail, atom table, unification |
| `src/read/` | Lexer, iterative reader, operator table, Unicode tables |
| `src/write/` | `write_term/3`, `writeq`, float formatting |
| `src/machine/` | Trampoline, choice points, `catch`/`throw`, IR, clause compiler, indexing, debugger |
| `src/builtins/` | Built-in predicates grouped by ISO chapter |
| `src/module/` | Module table, import resolution, `meta_predicate` |
| `src/codegen/` | IR → C++20 code generator and `mosac` driver |
| `src/mcp/` | MCP server (`mosa-mcp`), JSON-RPC layer, sandbox, proof recorder, reasoning tools |
| `src/platform/` | OS-specific code (console, virtual memory, process spawning, paths) |
| `lib/` | Prolog standard libraries and message catalogs (`messages_en.pl`, `messages_ja.pl`) |

## 7. Built-in predicates and error system

### Implementation stages

| Stage | Clause | Predicates |
| --- | --- | --- |
| A | 7.8, 8.2–8.5, 8.15 | Unification (`=/2`, `\=/2`, `unify_with_occurs_check/2`, `subsumes_term/2`), type tests (`var/1`..`callable/1`, `acyclic_term/1`, `is_list/1`), comparison (`@</2`..`compare/3`, `==/2`, `\==/2`), term ops (`functor/3`, `arg/3`, `=../2`, `copy_term/2`, `term_variables/2`), control (`true`, `fail`, `!`, `,`, `;`, `->`, `*->`, `if/3`, `catch/3`, `throw/1`, `call/1..8`, `\+/1`, `once/1`, `repeat/0`, `halt/0,1`) |
| B | 8.6–8.7, 8.16, 9 | `is/2`, arithmetic comparisons, all ISO/Cor.2 arithmetic functions, atom/number processing (`atom_length/2`, `atom_concat/3`, `sub_atom/5`, `atom_chars/2`, `atom_codes/2`, `char_code/2`, `number_chars/2`, `number_codes/2`, `atom_number/2`) |
| C | 8.8–8.10 | Database (`clause/2`, `current_predicate/1`, `asserta/1`, `assertz/1`, `retract/1`, `retractall/1`, `abolish/1`), all-solutions (`findall/3,4`, `bagof/3`, `setof/3`) |
| D | 8.11–8.14 | Streams (`open/3,4`, `close/1,2`, `stream_property/2`, ...), char/byte I/O, term I/O (`read_term/2,3`, `write_term/2,3`, `op/3`, `char_conversion/2`, ...) |
| E | 7.4.2, 8.17 | Flags (`set_prolog_flag/2`, `current_prolog_flag/2`), loading (`consult/1`, `[File]`, `ensure_loaded/1`, `include/1`, `initialization/1`, `dynamic/1`, `discontiguous/1`, `multifile/1`) |
| F | Sec. 5 | Modules (`module/2`, `use_module/1,2`, `reexport/1,2`, `current_module/1`, `module_property/2`, `predicate_property/2`, `meta_predicate/1`, `export/1`, `strip_module/3`, `context_module/1`, `import/1`) |
| G | Utilities | `sort/2`, `keysort/2`, `sort/4`, `msort/2`, `forall/2`, `nb_setval/2`, `nb_getval/2`, `tab/1,2`, `term_to_atom/2`, `numbervars/3`, `setup_call_cleanup/3`, `garbage_collect/0`, `statistics/2`, `phrase/2,3`, plus `library(*)` |
| H | Debugger | `trace/0`, `notrace/0`, `debug/0`, `nodebug/0`, `spy/1`, `nospy/1`, `nospyall/0`, `leash/1`, `debugging/0`, and `write_term` `max_depth/1` |

### Error system rules

- All errors throw `error(Formal, context(PI, Extra))` (syntax errors use `syntax(stream(S, Line, LinePos, CharNo), Token)` in `Extra`, ADR 0007).
- Argument validation follows ISO's exact checking order (`8.x.y.3 Errors`).
- C++ built-ins throw only through `throw_error` and `make_*_error` helpers (no raw atom string literals).
- Uncaught exceptions and diagnostics are formatted from `lib/messages_en.pl` and `lib/messages_ja.pl` according to `message_language` (default from `LANG` or Windows display language).

## 8. Test strategy

| Layer | Location | Command | Purpose |
| --- | --- | --- | --- |
| 1. C++ unit tests | `tests/cpp/` | `ctest` | Core runtime components (minimal `harness.hpp`, no external framework) |
| 2. Prolog tests | `tests/pl/` | `mosatest tests/pl/` | Chapter-by-chapter tests (`test(Name, Goal, Expected)`), including `japanese.pl` |
| 3. Conformance suite | `tests/conformance/logtalk/` | `mosatest --suite tests/conformance` | Bundled Logtalk suite (Apache-2.0); writes `docs/conformance.md` and badge JSONs (ISO floor ≥ 90%, no regressions) |
| 4. Differential tests | `tests/pl/`, `tests/conformance/` | `mosatest --diff` | Byte-for-byte comparison between `mosa` and `mosac` executables |
| 5. Manual verification | `docs/manual/` | `mosatest --manual docs/manual` | Runs all interactive and CLI examples in both English and Japanese manuals |

- CTest presets run tests in parallel with per-test timeouts. CI also runs GC-stress jobs (`MOSA_GC_STRESS`) and a Linux ASan/UBSan job.
- Benchmarks (`bench/`) are tracked in [bench.md](bench.md); CI warns if a ratio regresses by ≥ 20%.

## 9. Development phases

All phases 0–14 are complete (see [STATUS.md](STATUS.md)).

| Phase | Milestone |
| --- | --- |
| 0 | Project skeleton, CMake presets, 3-OS CI, test harness |
| 1 | `Cell`, heap, atom table, unification, Unicode tables, lexer, reader, writer |
| 2 | Execution IR, clause compiler, trampoline, choice points, cut, `catch`/`throw`, REPL, `consult/1` |
| 3 | Full ISO built-in set, streams, flags, directives, error system (≥ 90% conformance) |
| 4 | Module system and initial `library(*)` modules |
| 5 | Conformance push, full-width symbol mode, Windows UTF-8 console, Japanese messages |
| 6 | `mosac` C++20 compiler, bundled runtime, differential tests (zero diff, ≥ 3× `nrev` speedup) |
| 7 | Mark-and-compact GC, iterative walkers, EN/JA manuals, `mosac dist`, release packages |
| 8 | Definite Clause Grammars (`-->`, `phrase/2,3`) |
| 9 | `subsumes_term/2`, `acyclic_term/1`, iterative frame reader, `Name//Arity`, `expand_term/2` |
| 10 | Arbitrary-precision integers (`BIG` cell, unbounded arithmetic, `bounded = false`) |
| 11 | Expanded ISO/library conformance scope and `format/1,2,3` directives |
| 12 | Goal-form `use_module`/`ensure_loaded`, `reexport/1,2`, module introspection built-ins |
| 13 | Conditional compilation (`if`/`elif`/`else`/`endif`) and `pairs`, `assoc`, `ordsets` libraries |
| 14 | Interactive debugger in `mosa` and `write_term` `max_depth/1` option |

**Invariants**: changing the `Cell` representation or IR requires an approved ADR in `docs/adr/`. Any conformance suite discrepancy must be documented in [iso-notes.md](iso-notes.md).
