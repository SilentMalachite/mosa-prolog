# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.9` (2026-12-30). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7663/7663 (100.0%).
- **In progress:** none.
- **Last done:** Improved `library(json)` (self-delimiting read, zero-at loops, dispatch, tests).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macos-clang Release 322/322 pass (incl. manual, package, diff; 10 stack tests).
- **JSON:** 104 tests pass (`lib_json` 103 + `japanese` 1) + open-pipe C++ test; GC stress passes.
- **Memory:** 8 MiB: 60k ints/524k space/196k str (mosa/mosac); 262k str GC 73->45 (mosa), 19 (mosac).
- **Diagnostics:** Streams without positions count per `json_read/2`; public `context(PI, _)` used.
- **Unsure:** none.
- **Next:** Include `library(json)` in the next release notes.
- **Split first:** stream_open_safety (779), stream_budget/native_reg (772), file_flush (766), manual_check (757).
