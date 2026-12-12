# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.5` (2026-12-12, in preparation). The v0.5.4 tag was not released.
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** Verify `v0.5.5` on all three platforms before tagging.
- **Last done:** Used `BuiltinPi` for test fixtures to avoid MSVC C4244 in `std::pair`.
- **Verified:** macOS `builtin_dispatch` and `term_scale` passed. All three commands report 0.5.5.
- **Next:** Check the three release archives, publish the release and update `gh-pages`.
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
- **Details:** Open questions, active decisions, and limits are in [open-items.md](open-items.md).
