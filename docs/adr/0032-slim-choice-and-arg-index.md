English | [日本語](0032-slim-choice-and-arg-index.ja.md)

Status: Approved (2026-12-19; amends ADR 0009/0031 native clause dispatch and `prefers_heap`, and ADR 0010 choice-point state accounting). Amended 2026-12-20 (final review ADR32-08, ADR32-11, owner decision A): `key_arg >= 1` requires no keyless clauses and only fails fast on zero candidates.

## Context

`Entry` grew to 320 bytes with five non-trivial members (`IdList` and four `shared_ptr`s), inflating choice-stack bandwidth, destructor work, and `push_frame` / `backtrack` / GC root overhead on backtracking-heavy code (`zebra`).
In addition, `mosac` dispatched and computed `always_pushes_choice` (`prefers_heap`) only on argument 0, so predicates keyed on a later argument (`mem/2`, `right_of/3`, `next_to/3`) always spilled a heap frame and pushed a choice point even on `[]`.

## Decision

1. Slim `Entry` + `EntryAux`: keep hot POD fields (including scan key fields `key_kind`, `key_arity`, `key_value`) and `std::unique_ptr<EntryAux> aux` in `Entry` (`sizeof(Entry) <= 160`, move-only; `aux == nullptr` for `rt::push_alternative` and all clause scans), moving cold fields (`candidates`, `else_goal`, `env`, `recovery`, `collect`, `pattern`, `cont`, `soft_id`, `cond_ok`, `armed`, `module`, `gen_kind`, `sink_kind`) into `EntryAux` counted in `Heap::state()` on construction/destruction (ADR 0010 Amendment 3).
2. Choice-stack fast paths: `rt::push_alternative` builds a `Pick::Native` `Entry` via named fields and shares `push_frame` stamping, `push_frame` calls `count_vectors` only when `stack` or `scan_log` passes its charged peak between ADR 0010 Amendment 5 recounts (including pair-memo limit checks), `backtrack` switches on `Pick` with inline `catch_log`/`extras` guards, `redo_native` skips `soft_id`/`candidates` when `aux == nullptr`, and `GcVisitor::entry` skips `EntryAux` roots when `aux == nullptr`.
3. Discriminating-argument dispatch: `mosac` picks the first non-meta-wrapped argument `key_arg` (`0 <= key_arg < arity`) having at least one keyed clause on `arg == 0` or no keyless clauses on `arg >= 1`, and reads `rt::arg(r, frame, key_arg)` in `<proc>_call`; `key_arg == 0` narrows to keyed plus keyless clauses as before, while `key_arg >= 1` never narrows and only fails at once (zero heap allocation, no choice point) when no clause key matches, so choice-point existence matches the first-argument-only interpreter; `always_pushes_choice` is true when no `key_arg` qualifies or `key_arg == 0` has at least two keyless clauses.

## Rejected alternatives

Packing `Pick::Native` and `Pick::Clauses` fields into a `union` to force `sizeof(Entry) <= 128`: complicates `detach_native` (`hold_alternatives`), which stamps `cursor` and `generation` onto live `Pick::Native` entries while preserving their native spans.
Multi-argument decision trees across several head positions at once: complicates clause-order preservation when keyed and keyless clauses interleave and expands generated C++ disproportionately to single-argument indexing.

## Consequences

`rt::push_alternative` and `redo_native` perform zero auxiliary allocation and trivial pointer-null destruction, choice-stack memory footprint is halved, and `mem/2`-style predicates fail on mismatched keys like `[]` in one tag test without spilling registers or pushing a choice point.
`Entry` becomes move-only across `libmosa`, `EntryAux` allocations remain bounded by `--heap-max`, and observable semantics (including whether a call exits deterministically, hence `setup_call_cleanup/3` timing), debugger ports, cleanups, and `detach_native` remain unchanged (`mosatest --diff` zero diff).
