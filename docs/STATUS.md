# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Wave 2 Task 6 (BUG-05) R3 Low fixes: diff tests, Call warning test, M-23 docs.
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 299/299 CTest (9 deep-stack outside sandbox; diff 7,493/7,493 = 100.0%).
- **Sanitizers:** Debug ASan/UBSan codegen*, diff_codegen_smoke, prolog_tests pass.
- **GC stress:** modules.pl at MOSA_GC_STRESS=1 (R2 control.pl, debugger*, transcript_debug_*).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Wave 3 Task 7 (BUG-04 user_input invalid UTF-8 in comment and give_back watermark).
- **Split first:** `native_reg_test` (772), `manual_check` (757), `native_test` (750), `lgt_exec` (749).
