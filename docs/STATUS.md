# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20, preparing; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Fixed MSVC C4244 in `choice_slim_test.cpp` and bumped version/docs to `0.5.8`.
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 295/295 (9 deep-stack tests run outside the sandbox), diff 7,455/7,455.
- **Sanitizers:** Debug ASan/UBSan `choice_slim`, `native_*`, `codegen*`, `diff_tests_pl` (8/8) passed.
- **GC stress:** `choice_slim`, `native_tail`, `diff_tests_pl` passed at `MOSA_GC_STRESS=1`.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Review outstanding decisions in [open-items.md](open-items.md) before the next change.
- **Split first:** `native_reg_test` (772), `native_test` (750), `lgt_exec` (749), `choice_slim_test` (745).
