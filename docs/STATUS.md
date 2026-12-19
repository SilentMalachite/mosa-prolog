# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.6` (2026-12-15). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** ADR 0032 (`EntryAux` choice-point split and `mosac` argument indexing).
- **Last done:** Prepared 0.5.6 with the R01–14 and CR-01–25 fixes after CI #318 passed all 11 jobs.
- **Decisions:** Match NaN spelling, round-trip all terms, keep the two original Japanese documents.
- **Verified:** All three tools report 0.5.6. macOS 294/294, diff 7,453/7,453.
- **Review checks:** Thirteen targeted ASan/UBSan tests passed.
- **ASan/UBSan + GC stress:** Six Prolog files passed at N=1, control.pl and native.pl at N=1000.
- **Focused GC stress:** The new control.pl and native.pl cases passed at N=1, including diff.
- **CR-07:** Both Windows jobs passed after switching the symlink check to SHA-256.
- **Next:** Review outstanding decisions in [open-items.md](open-items.md) before the next change.
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
