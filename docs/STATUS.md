# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Review 0.5.9 Wave 2 re-review fixes (FIFO precheck, PIPE_BUF partial write, tests).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** Release 13/13 (fifo x5), GC stress 5/5; ISO 2317/2334 (99.3%), lib 600/605 (99.2%).
- **Sanitizers:** Debug ASan/UBSan pass (9/9 stream/fifo/file_flush tests on build-asan).
- **GC stress:** 5/5 pass at MOSA_GC_STRESS=1 (stream_table, non_regular, read_prop, safety, fifo).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Review 0.5.9 Wave 3 (H-3, L-6, L-7, L-8).
- **Split first:** stream_budget/native_reg (772), file_flush (766), manual_check (757), native (750)+.
