# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.9` (2026-12-30). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7608/7608 (100.0%).
- **In progress:** none.
- **Last done:** Reviewed Prolog `library(json)` at 74ee2fd4. Findings below remain open.
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macos-clang Release 322/322 pass, including manual, package and differential tests.
- **JSON:** 49 new tests pass. `MOSA_GC_STRESS=1 build/mosatest tests/pl/lib_json.pl` passes.
- **JSON memory:** Unicode escapes and array output retain choice points until the document ends.
- **JSON errors:** Missing locations on stdin and float overflow. Wrong token after lone surrogates.
- **Unsure:** none.
- **Next:** Avoid interning each document in `json_write/2` by writing validated codes directly.
- **Split first:** stream_open_safety (779), stream_budget/native_reg (772), file_flush (766), manual_check (757).
