# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.9` (2026-12-30). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7643/7643 (100.0%).
- **In progress:** none.
- **Last done:** Fixed all `library(json)` review items (EOF, direct write, no DCG, context, ch.12).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macos-clang Release 322/322 pass (incl. manual, package, diff; 10 stack tests).
- **JSON:** 84 tests pass (`lib_json` 83 + `japanese` 1); `MOSA_GC_STRESS=1` passes.
- **Memory:** 8 MiB: 60k ints/327k strs write, 524k space/196k str read; 9 MiB: 262k str (mosa/mosac).
- **Diagnostics:** Streams without positions count per `json_read/2`; public `context(PI, _)` used.
- **Unsure:** none.
- **Next:** Include `library(json)` in the next release notes.
- **Split first:** stream_open_safety (779), stream_budget/native_reg (772), file_flush (766), manual_check (757).
