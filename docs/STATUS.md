# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.6.0` (2027-01-02). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%); diff 7763/7763 (100.0%).
- **In progress:** none.
- **Last done:** Implemented `mosa-mcp` (ADR 0033) and passed final review (no Critical/High/Medium).
- **Decisions:** Owner decision A: keyless-free `key_arg >= 1` only fails fast on zero candidates.
- **Verified:** macos-clang 329/329 + GC-stress MCP 6/6 + 1 MiB stack MCP pass; conformance unchanged.
- **Graphics:** 98 tests pass (`lib_svg` 55 + `lib_html_canvas` 40 + `japanese` 3).
- **JSON:** 104 tests pass (`lib_json` 103 + `japanese` 1) + open-pipe C++ test; GC stress passes.
- **Memory:** 8 MiB: 60k ints/524k space/196k str (mosa/mosac); 262k str GC 73->45 (mosa), 19 (mosac).
- **Unsure:** none.
- **Next:** none (0.6.0 released; awaiting next task).
- **Split first:** stream_open_safety (779), stream_budget/native_reg (772), file_flush (766), manual_check (757).
