# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7491/7491 (100.0%).
- **In progress:** none.
- **Last done:** Review 0.5.9 Wave 3 + review fixes (step cap, answer/msg/dbg limits, halt_now).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** Release 19/19 writer/session/msg/dbg/prolog/diff_tests_pl; conformance unchanged.
- **Sanitizers:** Debug ASan/UBSan pass (11/11: writer_budget/writer/msg/dbg_abort/stream/lexer).
- **GC stress:** 7/7 (writer_budget, stream_budget, output_stop, portray_halt, msg, dbg_abort) pass.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Review 0.5.9 Wave 4 (H-5, M-7, M-8, M-10, L-1).
- **Split first:** stream_budget/native_reg (772), file_flush (766), manual_check (757), native (750)+.
