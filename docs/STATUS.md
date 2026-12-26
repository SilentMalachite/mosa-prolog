# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Wave 2 Task 4 (BUG-02 BigInt div/text/double UB and AtomTable non-scalar UTF-8 fix).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 297/297 (9 deep-stack tests run outside the sandbox), diff 7,455/7,455.
- **Sanitizers:** Debug ASan/UBSan `bigint*`, `atom_alloc`, `choice_slim`, `native_*`, `codegen*` (10/10).
- **GC stress:** `bigint*`, `atom_alloc`, `prolog_tests` (5/5) passed at `MOSA_GC_STRESS=1`.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Wave 2 Task 5 (BUG-01 same_term cycle and shared-DAG pair memoization).
- **Split first:** `native_reg_test` (772), `manual_check` (757), `native_test` (750), `lgt_exec` (749).
