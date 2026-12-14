# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.5` (2026-12-12, latest). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** [Repository review](review-2026-12-14.md) at `28a23572`. Open findings include 4 P1 and 10 P2.
- **Verified:** macOS 294/294, diff 7,420/7,420. All 14 findings reproduced separately.
- **Next:** Fix R01 by rejecting embedded NULs before opening a file.
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
- **Details:** Open questions, active decisions, and limits are in [open-items.md](open-items.md).
