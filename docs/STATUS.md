# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.9` (2026-12-30, preparing). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7558/7558 (100.0%).
- **In progress:** none.
- **Last done:** Prepared 0.5.9 release (version bump, EN/JA CHANGELOG & manual, v0.5.9 tag).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** Release 322/322 (all pass incl. diff & small_stack 10); release checks/pkg pass.
- **Sanitizers:** Debug ASan/UBSan 15/15 pass (incl. prolog_tests, diff_codegen_smoke, Wave 2-7).
- **GC stress:** 4/4 pass (prolog_tests, native_tail, choice_slim, stack_deep_suite).
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none (all 7 benchmarks emit identical code paths before and after `ADR32-08`/`11`).
- **Next:** Push `main` and `v0.5.9` (owner action), then mark 0.5.9 released in STATUS.md.
- **Split first:** stream_open_safety (779), stream_budget/native_reg (772), file_flush (766), manual_check (757).
