# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7503/7503 (100.0%).
- **In progress:** none.
- **Last done:** Review 0.5.9 Wave 7 + 4 review fixes (Win raw probe/target, POSIX errno, env/toolchain).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** Release 310/310 (-LE diff; small_stack 10 sandbox-skipped; +process merge/block tests).
- **Sanitizers:** Debug ASan/UBSan 4/4 pass (process/console/toolchain/stream_open_safety).
- **GC stress:** 2/2 pass (stream_open_safety/non_regular_stream).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Review 0.5.9 Wave 8 (M-11, L-2).
- **Split first:** stream_open_safety (777), stream_budget/native_reg (772), file_flush (766), manual_check (757).
