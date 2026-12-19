English | [日本語](bench.ja.md)

# Benchmarks

`mosatest --bench` measures wall-clock execution time for both the `mosa` interpreter and the Release executable built by `mosac` (median of 5 full-process runs each) and reports the speedup ratio (`interpreter / translated`).

## Main results

Measured on Apple M1 Max (macOS, Apple Clang 21.0, Release). The same baseline numbers are stored in [bench.json](bench.json) (auto-generated; do not edit by hand).

| Program | N | Interpreter (ms) | Translated (ms) | Speedup |
| --- | ---: | ---: | ---: | ---: |
| `nrev` | 20000 | 2231 | 150 | 14.8× |
| `queens` | 80 | 1942 | 141 | 13.8× |
| `zebra` | 120 | 1541 | 678 | 2.3× |
| `tak` | 100 | 1058 | 78 | 13.6× |
| `deriv` | 30000 | 714 | 84 | 8.5× |
| `crypt` | 300 | 945 | 56 | 16.9× |
| `bigint` | 12 | 2156 | 2143 | 1.0× |

- `nrev` meets the ≥ 3× speedup target at 14.8× (150 ms) and `crypt` reaches 16.9× (56 ms); both match the pre-ADR-0032 `0.5.6` baseline measured in the same environment (`nrev` 155 ms, `crypt` 56 ms; the shift from the earlier `0.5.5` report predates ADR 0032, and its split between `0.5.6` code changes and OS/compiler updates has not been isolated). Against that same-environment `0.5.6` baseline, ADR 0032 cuts translated `deriv` from 116 ms to 84 ms (-27.6%; 8.5×), `tak` from 105 ms to 78 ms (-25.7%; 13.6×), `queens` from 188 ms to 141 ms (-25.0%; 13.8×), and `zebra` from 744 ms to 678 ms (-8.9%; 2.3×).
- `bigint` is ~1.0× by design because both sides spend nearly all time in the same `libmosa` arbitrary-precision arithmetic routines.
- Every benchmark is also tested for correctness and interpreter/`mosac` agreement via `tests/pl/bench_*.pl`.

### How to run

```sh
for run in nrev:20000 queens:80 zebra:120 tak:100 deriv:30000 crypt:300 bigint:12; do
  LANG=C build/mosatest --bench bench/${run%%:*}.pl --count ${run#*:} --work tests/tmp/bench --report docs/bench.json
done
```

## Comparison with SWI-Prolog

- **Environment:** Apple M1 Max, macOS 27.3 (arm64), Apple clang version 21.0.0 (clang-2100.5.3.3)
- **Versions:** `mosa 0.5.6` (with ADR 0032) / `SWI-Prolog version 11.0.3 for arm64-darwin` (`swipl -q -O`)
- **Protocol:** Warmup 1 + median of 5 full-process runs (wall-clock ms). SWI-Prolog was run with its optimization flag (`-O`). `mosac` timings measure the pre-built Release binary and exclude compilation time.

| Program | N | `mosac` (ms) | `swipl -O` (ms) | `mosa` (ms) | `swipl -O` / `mosac` |
| --- | ---: | ---: | ---: | ---: | ---: |
| `nrev` | 20000 | 152 | 142 | 2202 | 0.9× |
| `queens` | 80 | 141 | 132 | 1912 | 0.9× |
| `zebra` | 120 | 672 | 233 | 1542 | 0.3× |
| `tak` | 100 | 78 | 73 | 1060 | 0.9× |
| `deriv` | 30000 | 86 | 88 | 713 | 1.0× |
| `crypt` | 300 | 58 | 88 | 949 | 1.5× |
| `bigint` | 12 | 2161 | 74 | 2134 | 0.0× |
| `nrev` (startup + `check`) | 1 | 4 | 22 | 4 | 5.4× |

- **Reading the numbers:** Pre-built `mosac` binaries start in 4 ms (5.4× faster than `swipl -O` on `nrev` with `N=1`), beat `swipl -O` on cryptarithmetic (`crypt`: 58 ms vs. 88 ms, 1.5×), match or edge past `swipl -O` on symbolic differentiation (`deriv`: 86 ms vs. 88 ms, 1.0×), and stay within ~10% on `tak` (78 ms vs. 73 ms, 0.9×), `queens` (141 ms vs. 132 ms, 0.9×), and `nrev` (152 ms vs. 142 ms, 0.9×).
- On unification-heavy backtracking (`zebra`), ADR 0032 lowers `mosac` time to 672 ms (down from 744 ms on the same-environment `0.5.6` baseline), while WAM-based `swipl -O` remains ~3× faster (`0.3×`, 233 ms).
- On `bigint`, SWI-Prolog uses GMP whereas Mosa uses a zero-dependency C++ arbitrary-precision implementation in `libmosa`, which explains the 74 ms vs. 2161 ms gap.

### Reproduce

```sh
./tools/bench_compare.sh
```

## First-argument hash dispatch scaling (`mosac`, v0.5.2)

Measured with `tests/mosac/dispatch_scale_test.cmake`: a static 2,000-fact predicate (`f(k0, 0)` through `f(k1999, 1999)`) called 300,000 times for the first key (`k0`) and 300,000 times for the last key (`k1999`), timed internally via `statistics(walltime, _)` on Apple M1 Max (Release).

| Version | Dispatch mechanism | First key `k0` (ms) | Last key `k1999` (ms) | Ratio (`k1999` / `k0`) |
| --- | --- | ---: | ---: | ---: |
| `v0.5.1` | Linear `if` chain | 97 | 682 | 7.0× |
| `v0.5.2` | Open-addressing hash table | 152 | 143 | 0.9× |

- Replacing the linear `if` chain with an open-addressing first-argument hash table eliminates the 7.0× positional penalty between `k0` and `k1999` (`0.9×`, O(1) lookup).

### Reproduce

```sh
ctest --preset macos-clang -R '^mosac_dispatch_scale$' -V
```

## Memory in long-running loops

Measured on Apple M1 Max (Release, default 4 GiB heap limit) at `N`, `10N`, and `100N` iterations to verify GC stability. In all runs, heap capacity remained at 8 MiB and RSS plateaued rather than growing with `N`.

| Loop | N | Interpreter max RSS (MiB) at N / 10N / 100N | Translated max RSS (MiB) at N / 10N / 100N |
| --- | ---: | --- | --- |
| `count` | 1,000,000 | 11.9 / 11.9 / 11.9 | 12.4 / 12.4 / 12.4 |
| `build` | 10,000 | 12.3 / 12.4 / 12.4 | 12.5 / 12.5 / 12.6 |
| `fail` | 10,000 | 4.5 / 11.4 / 11.9 | 6.3 / 11.9 / 12.5 |
| `findall` | 50,000 | 14.2 / 15.5 / 16.8 | 12.9 / 12.9 / 13.0 |
| `assert` | 100,000 | 15.1 / 16.8 / 18.2 | 12.5 / 13.1 / 13.1 |
| `catch` | 100,000 | 14.3 / 17.3 / 17.3 | 12.2 / 12.7 / 12.7 |
| `codes` | 100,000 | 14.4 / 17.5 / 18.5 | 12.0 / 12.6 / 12.6 |
| `copy` | 100,000 | 17.4 / 17.3 / 17.5 | 12.8 / 12.8 / 12.8 |
| `repeat` | 10,000 | 3.0 / 3.1 / 3.1 | 3.5 / 3.5 / 3.5 |

(Loops that create unbounded new atoms grow the non-collected atom table, and loops that retain a choice point per iteration grow with live choice points.)

## Feature overhead summaries

- **Debugger (`mosa`)**: With the debugger off, interpreter time is within +1.9% (`nrev`) and +0.7% (`queens`) of pre-debugger builds. With `debug/0` and an unused spy point (leap mode), overhead is +2.5% (`nrev_debug`) and +2.4% (`queens_debug`).
- **Arbitrary-precision integers**: At introduction (compared with 64-bit-only `v0.1.4`), `nrev` was +0.9% (interpreter) / 0.0% (translated), and `queens` was +3.1% (interpreter) / +8.1% (translated).
- **Slim choice points & discriminating-argument dispatch (`mosa` / `mosac`, ADR 0032)**: Splitting cold/non-trivial choice-point fields into `EntryAux` (shrinking `Entry` from 320 B to 160 B with `aux == nullptr` on `Pick::Native` and clause scans), fast-pathing `push_frame` / `backtrack` / `redo_native` / GC root visits, and indexing `mosac` dispatch and `always_pushes_choice` on the first non-meta-wrapped discriminating argument `key_arg` (enabling zero-allocation immediate failure on `[]` and self-tail loops in `mem/2`, `right_of/3`, and `next_to/3`) cut translated `deriv` from 116 ms to 84 ms (-27.6%; 1.0× vs. `swipl -O`), `tak` from 105 ms to 78 ms (-25.7%), `queens` from 188 ms to 141 ms (-25.0%), and `zebra` from 744 ms to 678 ms (-8.9%) against the pre-ADR-0032 `0.5.6` baseline on the same machine, while keeping `nrev` (155 ms → 150 ms) and `crypt` (56 ms → 56 ms) intact and improving interpreter `deriv` to 714 ms.
- **WAM-style argument registers, O(1) unit resolution, and bounded self-tail loops (`mosac`, Phase B / ADR 0031)**: Storing `UnitState*` directly with flat unit-slot lookup and reusing `Impl::native_regs` across `NativeProc` activations, passing up to 16 native-to-native arguments via registers (`kRegFrame` with lazy spill on choice/IR/cleanup/yield, while keeping always-choice predicates on the heap-frame path to avoid double copies), and looping deterministic self-tail calls up to `kTailLoopBudget = 64` iterations reduced translated `nrev` from 135 ms to 113 ms (-16.3%; speedup 16.8× → 20.6×, and `mosac` vs. `swipl -O` 114 ms vs. 146 ms, 1.3×) and lifted `crypt` to 45 ms (21.3×; `swipl -O` 45 ms vs. 89 ms, 2.0×) while keeping `queens` (155 ms, 12.7×), `tak` (103 ms, 10.6×), and `deriv` (110 ms, 6.8×) on par with or faster than pre-Phase B builds.
- **Interpreter O(1) built-in dispatch & stack-allocated leaf goal arguments (`mosa`, Phase A)**: Replacing the linear ~30-function built-in dispatch chain with a pre-interned atom-indexed table plus direct hot built-in handlers, and removing `std::vector` heap allocation in `embody_leaf` for `arity <= 16`, reduced interpreter time on `nrev` from 3107 ms to 2257 ms (-27.4%), `crypt` from 1205 ms to 938 ms (-22.2%), `tak` from 1367 ms to 1072 ms (-21.6%), `deriv` from 909 ms to 736 ms (-19.0%), `queens` from 2382 ms to 1940 ms (-18.6%), and `zebra` from 1831 ms to 1604 ms (-12.4%).
- **Inline 61-bit arithmetic & basic built-ins (`mosac`, ADR 0009 amendment)**: Zero-allocation small-integer fast paths with constant folding and inlined `true/0`, `=/2`, and unary type tests cut translated `crypt` from 321 ms to 44 ms (7.3× faster), `tak` from 302 ms to 101 ms (3.0×), and `queens` from 442 ms to 159 ms (2.8×).
- **Indexing and clause storage** (ADR 0015, 0018): First-argument indexing and open-addressing predicate lookup reduced 40,000-predicate `consult` from 1.41 s to 0.04 s, 100,000 calls beside 40,000 predicates from 5,544 ms to 53 ms, and RSS from 209 MB to 55 MB.

## CI regression check

The macOS CI job runs all 7 benchmarks using the counts in [bench.json](bench.json) and compares the speedup ratios (which cancel out runner speed differences). A ratio drop of ≥ 20% emits a GitHub Actions warning without failing the build.

## Programs

| File | Description |
| --- | --- |
| `bench/nrev.pl` | Naive reverse of a 30-element list (496 logical inferences per iteration). |
| `bench/queens.pl` | All 92 solutions of the 8-queens puzzle. |
| `bench/zebra.pl` | Five-houses puzzle via unification and backtracking. |
| `bench/tak.pl` | Takeuchi function `tak(17, 11, 6)` (16,701 calls; integer arithmetic and deterministic cuts). |
| `bench/deriv.pl` | Warren's symbolic differentiation of four expressions per iteration. |
| `bench/crypt.pl` | Cryptarithmetic multiplication puzzle `OEE × EE = OOEE`. |
| `bench/bigint.pl` | Arbitrary-precision arithmetic: `7^7^7` (2.3M bits) + `msb`, and `1000!` + decimal conversion. |
