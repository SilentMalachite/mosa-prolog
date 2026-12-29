English | [日本語](iso-notes.ja.md)

# ISO Interpretation Notes

Current interpretation decisions and intentional extensions relative to ISO/IEC 13211-1 (and 13211-2/3), organized by clause. Only active rulings and open questions are listed here.

## Open questions (default A in force)

1. **7.4.2 `initialization/1` with partially non-callable goal** (e.g. `(true, 1)`): **A** — reject before running with `type_error(callable, Goal)` and roll back the load; **B** — run until the leaf fails and keep loaded clauses.
2. **7.11.1.2 / 7.11.1.3 `max_integer` / `min_integer` when `bounded = false`**: **A** — keep both flags returning 64-bit signed bounds; **B** — remove both flags (`domain_error(prolog_flag, ...)`).
3. **8.7 / 9.3.8 / 9.3.9 big integer beyond `double` range vs. float**: **A** — convert to float and raise `evaluation_error(float_overflow)`; **B** — compare mathematically without overflow.
4. **Section 5 `length/2` classification**: **A** — count as non-ISO (library column, still built into `system`); **B** — count in the ISO column.
5. **Section 7 `setup_call_cleanup/3` bindings from cut-triggered cleanup**: **A** — keep cleanup bindings (ADR 0016; `lgt_setup_call_cleanup_3_26` stays failing); **B** — discard bindings on cut.

## 1. Syntax, lexical rules, and Unicode (Ch. 6 & Spec Sec. 4)

- **6.3.3 `[]` and `{}` as functor names**: Functional notation `[](x)` and `{}(a)` is accepted and written unquoted by `writeq` / `write_canonical`.
- **6.3.3 Bare `|` as functor name**: `|(a, b)` is a syntax error even while `|` is an infix operator (`'|'(a, b)`, `a | b`, and `(|)` remain valid). Bare operator atoms as operands (e.g. `- -`) are allowed.
- **6.4.2 Full stop after symbol characters**: Only a token-initial `.` (or `。` in full-width mode) followed by layout, `%`, or EOF ends a term; `+.`, `#.`, and `+。` are single symbol atoms.
- **6.4.4 Character code constants**: The character or escape following `0'` is a single quoted character (3.144, 6.4.2.1). It is exempt from `char_conversion/2` even when conversion is enabled.
- **6.4.5 Float literals, `NaN`, and `Inf`**: Overflowing float literals raise `syntax_error(float_overflow)`; underflows become `0.0`. Integer literals have no size limit. `NaN` prints as `1.5NaN` and infinities as `1.0Inf` / `-1.0Inf`, and the reader parses them back (even with `float_overflow = error`).
- **Sec. 4 Code points & `So` characters**: All character operations count Unicode scalar values (`atom_length('𠮷野家', 3)`). Non-ASCII `So` characters are treated as symbol characters and stay unquoted in `writeq`.
- **Sec. 4 `japanese_punctuation` flag**: Scoped per file (default `false`). Maps `（）［］，、：` to ASCII equivalents and token-initial `。` + layout/`%`/EOF to `.`. Inside `「…」`, escape rules match `'…'` (`」」` for `」`, no nesting). When `true`, `writeq` quotes symbol atoms containing those full-width characters or ending in `。`.
- **Sec. 4 `invalid_utf8` & non-UTF-8 atoms**: Default is `error` (`replace` substitutes U+FFFD). Invalid UTF-8 sequences advance by one Unicode maximal subpart before raising `representation_error(character)` (`peek_char` does not advance; `read/1` skips to the end of the term). Atoms holding external non-UTF-8 bytes (e.g. `argv`) are written as one Unicode scalar per byte value (`0xFF` → U+00FF).
- **Sec. 4 Encoding and BOM**: Text streams and the `encoding` flag report `'UTF-8'` while accepting `'UTF-8'`, `utf8`, and `'utf-8'` as input; binary streams omit `encoding/1` and `bom/1`. Text file streams support `bom(true/false)` in `open/4` and `stream_property/2` (read defaults to `true`, skipping a leading 3-byte UTF-8 BOM and setting position 0 right after it, while `bom(false)` leaves it as illegal character on `read/1`; write defaults to `false` and emits the 3-byte BOM when `true`; `append` and `binary` never read or write a BOM). Standard/memory streams, `consult`, REPL, and `-g` skip only a leading U+FEFF; elsewhere it is an illegal character.

## 2. Terms, ordering, cycles, and limits (Ch. 7.1–7.3)

- **7.1 Nesting & resource limits**: Term reader, writer, loader, unification, `findall`/`bagof`/`setof`, and `mosac` use iterative explicit stacks (supporting deep terms within a 1 MiB stack). Nested file loads are capped at 64 open files (`load_too_deep`). Clauses exceeding `mosac` codegen thresholds fall back to IR. The atom table is not garbage-collected.
- **7.2.2 `-0.0` and `NaN` as terms**: `-0.0` and `0.0` are distinct terms (`-0.0 \== 0.0`, fail to unify, `-0.0 @< 0.0`), though `-0.0 =:= 0.0`. `NaN` does not unify with itself, while `==` and `compare/3` treat all `NaN` values as equal. When both arguments are supplied, `atom_number/2`, `number_chars/2` and `number_codes/2` match a NaN against its printed spelling `1.5NaN` (CR-19, decision A).
- **7.3.3 Cyclic goals and expressions**:
  - Runtime goals with cyclic control structures (`,`, `;`, `->`, `*->`, `catch/3`, `\+`, `once/1`, `call/1..8`, `M:G`, same-arg `if/3`, `phrase/2,3` bodies), cyclic `M:` chains, and cyclic `^` chains raise `resource_error(cyclic_term)` before running (leaf-only cycles detected up to period 32). Goals with cyclic data arguments (e.g. `call(p(X))`) run normally.
  - `asserta/1` and `assertz/1` cut cyclic bodies by replacing back-edges with fresh `call(_)` goals.
  - Cyclic arithmetic expressions raise catchable `resource_error(cyclic_term)`.
- **7.3.3 Unifying and comparing cyclic terms**: Unification stops on revisited compound pairs. Standard order (`==`, `compare/3`, `@<`, sorting) compares expanded trees depth-first left-to-right and switches to breadth-first upon revisiting an active pair, ensuring a total order (ADR 0029). Memoization beyond active heap words counts toward `--heap-max`.

## 3. Directives and loading (Ch. 7.4–7.5, 7.7)

- **7.4 Built-in redefinition and non-callable bodies**: Defining clauses for built-ins, control constructs, or `(:-)/1,2` raises `permission_error(modify, static_procedure, PI)` and rolls back the load. Non-callable clause bodies raise `type_error(callable, Body)`.
- **7.4.2 `discontiguous/1` and `multifile/1`**: Directive-only; accept a PI, PI list, or comma conjunction. `discontiguous/1` applies only within the current file; `multifile/1` persists across loads (appending clauses). Empty declarations do not appear in `current_predicate/1` or `predicate_property/2`, and calling them fails instead of raising `existence_error` (7.8.3).
- **7.4.2 `initialization/1`**: Directive-only; runs once in source order after loading and restoring per-file flags. Failure is ignored; an uncaught exception fails the load and skips later initializations while keeping loaded clauses. (See Open question 1.)
- **7.4.2 `include/1`, `ensure_loaded/1`, `[File]`**: `include/1` and `[File]` are directives; `ensure_loaded/1` works as both directive and goal. Relative paths resolve from the current file for directives and from CWD for goals. Missing `.pl` extensions are appended for non-regular paths. Cyclic `include`/`[File]` fails with `file_cycle`; `ensure_loaded/1` loads each canonical file once.
- **7.4.2 Other directives (`:- G`)**: Executed once in the loaded module at encounter time. Failure or an uncaught exception rolls back the load; `halt/0,1` exits immediately.
- **7.4.2 Re-consulting & goal loads**: Re-consulting a file removes predicates that the file previously defined and no longer defines (keeping `multifile` and `assert`-only predicates). Replacing or removing/emptying running predicates under a direct active choice point fails with `predicate_running`. Failed goal loads (`consult/1`, `use_module/1,2`, `ensure_loaded/1`) throw only on argument errors and otherwise print one diagnostic to `user_error` and fail.
- **7.5.4 Logical update view**: Open predicate scans see the exact clauses present when the call began, even after `retract`/`retractall`/`abolish` (ADR 0008).
- **7.7.7 Undefined calls in `mosac`**: Statically undefined calls emit a warning (suggesting `:- dynamic/1`) and compile normally; runtime behavior matches `mosa` (`unknown` flag / `existence_error`).

## 4. Control and flags (Ch. 7.8, 7.11)

- **7.8.9 `catch/3` with variable goals**: Goals/recoveries containing variables or non-callable parts in goal position are kept as data and executed via `call/1` (ADR 0014).
- **Sec. 3 `if/3`**: Built into `system` as soft-cut `(C *-> T ; E)` in the caller's module with local cuts; checks callability before running.
- **7.11 Flags**:
  - `iso` (`true`), `dialect` (`mosa`), `version` (`Major*10000 + Minor*100 + Patch`), and `version_data` (`mosa(M,m,P,[])`) are read-only.
  - `unknown` accepts `error` and `fail` (not `warning`).
  - `float_overflow`, `float_zero_div`, and `float_undefined` accept `error` only.
  - `char_conversion` defaults to `off`; `debug` defaults to `off` and mirrors `debug/0`/`nodebug/0`; `message_language` is `ja` or `en` (from `LANG` / OS locale).

## 5. Built-in predicates (Ch. 8.2–8.10, 8.15–8.17)

- **8.2.2 `unify_with_occurs_check/2`**: Unifies and fails (undoing bindings) if any variable bound during the call becomes cyclic, including binding to an existing cyclic term.
- **8.2.4 `subsumes_term/2`**: Uses standard unification for inputs already containing cyclic terms.
- **8.3.9 `callable/1`**: Never raises errors (Cor.2); `callable(3)` and `callable(X)` simply fail.
- **8 `is_list/1` (non-ISO)**: Checks only the list spine; succeeds if the spine ends in `[]` even when elements are cyclic.
- **8.4.3 `sort/2`**: Built into `system` alongside `keysort/2`.
- **8.8 `clause/2` & `current_predicate/1`**: All user predicates (static and dynamic) are readable via `clause/2` (facts have body `true`; `false/0` folds to `fail`); built-ins raise `permission_error(access, private_procedure, PI)`. `current_predicate/1` enumerates user predicates only in definition order.
- **8.9.1 `asserta/1` / `assertz/1` variable bodies**: A variable body `X` is stored as `call(X)` (7.6.2).
- **8.10 `findall/4` (non-ISO)**: Difference-list form; checks that `Tail` is a list or partial list (`type_error(list, Tail)`) before collecting.
- **8.15.4 `call/2..8` (Cor.2, owner decision B)**: Checks `max_arity` (1024) before constructing the expanded goal on the heap and raises `representation_error(max_arity)` on overflow. For module-qualified closures `M:G`, `call/N` strips `M:` layers to validate the inner target's instantiation, callability, and `max_arity` before `(:)/2` validates `M`.
- **8.16 `atom_number/2` (non-ISO)**: Bidirectional conversion; validates both argument types before parsing, uses `number_chars/2`'s parser (`syntax_error(Key)`), and formats numbers with unquoted `write_term`.
- **8.17.4 `halt/1`**: Integers outside 32-bit signed `int` range raise `representation_error(max_integer)` / `representation_error(min_integer)`.

## 6. Streams, I/O, operators, and formatting (Ch. 7.10, 8.11–8.14)

- **8.11 Streams & memory streams**: Stream handles have the form `'$stream'(N)`. Standard streams are `user_input` (`eof_action(reset)`), `user_output` (`append`), and `user_error` (`append`), all `reposition(false)`. `open_string/2` and `with_output_to/2` provide memory streams; `with_output_to/2` takes the first solution, restores current output on all exits, and closes internally created streams.
- **8.11 File reading & `eof_action(reset)`**: Input files are read in chunks counted against `--heap-max`; `consult` and `append` require regular files. `eof_action(reset)` re-reads from OS on `user_input` and rewinds to start on regular files (deviation from 7.10.2.11).
- **8.11 Stream errors & `close/1,2`**: `current_input/1`, `current_output/1`, and `stream_property/2` raise `domain_error(stream_or_alias, S)` for non-stream/alias terms, and `current_input/output` raise `domain_error(stream, S)` for closed handles. `open/3,4` and `open_string/2` raise `uninstantiation_error(Stream)` for instantiated stream args (Cor.2). Closing a standard stream flushes (if output) and succeeds without closing it. `stream_property/2` omits `position/1` when `reposition(false)`.
- **8.12 Newlines**: LF (`U+000A`) everywhere; Windows executables open standard streams in binary mode so LF and `0x1A` match POSIX.
- **7.10.5 & 8.14 Writing and `print/1,2`**: Unbound variables print as `_G1`, `_G2`, ... per write call. Repeated write options (and `open/4` options) validate all entries and let the last one win. `print/1,2` calls `user`-visible `portray/1` on non-variables, captures its output, and undoes its bindings; on failure it falls back to `write/1` and recurses on compound arguments.
- **8.14.3–8.14.6 `op/3`, `current_op/3`, `char_conversion/2`**: `op/3` changes persist across backtracking, exceptions, and `findall/3` (rolled back only on failed file loads); `|` priority 0 is allowed while infix 1–1000 and prefix/postfix `|`, `,`, `[]`, `{}` raise `permission_error`. `current_op/3` and `current_char_conversion/2` snapshot candidates at call time. `char_conversion/2` applies single-step (non-transitive) mapping outside quotes/comments when enabled.

## 7. Arithmetic (Ch. 8.7 & Ch. 9)

- **7.9.1 Error order**: Evaluable functor validity is checked before evaluating arguments (`X is foo(bar)` → `type_error(evaluable, foo/1)`).
- **9.1.4 & 9.1.6 Rounding and `sign/1`**: `sign(NaN)` returns `NaN`. `floor/1`, `ceiling/1`, `round/1`, `truncate/1`, `float_integer_part/1`, and `float_fractional_part/1` require floats (`type_error(float, N)` on integers); `round/1` rounds halves toward +∞ (`round(-2.5) = -2`). Non-ISO `integer/1` accepts integers and rounds halves away from zero (`integer(-2.5) = -3`).
- **9.3.1 & 9.3.10 Powers**: Negative power of `0`/`0.0`/`-0.0` raises `evaluation_error(undefined)`. Negative integer exponent of an integer base other than `0`, `1`, `-1` raises `type_error(float, Base)`.
- **9.3.8 & 9.3.9 `min/2` and `max/2`**: Mixed integer/float converts to float; `-0.0` is treated as less than `0.0`/`0`. (For big integers beyond `double`, see Open question 3.)

## 8. Modules and DCGs (13211-2, 13211-3 & Spec Sec. 5)

- **No autoloading**: Library predicates require explicit `use_module`.
- **Module operators**: `system` defines `op(1150, fx, meta_predicate)`, `op(700, xfx, as)`, and `op(600, xfy, :)`. Exported operators transfer on `use_module/1`, `except(...)`, and `reexport/1`, not explicit PI lists. Each module keeps its exported operators in canonical effective form (`exported_operators/1` entries plus residual class wipes and explicit-mask unmasks, without intermediate cleared history), and `use_module` / `reexport` apply removals and wipes before active definitions. `library(...)` files load using ISO core operators instead of `user` operators. A module-local `op(P, Spec, Name)` with `P > 0` dynamically shadows `user` and ISO core operators of the same class and records auto-masks for same-class base operators present at that time, while `op(0, Spec, Name)` removes or masks only that exact `Spec` (so a later `user:op/3` with a different specifier becomes visible once the local shadow is removed).
- **Module errors**: `:- module(user, ...)` and `:- module(system, ...)` raise `permission_error(create, module, Name)`. Non-module files in `use_module` raise `permission_error(load, source_sink, File)`. Importing non-exported predicates raises `existence_error(procedure, M:N/A)`; conflicting imports raise `permission_error(import_into, procedure, DefM:N/A)` (diamond re-exports of the same predicate do not conflict).
- **Clause ops & `predicate_property/2`**: Unknown modules raise `existence_error(module, M)` (only `module/2` creates modules). `M:G` is transparent to cut. `^` in `meta_predicate` qualifies the goal inside leading `^` layers. `predicate_property/2` reports `defined`, `built_in`, `static`/`dynamic`, `exported`, `imported_from(M)`, `multifile`, `meta_predicate(Head)`, and `number_of_clauses(N)`. `@/2`, `add_import_module/3`, and `delete_import_module/2` are not implemented.
- **DCGs (13211-3)**: Implemented per ADR 0024 (`Head --> Body` translated at load time; `phrase/2,3` in `system`; `expand_term/2` in `library(dcg)`).

## 9. Extensions, libraries, and debugger

- **Stage G utilities (`system`)**: `forall/2`, `tab/1,2`, `term_to_atom/2`, `nb_setval/2`, `nb_getval/2` (returns a fresh copy), `sort/4` (integer keys only), `numbervars/3` (`type_error(integer, End)` on bad `End`), and `setup_call_cleanup/3` (cleanup skipped on `halt`/heap limit; see Open question 5).
- **Library details**: `succ/2` raises `domain_error(not_less_than_zero, N)` on negative integers; `atomic_list_concat/3` rejects empty separator `''` in split mode with `domain_error(non_empty_atom, '')`; `del_min_assoc/4` and `del_max_assoc/4` fail on empty assocs. `memberchk/2` stays in `library(lists)`.
- **`format/2,3`**: Follows the Logtalk suite first, then SWI-Prolog (`~r` default radix 8; radix outside 2–36 raises `domain_error(radix, N)`). Tab stops (`~t~|`, `~+`) measure East Asian display width (`W`/`F` = 2) from column 0 per call, resetting on newlines.
- **Conditional compilation**: Follows SWI-Prolog 4.3.1.2, except throwing conditions fail/roll back the load and syntax errors inside skipped branches are ignored up to `.`; structural mismatches (`elif`/`else`/`endif` without matching `if`) always fail the load.
- **Debugger**: The 9 debugger predicates and `'$once'/1`, `'$not'/1` are `system` built-ins. `write_term/2,3` adds `max_depth(N)` (list element `i` has depth `d+i-1`; `...` wins over `_` on deep cycles; `'...'` is quoted when `quoted(true)` and `max_depth` is active). Load rollback restores debugger on/off, mode, and `leash/1` (keeping spy points on surviving modules).

## 10. Conformance suite and remaining known failures

The bundled Logtalk suite (`tests/conformance/logtalk/`, Apache-2.0) is used unmodified. The remaining failures fall into four categories:

- **Logtalk object syntax (`::/2`) & `os::` guards**: Not supported by the plain-Prolog suite runner (5 ISO tests, 4 `format` tests, `lgt_open_4_31`).
- **Out-of-scope predicates**: `ignore/1` (`lgt_catch_3_13`).
- **Documented interpretation differences**: `multifile/1` with no clauses in `predicate_property/2` (3 tests), `stream_property/2` `position/1` with `reposition(false)` (`sics_set_stream_position_2_06`).
- **Open question 5 (default A)**: `lgt_setup_call_cleanup_3_26`.
