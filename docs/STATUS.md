# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Review 0.5.9 Wave 1 (H-1, M-2, M-14, H-7) + lgt_io remove_all traversal guard.
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** diff 7480/7480 (MOSA_LIB on/off match), badge/diff_module/suite/link check pass.
- **Sanitizers:** Debug ASan/UBSan pass (9/9 + 1 MiB stack_deep_suite on build-asan).
- **GC stress:** 5/5 pass at MOSA_GC_STRESS=1 (debugger*, reconsult, suite_judge, load_throw).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Review 0.5.9 Wave 2 (H-4, H-2, M-13, M-3, M-4, L-3).
- **Split first:** stream_budget/native_reg (772), file_flush (766), manual_check (757), native (750)+.
