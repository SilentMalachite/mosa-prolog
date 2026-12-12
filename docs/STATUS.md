# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.3` is latest. The Windows build failed before v0.5.4 could be published.
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** Prepare `v0.5.5` and verify Windows before tagging.
- **Last done:** Used `BuiltinPi` for test fixtures to avoid MSVC C4244 in `std::pair`.
- **Verified:** Local macOS `builtin_dispatch` and `term_scale` passed with unchanged thresholds.
- **Next:** Verify all three platforms before publishing and updating `gh-pages`.
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
- **Details:** Open questions, active decisions, and limits are in [open-items.md](open-items.md).
