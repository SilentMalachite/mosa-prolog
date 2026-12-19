# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.6` (2026-12-15). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Fixed all ADR 0032 review items (`ADR32-01`..`ADR32-07`).
- **Decisions:** `sizeof(Entry) == 160` (inline `IndexKey`), pair-memo peak recount, GC scan prune.
- **Verified:** macOS 295/295, diff 7,453/7,453, suite 99.3%/99.2%, manual 268/268.
- **Sanitizers:** Debug ASan/UBSan 190/190 + `aux` assertions + all-`KeyKind` `cslim` unit passed.
- **GC stress:** 266/266 at `MOSA_GC_STRESS=1` and 13/13 heavy at `MOSA_GC_STRESS=1000` passed.
- **Benchmarks:** Same-env `0.5.6` → ADR 0032: `zebra` 744→678, `tak` 105→78, `deriv` 116→84 ms.
- **Next:** Review outstanding decisions in [open-items.md](open-items.md) before the next change.
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
