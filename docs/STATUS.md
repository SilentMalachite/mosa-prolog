# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.9` (2026-12-30). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7740/7740 (100.0%).
- **In progress:** none.
- **Last done:** Added pure-Prolog `library(svg)` and `library(html_canvas)` with docs and tests.
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macos-clang Release 322/322 pass (312 + 10 stack), XML/JSON/JS checks pass.
- **Graphics:** 75 tests pass (`lib_svg` 44 + `lib_html_canvas` 28 + `japanese` 3).
- **JSON:** 104 tests pass (`lib_json` 103 + `japanese` 1) + open-pipe C++ test; GC stress passes.
- **Memory:** 8 MiB: 60k ints/524k space/196k str (mosa/mosac); 262k str GC 73->45 (mosa), 19 (mosac).
- **Unsure:** none.
- **Next:** Include `library(json)`, `library(svg)`, and `library(html_canvas)` in release notes.
- **Split first:** stream_open_safety (779), stream_budget/native_reg (772), file_flush (766), manual_check (757).
