# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Wave 2 Task 6 (BUG-05) review fixes: qualify '.'/2 box, tests, docs; Wave 2 done.
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 299/299 CTest (9 deep-stack outside sandbox; diff 7,482/7,482 = 100.0%).
- **Sanitizers:** Debug ASan/UBSan prolog_tests, debugger*, transcript_debug_*, diff_codegen_smoke.
- **GC stress:** control.pl, modules.pl, debugger*, transcript_debug_* (47/47) at MOSA_GC_STRESS=1.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Wave 3 Task 7 (BUG-04 user_input invalid UTF-8 in comment and give_back watermark).
- **Split first:** `native_reg_test` (772), `manual_check` (757), `native_test` (750), `lgt_exec` (749).
