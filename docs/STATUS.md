# Status

- **Phase:** 0–14 done (all planned phases complete).
- **Release:** `mosa 0.5.3` (2026-12-08, latest). See [CHANGELOG.md](../CHANGELOG.md).
- **Conformance:** ISO 2317/2334 (99.3%), library 600/605 (99.2%).
- **In progress:** Phase A/B review fixes: AB-m04 (high-arity boundary & dead arity guards).
- **Last done:** Phase A interpreter speedup (O(1) dispatch + stack `embody_leaf`; `nrev` -27%).
- **Next:** Phase B (`mosac` WAM-like args & self-tail loop) on a new branch, starting with ADR 0031.
- **Split first:** `src/machine/lgt_exec.cpp` (749 lines) before its next edit.
- **Details:** Open questions, active decisions, and known limits are in [open-items.md](open-items.md).
