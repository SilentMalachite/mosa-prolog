# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** BUG-12 secondary fixes (ensure_loaded/load_kept, surviving spy, lgt_exec bounds).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 313/313 CTest (incl. 10/10 small_stack), package_layout, suite.
- **Sanitizers:** Debug ASan/UBSan pass (9/9 + 1 MiB stack_deep_suite on build-asan).
- **GC stress:** 5/5 pass at MOSA_GC_STRESS=1 (debugger*, reconsult, suite_judge, load_throw).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** All Wave 1–5 tasks (BUG-01..15) done; review remaining open items or prepare release.
- **Split first:** stream_budget/native_reg (772), manual_check (757), native (750), choice_slim (749).
