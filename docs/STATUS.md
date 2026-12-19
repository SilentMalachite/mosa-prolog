# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.6` (2026-12-15). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Final review fixes `ADR32-08`..`ADR32-10` (`key_arg >= 1` dispatch, `ScanLogWalk`, docs).
- **Decisions:** Owner decision A: `key_arg >= 1` only fails fast on zero candidates (matches interp).
- **Verified:** macOS 295/295 (9 deep-stack tests run outside the sandbox), diff 7,455/7,455.
- **Sanitizers:** Debug ASan/UBSan `choice_slim`, `native_*`, `codegen*`, `diff_tests_pl` (8/8) passed.
- **GC stress:** `choice_slim`, `native_tail`, `diff_tests_pl` passed at `MOSA_GC_STRESS=1`.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** Benchmarks not re-run after `ADR32-08`; `zebra` predicates have no keyless clauses.
- **Next:** Review outstanding decisions in [open-items.md](open-items.md) before the next change.
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
