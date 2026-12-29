English | [日本語](0005-streams.ja.md)

Status: Approved (2026-10-25)

## Context

I/O predicates advance the same cursor for files, standard I/O and memory.
If the location is not decided first, open, get and write will each have their own shape.
SPEC section 6 says abstract class. The public header mosa.hpp is not extended until phase 7.

## Decision

Stream is a vector of values in Impl. It is not an abstract class. The kinds are File, Standard, Memory. The data is Text or Binary. The modes are Read, Write, Append.
It holds the bytes, the cursor, a closed flag, reposition and aliases. The default encoding is utf8. The default type is text. It is placed right after operators.
The predicate names are open_string/2 and with_output_to/2. A text newline is a single U+000A for both files and memory, on every OS. The aliases at startup are user_input, user_output, user_error.

## Rejected alternatives

The alternative name open_memory/2. It would not match the name in SPEC section 8.
Leaving newlines to C++ text mode. On Windows they become CR LF, and the test bytes would differ by OS.
Adding stream operations to mosa.hpp. The public API stays create, consult, query, next, halt.

## Consequences

Stream code may be written once this ADR is approved.
Files are opened in binary mode. consult already uses ios::binary. nl writes the single byte 0x0A.
The goal of with_output_to/2 runs in the current context. The module wrapping is not added until phase 4.

## Amendment (2026-12-02, owner decision A)

Context: The Logtalk Unicode suite checks `encoding('UTF-8')`, `bom(true/false)` on file text streams, and no `encoding/1` or `bom/1` on binary streams.
Reporting `encoding(utf8)` and omitting `bom/1` caused Unicode tests to be skipped or fail.

Decision: Report `encoding('UTF-8')` by default and accept `'UTF-8'`, `utf8`, and `'utf-8'` as input.
Text file streams have `bom/1` (`open/4` defaults to `true` on read, `false` on write, never read/written on append) with position 0 right after the 3-byte leading BOM.
Binary streams omit `encoding/1` and `bom/1` properties and never read or write a BOM.

Rejected: Keeping `encoding(utf8)` or reporting `bom/1` on binary, standard, and memory streams; keeping `bom(false)` files still skipping a leading BOM on `read/1`.

Consequences: `Stream` tracks `has_bom_prop`, `bom`, and `bom_bytes`; `reset_at_end` and `set_stream_position` start at `bom_bytes`.
Standard streams, memory streams, and `consult/1` still skip only a leading U+FEFF; `stream_property/2` omits `encoding/1` and `bom/1` on binary streams and `bom/1` on standard/memory streams.

## Amendment (2026-12-29)

Context: Keeping closed entries in `std::vector<Stream>` lets `with_output_to/2`, `print/1,2`, and `open/close` loops accumulate tombstones forever.
Scanning all entries for aliases, properties, and budgets then degrades to `O(N^2)`.

Decision: Replace `Impl::streams` with value-stored `StreamTable` (monotonic `next_id_`, `std::map<std::size_t, Stream>` holding only open streams including 0..2, and `std::set<std::string, std::less<>>` for closed aliases).
Pre-allocate a `std::map::node_type` before truncating so registration stays `noexcept`, and immediately `erase` non-standard streams on close.

Rejected: Periodic compaction of `std::vector` tombstones; reusing `'$stream'(N)` numbers (violates ISO 8.11 non-reuse); `std::unordered_map` (breaks open-order enumeration in `stream_property/2`).

Consequences: Open streams enumerate in ascending ID (open) order, closed handles still raise `existence_error` (`domain_error(stream, S)` in `current_input/output`), and closed aliases keep raising `existence_error` until reopened.
Repeated `with_output_to/2` and `open/close` loops run in constant memory and `O(log K)` time.
