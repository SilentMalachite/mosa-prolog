# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Hardened Wave 2 Task 4 (BUG-02 abort probe, UTF-8 unification, atom_test split).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 298/298 (9 deep-stack tests run outside the sandbox), diff 7,455/7,455.
- **Sanitizers:** Debug ASan/UBSan `atom*`, `bigint*`, `toolchain`, `console`, `format_det` (8/8).
- **GC stress:** `atom*`, `bigint*`, `format_det` (6/6) passed at `MOSA_GC_STRESS=1`.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Wave 2 Task 5 (BUG-01 same_term cycle and shared-DAG pair memoization).
- **Split first:** `native_reg_test` (772), `manual_check` (757), `native_test` (750), `lgt_exec` (749).
