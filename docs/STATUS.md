# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.5` (2026-12-12, latest). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Fixed [R01–R14](review-2026-12-14.md) and added regression tests for all 14 findings.
- **Verified:** macOS 294/294, diff 7,435/7,435. Seven targeted ASan/UBSan tests passed.
- **Also passed:** Six Prolog files under ASan/UBSan and separately under GC stress (see review).
- **Next:** Check Linux and Windows results in the next regular CI run.
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
- **Details:** Open questions, active decisions, and limits are in [open-items.md](open-items.md).
