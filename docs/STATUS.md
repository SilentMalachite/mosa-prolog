# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7495/7495 (100.0%).
- **In progress:** none.
- **Last done:** Review 0.5.9 Wave 4 re-review fixes (HaltSetAside halt_pending, mid-load respell_spies).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** Release 64/64 (dbg/tombstone/machine/native/prolog_tests/diff 7495/7495); conformance ok.
- **Sanitizers:** Debug ASan/UBSan 17/17 pass (tombstone/dbg/reconsult/module/machine/native/choice_slim).
- **GC stress:** 10/10 pass (tombstone/dbg/wave4/reconsult/machine/native/tail/reattach).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Review 0.5.9 Wave 5 (M-5, M-6, L-5, M-9, L-4).
- **Split first:** stream_budget/native_reg (772), file_flush (766), manual_check (757), native (754).
