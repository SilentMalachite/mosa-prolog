# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Wave 4 Task 13 BUG-10 review fixes (clang++ /MT, gen/PATH, OOM tests, Win stdio/layout).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macOS 300/300 non-diff/non-stack CTest + -WCL4 (9 small_stack EPERM in sandbox).
- **Sanitizers:** Debug ASan/UBSan pass (toolchain, mosac_oom, codegen*, catalog, cli, diff_smoke).
- **GC stress:** toolchain, mosac_oom pass at MOSA_GC_STRESS=1 (with prior codegen_project, catalog).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Wave 5 Task 14 (BUG-11 stream/arith heap-max budget consistency).
- **Split first:** `native_reg_test` (772), `manual_check` (757), `native_test` (750), `lgt_exec` (749).
