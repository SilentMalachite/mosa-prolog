# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7503/7503 (100.0%).
- **In progress:** none.
- **Last done:** CI fixes: GCC -Warray-bounds (alloc tests), MSVC C4244, win symlink path.
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** Release 309/309 (-LE diff; small_stack 10 sandbox-skipped).
- **Sanitizers:** Debug ASan/UBSan 4/4 pass (unify_alloc/embody_alloc/debugger_wave4/cache_place).
- **GC stress:** 4/4 pass (unify_alloc/embody_alloc/debugger_wave4/cache_place).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Review 0.5.9 Wave 7 (H-6-1, M-12, L-10).
- **Split first:** stream_budget/native_reg (772), file_flush (766), manual_check (757), native (754).
