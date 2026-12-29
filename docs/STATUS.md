# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7484/7484 (100.0%).
- **In progress:** none.
- **Last done:** Review 0.5.9 Wave 2 4th-review Win fixes (probe_read_exists NUL, UNC pipe precheck).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** Release 306/306 non-stack (incl. diff_tests_pl/conformance); Win impl awaits CI.
- **Sanitizers:** Debug ASan/UBSan pass (7/7: non_regular, stream_*, prolog_tests).
- **GC stress:** 6/6 + close.pl pass at MOSA_GC_STRESS=1.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Review 0.5.9 Wave 3 (H-3, L-6, L-7, L-8).
- **Split first:** stream_budget/native_reg (772), file_flush (766), manual_check (757), native (750)+.
