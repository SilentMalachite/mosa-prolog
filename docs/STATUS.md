# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Wave 3 Task 8 (BUG-08) R2: define_user_ops/import_ops, reexport ops, shadow_masks_.
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 299/299 CTest (9 deep-stack outside sandbox; diff 7,509/7,509 = 100.0%).
- **Sanitizers:** Debug ASan/UBSan 5/5 pass (operator_test, module_load, library_ops, prolog, smoke).
- **GC stress:** modules/operators/japanese.pl, library_ops, module_load pass at MOSA_GC_STRESS=1.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Wave 3 Task 9 (BUG-06 subsumes_term/2 shared variables).
- **Split first:** `native_reg_test` (772), `manual_check` (757), `native_test` (750), `lgt_exec` (749).
