# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.9` (2026-12-30). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7608/7608 (100.0%).
- **In progress:** none.
- **Last done:** Added Prolog `library(json)` for atoms, code lists and text streams, with EN/JA docs.
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macos-clang Release 322/322 pass, including manual, package and differential tests.
- **JSON:** 49 new tests pass. `MOSA_GC_STRESS=1 build/mosatest tests/pl/lib_json.pl` passes.
- **0.5.9 checks:** Debug ASan/UBSan 15/15 and GC stress 4/4 passed before the JSON addition.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Unsure:** none.
- **Next:** Include `library(json)` in the next release notes.
- **Split first:** stream_open_safety (779), stream_budget/native_reg (772), file_flush (766), manual_check (757).
