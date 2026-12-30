# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.8` (2026-12-20; v0.5.7 skipped due to MSVC C4244). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7503/7503 (100.0%).
- **In progress:** none.
- **Last done:** Review 0.5.9 Wave 6 + 5 review fixes (M-1, L-9, L-11, H-6-2).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** Release 311/311 (small_stack 10 sandbox-skipped); diff_tests_pl/diff_conformance pass.
- **Sanitizers:** Debug ASan/UBSan 10/10 pass (cache*/codegen_project/toolchain/tombstone/catalog/cli).
- **GC stress:** 11/11 pass (lexer/reader/stdin_read/writer_golden/cell/unify*/prolog/dbg).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Review 0.5.9 Wave 7 (H-6-1, M-12, L-10).
- **Split first:** stream_budget/native_reg (772), file_flush (766), manual_check (757), native (754).
