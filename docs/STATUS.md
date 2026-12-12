# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.3` (2026-12-08, latest). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** none.
- **Last done:** Phase A/B review reduced compile-time validation and tail-call analysis costs.
  Retrying a failed parent load now reuses the bundled library's native unit.
- **Verified:** macOS CTest 294/294 and 7 focused ASan/UBSan tests with and without GC stress.
- **Next:** None pending (see [open-items.md](open-items.md) for optional maintenance items).
- **Split first:** `lgt_exec.cpp` (749), `native_reg_test.cpp` (772), and `native_test.cpp` (750).
- **Details:** Open questions, active decisions, and limits are in [open-items.md](open-items.md).
