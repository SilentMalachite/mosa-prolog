# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.3` (2026-12-08, latest). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** [AB7-I01](review-2026-12-12-phase-a-b-round6.md#resolution) fixed in Phase B.
- **Change:** Eight `runtime.hpp` accessors now have internal linkage across `NDEBUG` settings.
- **Verified:** macOS Release 294/294, diff 7,420/7,420, both `mosac run --debug` build paths.
- **Debug:** ASan/UBSan 6/6 focused tests, including 5/5 rerun with `MOSA_GC_STRESS=1`.
- **Next:** No pending Phase A/B review items.
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
- **Details:** Open questions, active decisions, and limits are in [open-items.md](open-items.md).
