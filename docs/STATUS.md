# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.3` (2026-12-08, latest). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** [Round 6 review](review-2026-12-12-phase-a-b-round6.md) through `36a39e28`.
- **Verified:** macOS Release 294/294, diff 7,420/7,420, ASan/UBSan, GC-stress smoke 13/13.
- **Extra run:** Stopped ASan/UBSan + `MOSA_GC_STRESS=1` on choice_exit and debugger after 5 min.
- **Next:** AB7-I01. Fix the `runtime.hpp` inline definition mismatch in `mosac run --debug`.
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
- **Details:** Open questions, active decisions, and limits are in [open-items.md](open-items.md).
