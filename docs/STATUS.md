# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.6.0` (2027-01-02, preparing). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7763/7763 (100.0%).
- **In progress:** Release `v0.6.0` (build, test, tag, publish, and update `gh-pages`).
- **Last done:** Prepared 0.6.0 release (version bump, EN/JA CHANGELOG with 3 libraries & manual).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macos-clang 322/322 pass (312+10), GC stress, 8 MiB streaming, Node JS tests pass.
- **Graphics:** 98 tests pass (`lib_svg` 55 + `lib_html_canvas` 40 + `japanese` 3).
- **JSON:** 104 tests pass (`lib_json` 103 + `japanese` 1) + open-pipe C++ test; GC stress passes.
- **Memory:** 8 MiB: 60k ints/524k space/196k str (mosa/mosac); 262k str GC 73->45 (mosa), 19 (mosac).
- **Unsure:** none.
- **Next:** Push `main` and `v0.6.0`, publish Release, update `gh-pages`, mark 0.6.0 released.
- **Split first:** stream_open_safety (779), stream_budget/native_reg (772), file_flush (766), manual_check (757).
