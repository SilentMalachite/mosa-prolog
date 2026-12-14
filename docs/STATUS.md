# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.5` (2026-12-12, latest). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Fixed CR-01 through CR-25 from the second review on 2026-12-14.
- **Decisions:** Match NaN spelling, round-trip all terms, keep the two original Japanese documents.
- **Verified:** macOS 294/294, diff 7,453/7,453. Thirteen targeted ASan/UBSan tests passed.
- **ASan/UBSan + GC stress:** Six Prolog files passed at N=1, control.pl and native.pl at N=1000.
- **Focused GC stress:** The new control.pl and native.pl cases passed at N=1, including diff.
- **CR-07:** Compare SHA-256 of link and target contents after Windows compare_files failed (#316–317).
- **Next:** Check both Windows jobs on the latest push. Both paths and a mismatch passed on macOS.
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
- **Details:** Open questions, active decisions, and limits are in [open-items.md](open-items.md).
