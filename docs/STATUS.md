# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.9` (2026-12-30). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7614/7614 (100.0%).
- **In progress:** none.
- **Last done:** Fixed all five JSON memory and diagnostic issues from review 68a72cdb in Prolog.
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macos-clang Release 322/322 pass, including manual, package and differential tests.
- **JSON:** 55 tests pass. `MOSA_GC_STRESS=1 build/mosatest tests/pl/lib_json.pl` passes.
- **Memory:** 100k integers at 32 MiB and 32k Unicode escapes at 8 MiB pass in mosa and mosac.
- **Diagnostics:** Streams without positions count from the start of each `json_read/2` call.
- **Unsure:** none.
- **Next:** Include `library(json)` in the next release notes.
- **Split first:** stream_open_safety (779), stream_budget/native_reg (772), file_flush (766), manual_check (757).
