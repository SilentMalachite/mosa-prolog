# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Wave 3 Task 9 (BUG-06 closed: ISO 8.2.4 compliant; +15 unify.pl tests).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 301/301 CTest (diff 7,534/7,534; 0 differences).
- **Sanitizers:** Debug ASan/UBSan pass (unify.pl, prolog_tests, pair_limit, suite_judge_test).
- **GC stress:** unify.pl and japanese.pl pass at MOSA_GC_STRESS=1.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Wave 3 Task 10 (BUG-07 print/1,2 portray/1 unwind and abort output leak).
- **Split first:** `native_reg_test` (772), `manual_check` (757), `native_test` (750), `lgt_exec` (749).
