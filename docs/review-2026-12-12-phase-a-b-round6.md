English | [日本語](review-2026-12-12-phase-a-b-round6.ja.md)

# Phase A and B review, 2026-12-12 (Round 6)

**The one important Phase B issue is resolved.** No new findings in Phase A.
Reviewed `6d3e0116..36a39e28` against [SPEC](SPEC.md) sections 5, 6 and 8 and
[ADR 0031](adr/0031-native-registers-and-tail-loop.md), including the
[Round 5 follow-ups](review-2026-12-12-phase-a-b-round5.md).

## AB7-I01 · Different definitions of inline functions in `mosac run --debug`

The assertions in [runtime.hpp](../include/mosa/runtime.hpp#L186-L231) depend on `NDEBUG`.
A Release build of `libmosa` defines it. Both the [direct compiler invocation](../src/codegen/build.cpp#L54-L62)
and the [CMake path](../src/codegen/build.cpp#L83-L96) compile the generated code without it
when the user requests `--debug`. Both link the same Release runtime.

At `36a39e28`, the program contained different definitions of the same externally linked inline
functions. This violated the [C++20 one-definition rule, draft N4861 §6.3 ¶13.8](https://timsong-cpp.github.io/cppwp/n4861/basic.def.odr#13.8).
A successful link does not guarantee that the checks run. The configuration matching added in
`59ecb2dd` covers `mosatest --diff` only.

### Reproduction on macOS at `36a39e28`

1. Build with the `macos-clang` preset. Run `build/mosac run --debug --verbose tests/mosac/hello.pl`
   in a fresh working directory using absolute paths. Repeat with `MOSA_NO_CMAKE=1`.
2. Preprocess `src/machine/native.cpp` and the generated `u0.cpp` with their respective compiler
   flags, replacing compilation and object output with `-E -P`. Compare `rt::frame_cont`.
3. Apple Clang expanded the check at line 217 to `((void)0)` in the runtime and a call to
   `__assert_rtn` on failure in the generated code. Both executions printed `こんにちは` and traced
   the clause. No incorrect Prolog result was observed.

### Resolution

All eight accessors containing `assert` now use `static inline`. Each translation unit has its own
definition and keeps its own assertion settings. Compiling a file that takes the addresses of
all eight functions with and without `-DNDEBUG` showed `non-external` for all eight in `nm -m`.
Both `mosac run --debug` paths preserved the output and clause trace. The generated-code
smoke test passed under ASan/UBSan with and without `MOSA_GC_STRESS=1`.

## Other results

- Phase A preserved the names, arities and order of all 180 built-ins. The 16/17-argument
  boundary and shared terms were checked.
- `15057310` exercises generated `push_soft`, `soft_commit` and direct calls to choice predicates.
  `f7478b4f` checks rollback and rebinding of incoming and outgoing calls on a reused bundled unit.
- macOS Release passed 294/294 CTest targets. Differential results agreed on 4,223/4,223
  project cases and 3,197/3,197 conformance cases.
- Debug with ASan/UBSan passed all 10 focused CTest targets, including `native_reattach`,
  `choice_exit` and `debugger`.
- An extra run with ASan/UBSan and `MOSA_GC_STRESS=1` passed eight of these targets. I stopped
  `choice_exit` and `debugger` after five minutes. Both results remain unverified in this combination.
  To reproduce, run `MOSA_GC_STRESS=1 ctest --test-dir build-asan -R '^(choice_exit|debugger)$'`.
- Debug with ASan/UBSan passed the generated-code smoke test with 13/13 comparisons and
  14/14 predicates attached, both normally and with `MOSA_GC_STRESS=1`.
