English | [日本語](CHANGELOG.ja.md)

# Changelog

All notable changes to Mosa Prolog are documented here.
For supported platforms and installation steps, see [Chapter 2 of the manual](docs/manual/en/02-install.md).

## 0.7.0 (2027-01-02)

This release adds `mosa-mcp`, a zero-dependency C++20 Model Context Protocol (MCP) server that provides AI agents with deterministic ISO Prolog reasoning, exact proof trees, failure diagnostics, and counterfactual comparisons.

### Added

- **`mosa-mcp`** ([ADR 0033](docs/adr/0033-mcp-server.md), [Chapter 1](docs/manual/en/01-introduction.md), [Chapter 14](docs/manual/en/14-reference.md)): Standalone executable speaking newline-delimited JSON-RPC 2.0 over stdio (MCP `2025-06-18`, `2025-03-26`, and `2024-11-05`, with `structuredContent` support). Runs every call statelessly in a fresh sandboxed `Machine` with `--heap-max` (default 64 MiB), `--max-steps` (default 100000, max 10000000), and repeatable `--allow-dir` options. Exposes four tools (`check_kb`, `reason`, `diagnose`, and `what_if`) with UTF-8/Japanese identifiers, `_変数` singleton warnings, `japanese_punctuation`, and `message_language` support.
- **Opt-in runtime controls, sandbox, and structured tracing**: Added `step_limit`, bounded in-memory `std_out`/`std_err` capture (`BoundedStreamBuf`, 1 MiB with UTF-8 code-point boundary truncation), sandbox flags (`disable_stdin`, `sandbox_no_open`, `sandbox_no_file_load`, `allowed_read_dirs`), the `DebugBox` `TraceObserver` hook with choice-point-stack-coupled undo for exact proof trees and failure diagnosis (`findall`/`bagof`/`setof` collection-session splicing, odd-depth `\+/1` polarity handling, and `setup_call_cleanup/3` isolation), and `load_source_overlay`/`load_source_replace`. Normal execution in `mosa`, `mosac`, and `mosatest` runs with `step_limit == 0` and `trace_observer == nullptr`, preserving zero overhead and `sizeof(Entry)`.

See the [Japanese release notes](CHANGELOG.ja.md) and [installation instructions](docs/manual/en/02-install.md).

## 0.6.0 (2027-01-02)

This release adds three pure-Prolog standard libraries for JSON data interchange and 2D graphics (`library(json)`, `library(svg)`, and `library(html_canvas)`), with full interpreter/`mosac` parity and bounded streaming output.

### Added

- **`library(json)`** ([Chapter 12](docs/manual/en/12-modules-libraries.md), [Chapter 14](docs/manual/en/14-reference.md)): Pure-Prolog RFC 8259 JSON parser and serializer (`json_atom/2`, `json_codes/2`, `json_read/2`, `json_write/2`). Supports UTF-16 surrogate pairs, self-delimiting sequential reads on open streams, syntax errors with token line/column/character positions, pre-write validation of the full term, and direct streaming output within an 8 MiB heap budget.
- **`library(svg)`** ([Chapter 12](docs/manual/en/12-modules-libraries.md), [Chapter 14](docs/manual/en/14-reference.md)): Pure-Prolog declarative 2D vector graphics library emitting SVG 1.1 XML (`svg_atom/2`, `svg_codes/2`, `svg_write/2`, `svg_file/2`). Supports basic shapes, structured path commands, groups, `defs`, linear/radial gradients, transforms, and generic `element/3` with `text_node/1` children; validates the entire document before writing (rejecting cyclic/unbound terms, disallowed XML control characters, non-ASCII QNames, and duplicate/reserved attributes), escapes XML special characters, and streams directly without interning temporary atoms.
- **`library(html_canvas)`** ([Chapter 12](docs/manual/en/12-modules-libraries.md), [Chapter 14](docs/manual/en/14-reference.md)): Pure-Prolog self-contained HTML viewer generator (`html_canvas_atom/2`, `html_canvas_codes/2`, `html_canvas_write/2`, `html_canvas_file/2`) with zero external dependencies. Supports static Canvas 2D scenes (`canvas/3,4`), multi-frame animations with playback controls (`animation/3,4`), and embedded SVG viewers (`svg_view/1,2`), featuring pan, zoom, coordinate readout, grid overlay, light/dark themes, PNG/SVG export, IEEE-754 double-range validation, and single-pass direct JSON streaming with `<script>`-boundary escaping.

See the [Japanese release notes](CHANGELOG.ja.md) and [installation instructions](docs/manual/en/02-install.md).

## 0.5.9 (2026-12-30)

This maintenance release strengthens file-overwrite protection, memory-budget enforcement, ISO/module conformance, and cross-platform stability across `mosa`, `mosac`, `mosatest`, and the standard libraries.

### Changed

- **File and overwrite protection in `mosac` and `mosatest`**: `mosac build -o` protects non-empty non-executable files and multi-hop symbolic links uniformly and prevents overwriting loaded source files; `mosac emit` refuses to overwrite hand-written files lacking its generated banner; `mosac --clean` preserves `.mosac-cache` symlinks; `mosatest --manual --work` isolates its working directory; and `mosatest --suite`, `--diff`, and `--bench --report` refuse to overwrite unrelated JSON/Markdown files or symlinks.
- **Bounded memory for streams, writing, and big integers**: Closed streams are removed immediately via `StreamTable` instead of accumulating tombstones ([ADR 0005](docs/adr/0005-streams.md)). Output streams, `write_term/2,3`, `term_to_atom/2`, `mosa::same_term`, and big-integer division now enforce `--heap-max` ([ADR 0010](docs/adr/0010-gc-heap-growth.md)), and flushed file output buffers are reclaimed.
- **Stricter CLI, syntax, and database checks**: `mosa` reports bad options before `--version` and `mosac --version`/`--help` reject extra arguments. Non-ISO escape sequences outside the documented set are rejected in quoted tokens, `clause/2` rejects `(:-)/2` as a private procedure, `call/2..8` checks `max_arity` (1024) before constructing expanded goals, and re-consulting under an active choice point now also refuses predicate deletion or emptying with `predicate_running`.
- **Exact-specifier module operator masks**: Module-local `op(0, Spec, Name)` removes or masks only the exact specifier `Spec` rather than the entire operator class, and exported operators are maintained in canonical effective form.

### Fixed

- **File I/O and non-regular streams**: Fixed append-mode data loss when multiple streams target the same file, zero-byte truncation on failed `open/3,4`, unread data loss on concurrent lazy reads, and early EOF / duplicate flush writes on non-regular files (FIFOs, `/dev/null`). Preserved Windows volume roots across symlinks and rejected creating files through dangling symlinks on Windows and POSIX.
- **Core runtime and heap safety**: Guarded `BigInt` against division by zero, out-of-range radices, and non-finite `double` inputs; prevented invalid UTF-8 scalars in `AtomTable`; added cyclic/shared-DAG memoization in `mosa::same_term`; hardened `Heap` tag/bounds and `'.'/2` list-cell invariants; and fixed exception safety and O(N) reserve growth in `unify`.
- **Reader, writer, and `user_input`**: Fixed `user_input` recovery after invalid UTF-8 inside comments and lookahead `give_back` preservation, line-comment newline handling under `char_conversion`, `term_to_atom/2` trailing backslash handling, `portray/1` state restoration and `Abort` output discard, and `portray/1` parenthesization.
- **VM, modules, and debugger**: Fixed `abolished` predicate tombstones leaking into resolution, imports, and `meta_predicate`; cleared stale choice points after `halt`/`abort` before subsequent loads; removed orphan spy points on failed loads; fixed aliased `spy` resolution on undefined predicates; bypassed native procedures while debugging so compiled code visits all 4 debugger ports; and eliminated C++ recursion in the conformance harness for 1 MiB stacks.
- **`mosac`, `mosatest`, and platform support**: Isolated `mosac` goal-library loading from user modules; fixed cross-file `assertz` export warnings, plain-path standard library bundling, reserved CMake target names, `clang-cl` / Windows `--runtime-source` / MinGW static builds, and uncaught `heap_limit` termination in `mosac`; fixed Windows child standard-handle inheritance and sorted environment blocks; bundled `.lgt` libraries and added exception-term comparison in `mosatest --diff`; and excluded code spans/fences from release-note link checks.
- **Standard libraries**: Added unbound-input guards across `library(assoc)` (preventing partial-list mutation in `ord_list_to_assoc/2` and infinite recursion on unbound trees), deferred output unification in `map_assoc/3`, and removed dead trailing choice points in `library(lists)` `nth0/3` and `nth1/3` on proper lists while preserving partial-list generation.

See the [Japanese release notes](CHANGELOG.ja.md) and [installation instructions](docs/manual/en/02-install.md).

## 0.5.8 (2026-12-20)

This release halves choice-point memory usage and indexes `mosac` predicates on a later discriminating argument when the first argument has no keys.

The v0.5.7 tag was never published as a release because a test failed to compile on Windows. This release fixes that build and includes all changes since 0.5.6.

### Changed

- Choice points take half the memory (320 → 160 bytes), which speeds up programs that backtrack a lot. On the same machine as 0.5.6, translated `deriv`, `tak` and `queens` run about 25% faster and `zebra` about 9% faster. See [Benchmarks](docs/bench.md) and [ADR 0032](docs/adr/0032-slim-choice-and-arg-index.md).
- In programs translated by `mosac`, a predicate whose first argument has no keys is now indexed on a later argument. A call fails at once, without leaving a choice point, when no clause can match that argument (for example `member(X, [])`). Otherwise the same clauses are tried as in the interpreter, so the two still agree on whether a call leaves a choice point.

### Fixed

- Fixed an MSVC C4244 warning-as-error in `tests/cpp/choice_slim_test.cpp` when building with `/W4 /WX` on Windows.

## 0.5.6 (2026-12-15)

This maintenance release improves recovery from input errors and heap limits, fixes differences between interpreted and compiled programs, and makes test failures easier to detect.

### Changed

- Each `mosa -g` argument must contain exactly one goal. A final period is optional. Empty input, a second goal or extra tokens now cause a syntax error.
- `mosatest --roundtrip` checks every term in ordinary Prolog files as well as supporting the existing `% case:` format. It fails if there is nothing to check.
- CMake projects generated by `mosac emit` now place executables under `bin/` in the build directory. Update scripts that run the generated executable directly.

### Fixed

- The REPL can read the next term after an error inside quotes and resume after a failed global variable update at the heap limit. Lookahead on standard input no longer consumes the answer prompt's response.
- The reader handles bracket operators, prefix precedence and character conversion in character code constants correctly. File operations reject embedded NULs and preserve data appended by other writers.
- `mosac` preserves variable order during head unification, checks cyclic goals and resolves re-exported predicates and bundled libraries reached through symbolic links.
- Nested output capture, module reloads, debugger aliases and `Machine::next()` after `halt()` now respect execution state. List operations no longer bind their outputs prematurely, and numeric conversions recognize the printed spelling of NaN.
- `mosatest` handles deep and cyclic terms and reports heap exhaustion. Differential tests preserve the original operators and character conversions.
- Windows compiler detection uses the Visual Studio environment. Build logs reject symbolic links, and CMake build paths can contain spaces and parentheses.

See the [Japanese release notes](CHANGELOG.ja.md) and [installation instructions](docs/manual/en/02-install.md).

## 0.5.5 (2026-12-12)

This release speeds up built-in predicates in `mosa` and reduces the cost of calls and tail recursion in programs compiled with `mosac`.

The v0.5.4 tag was never published as a release because a test failed to compile on Windows. This release fixes that build and includes all changes since 0.5.3.

### Changed

- `mosa` now looks up built-ins in a precomputed table, calls 61 frequently used handlers directly, and stages up to 16 leaf goal arguments on the stack. In the Phase A benchmarks, interpreter time for `nrev` fell from 3,107 ms to 2,257 ms (27.4%).
- `mosac` now passes up to 16 arguments in registers for eligible native calls, resolves compilation units in constant time, and runs up to 64 self-tail calls in a loop before returning to the runtime. In the Phase B benchmarks, translated `nrev` fell from 135 ms to 113 ms. See [Benchmarks](docs/bench.md) and [ADR 0031](docs/adr/0031-native-registers-and-tail-loop.md).
- The generated C++ interface in `runtime.hpp` changed for `NativeProc`, `resume_frame`, and `push_alternative`. If you keep C++ sources from `mosac emit`, regenerate them with this version before rebuilding. `mosac build` automatically invalidates old cache entries.

### Fixed

- A failed load of a bundled library now clears native calls to discarded predicates. Retrying the load reuses the compilation unit and reconnects the calls.
- `mosac run --debug` keeps argument and continuation checks enabled in generated code when linked with a Release runtime, without conflicting inline function definitions.

## 0.5.3 (2026-12-08)

Maintenance and performance release adding 61-bit small-integer arithmetic fast paths and basic built-in inlining in `mosac`.

### Changed

- **61-bit small-integer arithmetic fast paths and constant folding in `mosac`**: For `is/2` and the six arithmetic comparisons over bounded trees of 61-bit small integers, variables, unary `+`/`-`, and binary `+`, `-`, `*`, `//`, `mod`, `rem`, `mosac` now emits zero-allocation `Tag::Int` fast paths using portable `constexpr` helpers in `runtime.hpp` and folds pure small-integer constant expressions at compile time, falling back to `libmosa` only for floats, big integers, overflow, division by zero, or errors ([ADR 0009](docs/adr/0009-native-code.md)).
- **Inlined basic built-in predicates in `mosac`**: `true/0`, `=/2` (`rt::unify`), and the eight ISO unary type tests (`var/1`, `nonvar/1`, `atom/1`, `integer/1`, `float/1`, `number/1`, `atomic/1`, `compound/1`) now run inline in the current state function without allocating goal frames or taking trampoline steps, while honoring `setup_call_cleanup/3` post-cut cleanup yielding (ADR 0016) and skipping unreachable continuation frames on dead inline conditions.
- **Performance and benchmark documentation**: Translated `crypt` improved from 321 ms to 44 ms (27.1× over `mosa`, 1.8× faster than `swipl -O`), `tak` from 302 ms to 101 ms (13.6×), `queens` from 442 ms to 159 ms (15.0×), and `deriv` from 127 ms to 108 ms (8.4×). Added `tools/bench_compare.sh` and updated [Benchmarks](docs/bench.md) and README with SWI-Prolog comparison tables and quick-start `mosac` examples.

## 0.5.2 (2026-12-03)

Maintenance release adding UTF-8 BOM support, canonical `'UTF-8'` encoding reporting, and constant-time first-argument dispatch in `mosac`.

### Added

- **`open/4` and `stream_property/2` `bom(true/false)`**: Text file streams now support `bom(true/false)` ([Chapter 14](docs/manual/en/14-reference.md)). `read` defaults to `true` (auto-detecting and skipping a leading 3-byte UTF-8 BOM, placing position 0 immediately after it), `write` defaults to `false` (writing a BOM only when `bom(true)` is requested), and `append` / `type(binary)` never read or write a BOM. BOM detection reads at most 3 bytes on `open/3,4`, preserving lazy file reading and heap-budget safety.

### Changed

- **Canonical `'UTF-8'` encoding reporting**: `current_prolog_flag(encoding, 'UTF-8')` and `stream_property(S, encoding('UTF-8'))` now report `'UTF-8'` instead of `utf8`, while input options accept `'UTF-8'`, `utf8`, and `'utf-8'`. Binary streams (`type(binary)`) no longer report `encoding/1` or `bom/1`. ISO conformance improved from `2295/2333 (98.4%)` to `2317/2334 (99.3%)` with 0 failures in Logtalk's Unicode built-ins suite.
- **Strict file BOM handling in `read_term/2,3`**: File text streams handle BOM at `open/3,4` rather than skipping U+FEFF in the lexer, so `bom(false)` on BOM-prefixed files and duplicate BOMs raise `syntax_error(illegal_character)`.
- **Constant-time first-argument dispatch in `mosac`**: Static predicates with 8 or more distinct first-argument keys now use per-unit open-addressing hash tables for expected O(1) dispatch instead of linear `if` chains, and non-deterministic native calls lazily merge keyed and keyless clause spans without per-call heap allocation or quadratic code duplication.

## 0.5.1 (2026-11-24)

Maintenance release focused on stability, memory safety, ISO compliance, and test-runner strictness.

### Changed

- **Variable binding order**: Unifying two unbound variables now binds the newer variable to the older one, avoiding long dereference chains.
- **Load nesting limit**: At most 64 concurrent nested file loads are allowed; self-consulting cycles and excessive nesting now fail cleanly instead of crashing.
- **Stricter module and declaration checks**: `:- module(user, ...)` and `:- module(system, ...)` raise `permission_error`. Declaring `(:-)/1,2` as dynamic/multifile/etc., adding predicates to `system`, aliasing imports to `system` names, and conflicting `user` postfix/infix operators are also refused.
- **Early callability check**: Queries, `-g` goals, directives, and `initialization/1` goals with non-callable parts raise `type_error(callable, Goal)` before running any part.
- **Syntax and text handling**: Bare `|(a, b)` is now a syntax error even when `|` is an infix operator. Atoms with non-UTF-8 bytes (e.g. from POSIX `argv`) are written in full by byte value instead of truncating output.
- **`mosac` unit naming**: Generated C++ units are now named positionally (`u0.cpp`, `u1.cpp`, ...) to avoid keyword collisions and case-insensitive filesystem clashes.
- **`mosatest` strictness**: `error(Formal)` now checks subsumption against `error(F, _)` only (use `ball(Ball)` for non-`error/2` throws), `solutions(List)` requires a proper list, and `--suite` now counts `test/1` cases and honors `setup`/`cleanup` options.

### Fixed

- **Reader and writer**: Improved `writeq/1` round-tripping (`fy`/`xfy` precedence, `.` operator quoting, `;(` after prefix operators), uncaught cyclic exception printing, octal escapes, `0'` edge cases, `char_conversion` with multibyte chars, and multi-term lines at the REPL prompt.
- **Streams and memory**: Lazier file reading on first `read/1`, bounded buffering on standard streams, heap cleanup for repeated REPL/debugger actions, `nb_setval/2` rollback on heap-limit overflow, and fixed `''` alias and `stream_property/2` edge cases.
- **Built-ins and semantics**: Fixed `bagof/3` and `setof/3` solution copying and quadratic behavior, total standard ordering and heap-limit enforcement for cyclic terms, `print/1,2` and `portray/1` scoping/binding restoration, `reverse/2` termination in `(-, +)` mode, arithmetic edge cases (`**`, `float_fractional_part/1`, list errors), and deep `:- meta_predicate` directives.
- **Debugger**: Fixed cleanup exception handling on `f`/`r` at Redo ports and spy points on aliased (`as`) imports.
- **`mosac` and Windows**: Fixed stack overflows on long clause bodies, cubic time on nested if-then-else, >64 KiB atom literals, concurrent `.mosac-cache` / `mosac dist` races, relative include resolution from `/`, and Windows `NUL` TTY detection, console code-page restoration, and Unicode paths.

## 0.5.0 (2026-11-19)

Added the interactive debugger in `mosa` ([Chapter 15 of the manual](docs/manual/en/15-debugger.md)).

### Added

- **Debugger predicates** (`system`): `trace/0`, `notrace/0`, `debug/0`, `nodebug/0`, `spy/1`, `nospy/1`, `nospyall/0`, `leash/1`, and `debugging/0`.
- **Interactive port prompt**: Supports `call`, `exit`, `redo`, `fail`, and `exception` ports with commands `c` (creep), `s` (skip), `l` (leap), `f` (fail), `r` (retry), `a` (abort), `n` (nodebug), `g` (ancestors), `w` (write full goal), `+`/`-` (spy points), and `h`/`?` (help).
- **`write_term/2,3` `max_depth(N)` option**: Truncates terms deeper than `N` with `...`.

### Changed

- The nine debugger predicates and internal helpers `'$once'/1`, `'$not'/1` are now reserved `system` built-ins.
- The `debug` Prolog flag now toggles the debugger (`on` / `off`).
- Added `mosa::StopKind::Abort` to the C++ API (`include/mosa/machine.hpp`).

### Fixed

- Formatting the first error or warning message no longer loads `library(lists)`, `library(format)`, or message catalogs into the user's module space.

## 0.4.1 (2026-11-18)

Maintenance release for cyclic goal detection and test-runner reporting.

### Changed

- Runtime goals with cyclic control structures (e.g. `X = (true, X), call(X)`) and cyclic grammar bodies now raise `resource_error(cyclic_term)` instead of looping infinitely.

### Fixed

- `strip_module/3`, `import/1`, clause database predicates, `predicate_property/2`, `bagof/3`, and `setof/3` now raise `resource_error(cyclic_term)` on cyclic `M:` or `^` chains.
- `mosatest` and `mosac` now report when loading a test file stops via `halt/0,1`.

## 0.4.0 (2026-11-17)

Added conditional compilation and three standard libraries (`pairs`, `assoc`, `ordsets`).

### Added

- **Conditional compilation**: `:- if(Goal)`, `:- elif(Goal)`, `:- else`, and `:- endif` across `mosa` and `mosac` (evaluated at both build time and startup so compiled executables match `mosa`).
- **Standard libraries**: `library(pairs)` (6 predicates), `library(assoc)` (18 AVL-tree predicates), and `library(ordsets)` (20 ordered-set predicates).

### Changed

- `:- if/1`, `:- elif/1`, `:- else/0`, and `:- endif/0` are now handled as conditional compilation directives rather than calling user predicates of those names.

## 0.3.0 (2026-11-16)

Completed the module system ([Chapter 12 of the manual](docs/manual/en/12-modules-libraries.md)).

### Added

- **Goal-form loading**: `use_module/1,2` and `ensure_loaded/1` can now be called as goals (including at the REPL prompt).
- **Re-export directives**: `:- reexport/1` and `:- reexport/2`.
- **Module introspection built-ins**: `strip_module/3`, `context_module/1`, `module_property/2`, and `import/1`.
- **`mosac` library bundling**: Automatically bundles `library(Name)` modules referenced literally in goal-form `use_module` calls.

### Changed

- `use_module/1,2`, `ensure_loaded/1`, `strip_module/3`, `context_module/1`, `module_property/2`, and `import/1` are now `system` built-ins.
- Failed goal-form loads (`consult/1`, `use_module/1,2`, `ensure_loaded/1`) print their diagnostic once to `user_error` immediately on failure.

### Fixed

- Loads that hit the heap limit now roll back cleanly like failed loads.
- Fixed `M:G` error reporting for unloaded libraries in `mosac` executables, absorbed `consult/1` failure diagnostics in directives, and REPL handling of heap-limit errors in directives.

## 0.2.2 (2026-11-14)

Expanded `format/1,2,3` directives and conformance suite coverage.

### Added

- Twelve `format/1,2,3` directives in `library(format)`: `~p`, `~k`, `~W`, `~i`, `~N`, `~r`, `~R`, `~D`, `~E`, `~g`, `~G`, and `~+`.
- Separate library conformance tracking (`docs/conformance-library.json`) in `mosatest --suite`.

### Changed

- `numbervars/3` now raises `type_error(integer, End)` for invalid `End` arguments.
- Added `sort/2`, `keysort/2`, `ground/1`, and `(\=)/2` to the ISO conformance suite denominator.

## 0.2.1 (2026-11-13)

Maintenance release for streaming file I/O, performance, and test strictness.

### Added

- Read-only Prolog flag `iso` (always `true`).

### Changed

- Input files are now read incrementally in chunks instead of loading the entire file on `open/3,4`, counting buffered bytes against the memory limit.
- `mosatest` fails on empty test files/directories, halted conformance tests, and pass-rate regressions.

### Fixed

- Eliminated quadratic behavior in `=../2`, term reading with many variables, and answer printing.
- Removed machine-specific absolute paths from generated `docs/conformance.md` and fixed multibyte boundary counting in `set_stream_position/2`.

## 0.2.0 (2026-11-13)

Added arbitrary-precision integers.

### Added

- Unbounded arbitrary-precision integers for arithmetic, reading, and writing (`bounded` flag is now `false`).

### Changed

- Integer operations and literals no longer raise `int_overflow` (bounded only by `--heap-max`); `evaluation_error(int_overflow)` remains only when rounding an infinite float to an integer.
- Converting an out-of-range big integer to float raises `evaluation_error(float_overflow)`.
- `halt/1` rejects exit codes outside 32-bit signed `int` range with `representation_error`.

## 0.1.4 (2026-11-11)

Maintenance release after a codebase review.

### Fixed

- Hardened internal UTF-8 decoders in the reader and writer to reject surrogates, overlong encodings, and code points above U+10FFFF.

## 0.1.3 (2026-11-11)

Added ISO built-ins, DCG utilities, and stack-safe deep term reading.

### Added

- Built-in `subsumes_term/2` and `acyclic_term/1`.
- `Name//Arity` notation in module export/import lists and `dynamic`/`discontiguous`/`multifile` directives, `*->` soft cut in grammar bodies, and `expand_term/2` in `library(dcg)`.
- Iterative frame-based term reader supporting terms nested up to 1,000,000 levels deep within a 1 MiB stack.

### Fixed

- Eliminated quadratic reading time for large terms on piped `user_input`.

## 0.1.2 (2026-11-11)

Added Definite Clause Grammars (DCGs).

### Added

- Grammar rule translation (`Head --> Body`) at load time and built-in `phrase/2,3` across `mosa` and `mosac`.

## 0.1.1 (2026-11-10)

Added `mosac dist` and bug fixes.

### Added

- `mosac dist` subcommand to build and package a standalone executable with `README.txt`, `LICENSE`, and `NOTICE` ([Chapter 13](docs/manual/en/13-mosac.md)).

### Fixed

- Removed leftover choice points in `format/1,2,3`.
- Fixed bare `,` syntax handling, `char_code/2` ground comparison, `bagof/3`/`setof/3` key grouping, concurrent read/write stream closing, deep `M:` chains in `call/N`, `:- halt(N)` at the REPL, predicates with ≥65,536 clauses in `mosac`, and `mosatest` `solutions/1` exact matching.

## 0.1.0 (2026-11-08)

Initial release of Mosa Prolog, an ISO/IEC 13211-1 Prolog system written in C++20.

### Highlights

- **`mosa`**: Interactive REPL, file loading, `-g` goals, and `initialization(main, main)` script execution.
- **`mosac`**: Prolog-to-C++20 compiler (`build`, `run`, `emit`, `toolchain`) producing standalone executables.
- **`mosatest`**: Test runner for Prolog tests, ISO conformance suite, differential tests, and manual verification.
- **Unicode and Japanese**: UTF-8 throughout, code-point character semantics, Japanese atoms/variables, optional full-width punctuation (`japanese_punctuation`), and Japanese/English messages.
- **Runtime and libraries**: Growing heap with mark-and-compact GC (`--heap-max`, `garbage_collect/0`, `statistics/2`) and standard libraries (`lists`, `apply`, `between`, `format`, `strings`, `japanese`).
