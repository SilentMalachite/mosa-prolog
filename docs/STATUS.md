# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Wave 3 Task 7 (BUG-04) R3 fixes: converted-bad marks, CR lookahead, REPL unclosed, L2.
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 299/299 CTest (9 deep-stack outside sandbox; diff 7,493/7,493 = 100.0%).
- **Sanitizers:** Debug ASan/UBSan 13/13 pass (lexer, stdin_read, answer_prompt, session, prolog_tests).
- **GC stress:** read.pl, japanese.pl, stdin_read, answer_prompt, session pass at MOSA_GC_STRESS=1.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Wave 3 Task 8 (BUG-08 module-local op(0, Spec, Name) specifier mask).
- **Split first:** `native_reg_test` (772), `manual_check` (757), `native_test` (750), `lgt_exec` (749).
