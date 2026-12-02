English | [日本語](bench.ja.md)

# Benchmarks

`mosatest --bench` measures wall-clock execution time for both the `mosa` interpreter and the Release executable built by `mosac` (median of 5 full-process runs each) and reports the speedup ratio (`interpreter / translated`).

## Main results

Measured on Apple M1 Max (macOS, Apple Clang 21.0, Release). The same baseline numbers are stored in [bench.json](bench.json) (auto-generated; do not edit by hand).

| Program | N | Interpreter (ms) | Translated (ms) | Speedup |
| --- | ---: | ---: | ---: | ---: |
| `nrev` | 20000 | 3407 | 128 | 26.6× |
| `queens` | 80 | 2756 | 442 | 6.2× |
| `zebra` | 120 | 1954 | 782 | 2.5× |
| `tak` | 100 | 1380 | 302 | 4.6× |
| `deriv` | 30000 | 928 | 127 | 7.3× |
| `crypt` | 300 | 1216 | 321 | 3.8× |
| `bigint` | 12 | 2150 | 2115 | 1.0× |

- `nrev` meets the ≥ 3× speedup target at 26.6×.
- `bigint` is ~1.0× by design because both sides spend nearly all time in the same `libmosa` arbitrary-precision arithmetic routines.
- Every benchmark is also tested for correctness and interpreter/`mosac` agreement via `tests/pl/bench_*.pl`.

### How to run

```sh
for run in nrev:20000 queens:80 zebra:120 tak:100 deriv:30000 crypt:300 bigint:12; do
  LANG=C build/mosatest --bench bench/${run%%:*}.pl --count ${run#*:} --work tests/tmp/bench --report docs/bench.json
done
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
- **Arbitrary-precision integers**: Compared with 64-bit-only `v0.1.4`, `nrev` is +0.9% (interpreter) / 0.0% (translated), and `queens` is +3.1% (interpreter) / +8.1% (translated).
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
