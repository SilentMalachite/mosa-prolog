English | [日本語](0033-mcp-server.ja.md)

Status: Approved (2027-01-02).

## Context

To serve as a verifiable reasoning auditor for LLM agents (following the role split between natural-language translation and deterministic Prolog deduction), Mosa Prolog needs a Model Context Protocol (MCP) server.
It must preserve the repository's zero-dependency C++20 single-binary policy while preventing stdout corruption, infinite loops, and unintended file side effects.

## Decision

Add a standalone C++20 binary `mosa-mcp` (newline-delimited JSON-RPC 2.0 over stdio) linked against `libmosa`, accepting ISO Prolog directly (with full UTF-8 and Japanese support) and executing every request on a fresh stateless `Machine` to expose `check_kb`, `reason`, `diagnose`, and `what_if`.
Extend `Machine::Impl` with opt-in step limits, redirectable standard streams, sandbox switches (`disable_stdin`, `sandbox_no_open`, `sandbox_no_file_load`, `allowed_read_dirs`), and a `TraceObserver` hook on `DebugBox` with stack-depth-coupled undo for exact proof trees and failure diagnosis.

## Rejected alternatives

External Python or TypeScript wrapper using an official MCP SDK: adds a runtime dependency and breaks standalone zero-dependency distribution across three OSes.
Prolog meta-interpreter built on `clause/2`: cannot faithfully execute static predicates, cuts, module qualification, or standard library calls as-is.
Custom intermediate logic language (such as Euclid-IR): weakens Mosa Prolog's core advantages of ISO conformance and direct human auditing of Japanese Prolog rules.

## Consequences

Normal execution in `mosa`, `mosac`, and `mosatest` only checks `step_limit == 0` and `trace_observer == nullptr`, leaving semantics, performance, and `sizeof(Entry)` (ADR 0032) unchanged.
`mosa-mcp` ships as a standalone executable on macOS, Linux, and Windows, returning deterministic answers, proof trees, failure diagnoses, and counterfactual comparisons safely.
