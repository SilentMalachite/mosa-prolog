English | [日本語](README.ja.md)

# Mosa Prolog

[![CI](https://github.com/SilentMalachite/mosa-prolog/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/SilentMalachite/mosa-prolog/actions/workflows/ci.yml)
[![ISO conformance](https://img.shields.io/endpoint?url=https%3A%2F%2Fraw.githubusercontent.com%2FSilentMalachite%2Fmosa-prolog%2Fmain%2Fdocs%2Fconformance.json)](https://github.com/SilentMalachite/mosa-prolog/blob/main/docs/conformance.md)
[![Version](https://img.shields.io/badge/version-0.7.0-blue)](CHANGELOG.md)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE)

Mosa Prolog is an ISO/IEC 13211-1 Prolog system written in C++20.

- **`mosa`** — interactive Prolog interpreter (REPL and script runner)
- **`mosac`** — compiles Prolog programs via C++20 into standalone executables
- **`mosa-mcp`** — standalone Model Context Protocol (MCP) server for deterministic reasoning and proof trees
- **UTF-8 & Japanese support** — Japanese atom/variable names and Japanese messages

## Install

Download Mosa Prolog 0.7.0 from the [Releases page](https://github.com/SilentMalachite/mosa-prolog/releases):

| Platform | Package | Requirements |
| --- | --- | --- |
| macOS (Apple Silicon) | `mosa-0.7.0-macos-arm64.tar.gz` | macOS 26 or later |
| Linux (x86_64) | `mosa-0.7.0-linux-x86_64.tar.gz` | glibc of Ubuntu 24.04 or later |
| Windows (x64) | `mosa-0.7.0-windows-x86_64.zip` | Windows 10 22H2+ / 11 (Smart App Control off) |

Unpack the archive and add its `bin` folder to your `PATH`. Because the packages are not signed, see [Chapter 2 of the manual](docs/manual/en/02-install.md) for step-by-step installation (including macOS quarantine removal and Windows SmartScreen).

`mosa` has no external runtime dependencies; only `mosac` needs a C++20 compiler.

### Quick start

```console
$ mosa
?- X = hello.
X = hello.
?- halt.
```

Compile a Prolog file into a standalone executable with `mosac`:

```prolog
% hello.pl
:- initialization(main, main).
main :- write('Hello from mosac!'), nl.
```

```console
$ mosac build hello.pl -o hello
$ ./hello
Hello from mosac!
```

The resulting executable runs standalone without `mosa` or a C++ compiler.

## Build from source

Requires Git, CMake 3.25+, Ninja (macOS/Linux), and a C++20 compiler (Apple Clang 17, GCC 13+, Clang 17+, or MSVC 2022 v17.8+).

On macOS, run `xcode-select --install` and `brew install cmake ninja`. On Ubuntu 24.04, `sudo apt update && sudo apt install git g++ cmake ninja-build` installs everything.

### Build and test

```sh
git clone https://github.com/SilentMalachite/mosa-prolog.git
cd mosa-prolog
cmake --preset macos-clang
cmake --build --preset macos-clang
ctest --preset macos-clang
```

Use `macos-clang`, `linux-gcc`, `linux-clang`, or `windows-msvc` for your OS. Executables are written to `build/` (`build/Release/` on Windows).

## MCP Server (`mosa-mcp`)

`mosa-mcp` exposes Mosa Prolog as a zero-dependency **Model Context Protocol (MCP)** server over stdio (newline-delimited JSON-RPC 2.0). Every call runs statelessly on a fresh sandboxed `Machine` with configurable step and heap limits, returning deterministic answers and exact derivation traces.

| Tool | Role |
| --- | --- |
| `check_kb` | Check syntax, singleton variables (including Japanese `_変数` names), undefined calls, and undefined exports |
| `reason` | Prove a query deterministically and return bindings, `false`, and exact proof trees (`facts_used`, `rules_used`) |
| `diagnose` | Explain why a query succeeded (`why`) or failed (`why_not` / `what_needs`: missing facts, undefined predicates, blocking negations) |
| `what_if` | Compare baseline vs. hypothetical KB changes (`add_clauses`, `remove_clauses`, `remove_predicates`, `replace_clauses`) |

```json
{
  "mcpServers": {
    "mosa-prolog": {
      "command": "mosa-mcp",
      "args": ["--heap-max", "64", "--max-steps", "100000"]
    }
  }
}
```

Pass `--allow-dir <dir>` (repeatable) to allow `kb_file` reads inside specific directories. File writes via `open/3,4` and reads outside allowed directories and standard libraries are disabled.

## Performance

Median wall-clock time (ms) of 5 runs after 1 warmup on Apple M1 Max (macOS 27.3, Apple Clang 21.0.0, Release), comparing `mosa 0.5.6` (with ADR 0032) with `SWI-Prolog 11.0.3` (`swipl -q -O`). `mosac` measures pre-built Release executables (excluding compile time).

| Benchmark | `mosac` (ms) | `swipl -O` (ms) | `mosa` (ms) |
| --- | ---: | ---: | ---: |
| `nrev` | 152 | 142 | 2202 |
| `queens` | 141 | 132 | 1912 |
| `zebra` | 672 | 233 | 1542 |
| `tak` | 78 | 73 | 1060 |
| `deriv` | 86 | 88 | 713 |
| `crypt` | 58 | 88 | 949 |
| `bigint` | 2161 | 74 | 2134 |

`mosac` starts quickly (`4 ms` vs. `22 ms` for `swipl -O` on `nrev` `N=1`), beats `swipl -O` on `crypt` (`58 ms` vs. `88 ms`, `1.5×`), matches or edges past it on `deriv` (`86 ms` vs. `88 ms`, `1.0×`), and stays within ~10% on `tak`, `queens`, and `nrev`, while `swipl -O` is faster on `zebra` and `bigint` reflects GMP vs. Mosa's zero-dependency implementation; see [Benchmarks](docs/bench.md) for methodology, GC memory stability, v0.5.2 dispatch scaling, and reproduction steps.

## Documentation

- [Manual](docs/manual/en/README.md) ([日本語](docs/manual/ja/README.md)) — tutorial, Japanese support, `mosac`, debugger, and reference
- [CHANGELOG](CHANGELOG.md) — release notes and known limits
- [Specification](docs/SPEC.md) — language specification and architecture
- [Benchmarks](docs/bench.md) — `mosa` vs. `mosac` performance (up to 16.9× speedup) and GC memory stability
- [Conformance](docs/conformance.md) & [Interpreter/Compiler Agreement](docs/agreement.md) — 99.3% ISO conformance and zero interpreter/`mosac` diff mismatches (7,763/7,763)

## License

Apache-2.0. See [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE).
