# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Wave 5 Task 14 (BUG-11 stream budget/reclaim, tab Big, big / early cutoff).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 302/311 CTest (9 small_stack EPERM in sandbox) + 10/10 targeted + 7/7 conf.
- **Sanitizers:** Debug ASan/UBSan pass (5 stream tests, bigint, mosa BUG-11B CLI; 0 errors).
- **GC stress:** 5/5 pass at MOSA_GC_STRESS=1 (stream_budget, file_flush, safety, output_stop, big).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Wave 5 Task 15 (BUG-12 orphan spy, lgt small-stack, reconsult delete under choice).
- **Split first:** `native_reg_test` (772), `manual_check` (757), `native_test` (750), `lgt_exec` (749).
