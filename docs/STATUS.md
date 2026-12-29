# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Wave 5 Task 15 (BUG-12: orphan spy, lgt small-stack, running-stale reconsult).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 312/312 CTest (incl. 10/10 small_stack), diff_tests_pl, manual, suite.
- **Sanitizers:** Debug ASan/UBSan pass (10/10: debugger, reconsult, suite_*, clause_scan, load).
- **GC stress:** 6/6 pass at MOSA_GC_STRESS=1 (debugger, reconsult, suite_judge, scan, load, copy).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** All Wave 1–5 tasks (BUG-01..15) done; review remaining open items or prepare release.
- **Split first:** stream_budget/native_reg/debugger_test (772), lgt_exec (764), manual_check (757).
