# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.6` (2026-12-15). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** ADR 0032 code-review fixes (choice construction, dispatch API, tests, bench docs).
- **Last done:** Implemented ADR 0032 (`Entry`/`EntryAux` split and `mosac` `key_arg` dispatch).
- **Decisions:** `sizeof(Entry) <= 160` (152 B), keep NaN spelling, round-trip all terms.
- **Verified:** macOS 295/295, diff 7,453/7,453, suite 99.3%/99.2%, manual 268/268.
- **Sanitizers:** Debug ASan/UBSan 190/190 + conformance suite + `choice_slim` at N=1 passed.
- **GC stress:** 264/264 at `MOSA_GC_STRESS=1` and 9/9 heavy tests at `MOSA_GC_STRESS=1000` passed.
- **Benchmarks:** Updated `bench.json`/docs (`zebra` 667 ms, `tak` 74 ms, `deriv` 81 ms).
- **Next:** Review outstanding decisions in [open-items.md](open-items.md) before the next change.
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
