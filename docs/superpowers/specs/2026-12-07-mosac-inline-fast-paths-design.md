# `mosac` 算術 61bit 小整数ファストパスと基本組み込み述語インライン化 設計

日付: 2026-12-07
状態: 承認済み（2026-12-07、`ADR 0009` 改訂および実装・検証完了）

## 目的と背景

現在 `mosac` のコード生成器（`src/codegen/emit_body.cpp`）には、数値再帰・探索・記号処理のホットパスで次の 2 つのオーバーヘッドがある。

1. **算術式ごとのヒープ確保**: `emit_arith` は `X1 is X - 1` や `X > 0` のような単純な小整数式でも、毎回 `emit_build` でヒープ上に複合項（`-(X, 1)` など）を構築してから `rt::arith_is` / `rt::arith_compare` を呼び出している。
2. **基本組み込み述語のゴール枠確保とトランポリン経由**: `=/2` や `integer/1` などの単項型検査（`deriv.pl` 等で頻出）も `rt::call_goal` を通じて毎回ヒープにゴール枠を確保し、`run_loop` のトランポリン歩みを消費している。

これらを **ゼロアロケーションのインライン C++ ファストパス** に置き換え、エッジケース（浮動小数、`IntBox` / `Big`、61bit オーバーフロー、ゼロ除算、未束縛・型エラー）のみ既存の `rt::arith_is` / `rt::arith_compare` へフォールバックさせることで、ISO 適合性とインタプリタ完全一致を保ったまま `tak`・`queens`・`crypt`・`deriv` 等を高速化する。

## 非目標とアンチ目標

- **非目標**:
  - 浮動小数・`IntBox`・`Big` 演算やビット演算・初等関数の生成 C++ インライン展開。
  - 生成 C++ からの直接の Prolog 例外（`instantiation_error`、`zero_divisor` 等）送出（エラー生成と文脈付与はすべて既存の `libmosa` フォールバックに委ねる）。
- **アンチ目標（技術的に動いても不可とするもの）**:
  - 符号付き 64bit 整数オーバーフロー等の未定義動作（UB）、または GCC/Clang 固有の `__int128` への依存（MSVC 互換性を壊す）。
  - ファストパス実行時に式木用の `emit_build`（`rt::alloc`）が走ること。
  - カット直後の `=/2`・算術・型検査が `setup_call_cleanup/3` の保留された後始末ゴールより先に走り、後始末が見る束縛や実行順序が変わること（`ADR 0016` 違反）。
  - `mosatest --diff` でインタプリタと `mosac` の結果に 1 件でも差分が出ること、または `-Wall -Wextra -Wpedantic`（MSVC `/W4`）+ `MOSA_WERROR=1` で警告が出ること。

## 制約

- `AGENTS.md` の全規則に従う：C++20 標準ライブラリのみ、1 関数 60 行以内、1 ファイル 800 行以内、生 `new`/`delete`・`reinterpret_cast`・C 配列・マクロ禁止。
- `src/codegen/emit_body.cpp` を膨らませず、インライン生成ロジックは新規ファイル `src/codegen/emit_inline.cpp` に分離する。
- コードコメントとコミットメッセージは日本語、文書は英語正本＋`*.ja.md` 同時更新（`STATUS.md` と `open-items.md` は英語のみ）。

---

## 詳細設計

### 1. `include/mosa/runtime.hpp` の 61bit 小整数 `constexpr` 補助

`runtime.hpp`（生成コードが唯一 include するヘッダ）の `mosa::rt` 名前空間に、61bit 即値整数（`Tag::Int`）の範囲判定と四則・商・剰余の `constexpr` 補助を追加する。`src/codegen/emit.cpp` の `codegen::is_small_int` も `rt::is_small_int` に統一する。

```cpp
inline constexpr std::int64_t kSmallMin = -(std::int64_t{1} << 60);
inline constexpr std::int64_t kSmallMax = (std::int64_t{1} << 60) - 1;

[[nodiscard]] constexpr bool is_small_int(std::int64_t value) {
  return value >= kSmallMin && value <= kSmallMax;
}

[[nodiscard]] constexpr bool small_neg(std::int64_t a, std::int64_t& out) {
  out = -a;  // |a| <= 2^60 のため int64_t では溢れない。-kSmallMin == 2^60 のみ false
  return is_small_int(out);
}

[[nodiscard]] constexpr bool small_add(std::int64_t a, std::int64_t b, std::int64_t& out) {
  out = a + b;  // |a + b| <= 2^61 < 2^63 - 1 のため UB なし
  return is_small_int(out);
}

[[nodiscard]] constexpr bool small_sub(std::int64_t a, std::int64_t b, std::int64_t& out) {
  out = a - b;  // |a - b| <= 2^61 < 2^63 - 1 のため UB なし
  return is_small_int(out);
}

[[nodiscard]] constexpr bool small_mul(std::int64_t a, std::int64_t b, std::int64_t& out) {
  const std::uint64_t ua =
      a < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(a) : static_cast<std::uint64_t>(a);
  const std::uint64_t ub =
      b < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(b) : static_cast<std::uint64_t>(b);
  if ((ua | ub) < (std::uint64_t{1} << 30)) {
    out = a * b;  // |a * b| < 2^60 のため符号付き乗算でも溢れない
    return true;
  }
  if (ua == 0 || ub == 0) {
    out = 0;
    return true;
  }
  const bool neg = (a < 0) != (b < 0);
  const std::uint64_t limit = neg ? (std::uint64_t{1} << 60) : ((std::uint64_t{1} << 60) - 1);
  if (ua > limit / ub) return false;
  const std::uint64_t prod = ua * ub;
  out = neg ? static_cast<std::int64_t>(std::uint64_t{0} - prod) : static_cast<std::int64_t>(prod);
  return true;
}

[[nodiscard]] constexpr bool small_quot(std::int64_t a, std::int64_t b, std::int64_t& out) {
  if (b == 0) return false;
  out = a / b;  // C++20 の 0 方向丸め（ISO // と一致）。kSmallMin / -1 == 2^60 は is_small_int で false
  return is_small_int(out);
}

[[nodiscard]] constexpr bool small_mod(std::int64_t a, std::int64_t b, std::int64_t& out) {
  if (b == 0) return false;
  std::int64_t r = a % b;
  if (r != 0 && ((r < 0) != (b < 0))) r += b;  // ISO 床剰余（結果は常に 61bit 範囲内）
  out = r;
  return true;
}

[[nodiscard]] constexpr bool small_rem(std::int64_t a, std::int64_t b, std::int64_t& out) {
  if (b == 0) return false;
  out = a % b;  // C++20 剰余（ISO rem と一致、結果は常に 61bit 範囲内）
  return true;
}
```

- `Tag::Int` セルに対する `rt::small_value(cell)`（`static_cast<std::int64_t>(cell.raw()) >> 3`）は数学的に必ず `[kSmallMin, kSmallMax]` に収まるため、上記すべての関数の入力前提（`|a|, |b| <= 2^60`、`a != INT64_MIN`）が保証される。
- `small_mul` は `|a|, |b| < 2^30` の通常ケースをビット OR 1 回で除算なしに通過し、それ以外も `std::uint64_t` のみで 61bit 全範囲を過不足なく判定する。

### 2. 算術式の 61bit ファストパス生成（`src/codegen/emit_inline.cpp`）

- **対象式（`can_fast_arith`）**:
  - 葉：`IrTag::Int`（`rt::is_small_int(term.integer)` が真）または `IrTag::Var`。
  - 演算子：単項 `+`, `-`、および二項 `+`, `-`, `*`, `//`, `mod`, `rem`。
  - 深さ・節点数上限：病的に深い式（`tests/stack/deep_builtins.pl` 等、`ADR 0011`）で翻訳器のスタックや生成 C++ が膨らまないよう、深さ `<= 32` かつ節点数 `<= 64` の式のみファストパス対象とする。上限を超える式や `Float` / `Big` / 61bit 外 `Int` 定数・他の関数子を含む式は、不要な分岐を出さず最初から従来のフォールバック文のみを出す。
- **インライン評価とゼロアロケーション**:
  - `is/2` は右辺 `goal.args[1]` が `can_fast_arith` を満たすとき、算術比較 6 種（`=:=`, `=\=`, `<`, `=<`, `>`, `>=`）は両辺 `goal.args[0]`, `goal.args[1]` がともに `can_fast_arith` を満たすときファストパスを出す。
  - 変数を含まず 61bit 範囲内で確定する純定数式は `eval_const_arith` でコンパイル時に畳み込み、到達不能な `else` フォールバック分岐と不要な `r.atoms[...]` 参照を省略する（偽の定数比較は MSVC `/W4` の C4127・C4702 を避けるため非 `const` 局所変数経由で失敗判定する）。
  - 小整数定数の葉は `int_literal(term.integer)` をそのまま返し、変数の葉は `const Cell c = rt::deref(vN); if (c.tag() == Tag::Int) val = rt::small_value(c); else ok = false;` を出す。
  - 部分式は左から右へ `if (ok)` で短絡評価する。途中で非 `Tag::Int`（未束縛、`Float`、`IntBox`、`Big`、複合項、アトム）・61bit オーバーフロー・ゼロ除算のいずれかが起きた時点で `ok = false` となり、`else` 枝へ移る。
  - **ヒープ確保の隔離**: 式木の `emit_build` は `else`（フォールバック）枝の中にだけ置く。
  - **`is/2` の完了とフォールバック**:
    - `if (ok)` 枝：`const std::string left = emit_build(emit, goal.args[0]);`（左辺が変数や小整数なら確保 0 語）と `rt::small_int(val)` を `rt::unify(m, left, rt::small_int(val))` で単一化し、偽なら `return rt::fail(m);`。
    - `else` 枝：`left` と `right` を `emit_build` し、`if (!rt::arith_is(m, r.atoms[...], left, right)) return;` を呼ぶ。
    - 排他的な 2 枝で `emit.slots` の消費数がずれないよう、`emit_head.cpp` の `match_compound` と同様に `if (ok)` 枝の前後で `emit.slots` を保存・復元し、`else` 枝の `emit_build` で正規回数消費する。
  - **算術比較 6 種の完了とフォールバック**:
    - `if (ok)` 枝：`Compare` に応じて C++ の比較演算子（`!(lhs <op> rhs)`）で判定し、成り立たなければ `return rt::fail(m);`。
    - `else` 枝：両辺を `emit_build` し、`if (!rt::arith_compare(m, rt::Compare::<Op>, r.atoms[...], left, right)) return;` を呼ぶ。

### 3. 基本組み込み述語 10 種のインライン化（`src/codegen/emit_inline.cpp`）

`run_builtin`（`src/machine/engine.cpp`）がどのモジュール文脈でも常に利用者述語より優先し、かつ例外を一切投げない以下の ISO 組み込みを、`rt::call_goal` を通さず現在の状態関数内に直接出力する。

- `true/0`: 何もしない（`emit_walk.cpp` の `flatten_into` が `IrTag::True` を既に除去しているが、`IrTag::True` および `is_name(machine, goal, "true", 0)` でも no-op として扱う）。
- `=/2`: `left = emit_build(emit, goal.args[0])`, `right = emit_build(emit, goal.args[1])` に対し `if (!rt::unify(m, left, right)) return rt::fail(m);` を出す（`rt::unify` は未束縛変数どうしの束縛方向まで `do_unify` と一致している）。
- 単項型判定 8 種（`const Cell t = rt::deref(arg);` の後、条件が偽なら `return rt::fail(m);`）：
  - `var/1`: `rt::unbound(t)`
  - `nonvar/1`: `!rt::unbound(t)`
  - `atom/1`: `t.tag() == Tag::Atom`
  - `integer/1`: `mosa::is_integer_tag(t.tag())`
  - `float/1`: `t.tag() == Tag::Float`
  - `number/1`: `mosa::is_integer_tag(t.tag()) || t.tag() == Tag::Float`
  - `atomic/1`: `t.tag() == Tag::Atom || mosa::is_integer_tag(t.tag()) || t.tag() == Tag::Float`
  - `compound/1`: `t.tag() == Tag::Str || t.tag() == Tag::Lis`

### 4. `setup_call_cleanup/3`（`ADR 0016`）と `runs_inline`・`live_of`・到達不能継続枠の整合

- `emit_state.hpp` の `arith_goal` を、同じ状態関数内で直進するインラインゴール全体の判定 `inline_goal(const Impl& machine, const IrTerm& goal)`（算術 7 種 + `=/2` + 単項型判定 8 種 + `true/0`）に置き換える。
- **`emit_body.cpp` の `runs_inline`**:
  - `inline_goal(ctx.machine, goal) || is_name(ctx.machine, goal, "\\+", 1)` を返すように更新する。
  - これにより、`!` や `->` のコミットが `setup_call_cleanup/3` の選択点を切って `rt::cleanup_pending(m)` が真になったとき、後続の先頭が `=/2`（束縛変更）や型検査（後始末による束縛の観測）や算術であっても、必ず `yield_after_cut` が継続枠を作って次の `run_loop` 歩みへ譲る。
- **`emit_walk.cpp` の `fill_list`**:
  - `!arith_goal(...)` を `!inline_goal(...)` に更新する。インラインゴール自身の直後から始まる継続枠は作られないため、`X1 = 1, ..., Xn = n` のような長い直線列でも接尾ごとの `live` 記憶が $O(N^2)$ に膨らまない（カット直後の接尾は直前が `IrTag::Cut` のため従来どおり記憶される）。
- **インライン条件が `fail` / `throw` で直進終了する制御構文（`body_uses_cont`）**:
  - `=/2` などのインライン化により `catch((X = ok, throw(b(X))), ...)` や `((X = 1, fail) -> Z = 2 ; Z = 3)` のように条件部が呼び出し無しに `fail` / `throw` で終了するケースが生じるため、`emit_walk.cpp` に `body_uses_cont` を追加し、`emit_control.cpp`（`->`, `*->`, `\+`, `catch/3`）と `flatten_into` / `goal_parts` で到達不能な継続枠・後続ゴールを生成しないように統一する（`-Wunused-variable` を防止）。

---

## ADR 0009 改訂案（日英）

実装着手前に `docs/adr/0009-native-code.md` と `docs/adr/0009-native-code.ja.md` の末尾へ以下の改訂節（各項目 3 行以内）を追記する。

### English (`docs/adr/0009-native-code.md`)

```markdown
## Amendment (2026-12-07, inline fast paths)

Context: `mosac` allocated expression terms on the heap via `emit_build` before calling `rt::arith_is` or `rt::arith_compare` even for small-integer arithmetic like `X1 is X - 1`, and routed `=/2`, `true/0` and unary type tests through `rt::call_goal`, allocating a goal frame on every call.
Decision: For `is/2` and the six arithmetic comparisons over bounded trees of 61-bit small-integer literals, variables, unary `+`/`-` and binary `+`, `-`, `*`, `//`, `mod`, `rem`, `mosac` (`src/codegen/emit_inline.cpp`) emits a zero-allocation `Tag::Int` fast path using portable `constexpr` helpers in `runtime.hpp` (`rt::is_small_int`, `rt::small_*`) and builds terms for `rt::arith_is` / `rt::arith_compare` only in the fallback `else` branch; `true/0`, `=/2` (`rt::unify`) and the eight ISO unary type tests (`var/1`, `nonvar/1`, `atom/1`, `integer/1`, `float/1`, `number/1`, `atomic/1`, `compound/1`) run inline in the same state function and are included in `runs_inline` so `yield_after_cut` defers them when `rt::cleanup_pending` is true (ADR 0016).
Rejected: Emitting inline float, `IntBox` or `Big` arithmetic or raising Prolog errors directly in generated C++ (bloats generated code and duplicates ISO rounding/error rules), or using non-standard `__int128` for multiplication overflow checks (breaks MSVC portability).
Consequences: Small-integer recursion, unification and type checks run with zero heap allocation and no trampoline step while edge cases and error contexts stay identical to the interpreter through `libmosa` fallbacks; generated C++ remains UB-free and warning-free across Clang, GCC and MSVC.
```

### 日本語 (`docs/adr/0009-native-code.ja.md`)

```markdown
## 改訂（2026-12-07、インライン高速経路）

背景: `mosac` は `X1 is X - 1` のような小整数の算術でも毎回 `emit_build` でヒープに式木を組んでから `rt::arith_is` / `rt::arith_compare` を呼び、`=/2`、`true/0`、単項の型検査も `rt::call_goal` で毎回ゴール枠を確保していた。
決定: `is/2` と 6 種の算術比較のうち、61 ビット即値整数・変数・単項 `+`/`-`・二項 `+`, `-`, `*`, `//`, `mod`, `rem` から成る有界深さの式には、`src/codegen/emit_inline.cpp` が `runtime.hpp` の移植可能な `constexpr` 補助（`rt::is_small_int`、`rt::small_*`）で確保ゼロの `Tag::Int` 高速経路を出し、型不一致・61 ビットあふれ・ゼロ除算の `else` 枝だけで項を組んで `rt::arith_is` / `rt::arith_compare` へ戻す。`true/0`、`=/2`（`rt::unify`）、ISO の単項型検査 8 種（`var/1`、`nonvar/1`、`atom/1`、`integer/1`、`float/1`、`number/1`、`atomic/1`、`compound/1`）も同じ状態関数にインライン展開し、`rt::cleanup_pending` が真のカット直後は次の歩みへ譲るよう `runs_inline` に含める（ADR 0016）。
捨てた案: 浮動小数・`IntBox`・`Big` の演算や誤り送出まで生成 C++ に展開する案（生成コードが膨らみ ISO の丸め・誤り規則が二重化する）、および乗算あふれ判定に非標準の `__int128` を使う案（MSVC で壊れる）。
影響: 小整数再帰・単一化・型検査がヒープ確保とトランポリン歩み無しで動き、境界値や誤り文脈は `libmosa` へのフォールバックでインタプリタと完全一致を保つ。生成 C++ は Clang・GCC・MSVC で未定義動作ゼロ・警告ゼロを維持する。
```

---

## 変更ファイル一覧と実装・検証ステップ

### 変更・追加ファイル一覧

1. `docs/adr/0009-native-code.md`, `docs/adr/0009-native-code.ja.md`: 上記改訂節の追記
2. `include/mosa/runtime.hpp`: `rt::is_small_int` および `rt::small_*` `constexpr` 補助の追加
3. `src/codegen/emit_inline.cpp`（新規）: 算術 61bit ファストパス＋フォールバック生成（純定数式畳み込み含む）、`true/0`・`=/2`・単項型判定 8 種のインライン生成、`inline_goal` 判定
4. `src/codegen/emit_state.hpp`, `src/codegen/emit_body.cpp`, `src/codegen/emit_control.cpp`, `src/codegen/emit_walk.cpp`, `src/codegen/emit.cpp`: `emit_inline` / `inline_goal` / `body_uses_cont` の接続、`runs_inline`・`fill_list`・`is_small_int`・到達不能継続枠スキップの更新
5. `CMakeLists.txt`: `mosa_lib` に `src/codegen/emit_inline.cpp` を追加
6. `tests/cpp/codegen_test.cpp`, `tests/pl/native.pl`（ほか必要に応じて `tests/pl/`）: 生成 C++ のファストパス・インライン展開検査、61bit 境界値、負数 4 象限の `//` / `mod` / `rem`、エラー・浮動小数フォールバック、`setup_call_cleanup/3` カット直後の `=/2`・算術・型判定・到達不能継続枠テストの追加
7. `docs/bench.json`, `docs/bench.md`, `docs/bench.ja.md`, `README.md`, `README.ja.md`, `docs/agreement.md`, `docs/agreement.json`, `docs/STATUS.md`, `docs/open-items.md`: ベンチマーク実測値・差分一致・状態の更新

### 実装・検証ステップ

1. `docs/STATUS.md` の `In progress` を更新し、`ADR 0009`（日英）を改訂する。
2. `runtime.hpp` の `constexpr` 補助と `emit_inline.cpp`・`emit_body.cpp`・`emit_control.cpp`・`emit_walk.cpp`・`emit.cpp`・`CMakeLists.txt` を実装する（全関数 60 行以内・全ファイル 800 行以内を確認）。
3. `tests/cpp/codegen_test.cpp` と `tests/pl/native.pl` に単体・エッジケーステストを追加する：
   - 61bit 境界値：`-(1 << 60)`、`-(1 << 60) - 1`、`(1 << 60) - 1`、`-(-(1 << 60))`、`-(1 << 60) // -1`、乗算 30bit/61bit 境界のオーバーフロー → `IntBox` / `Big` フォールバック
   - 負数の `//`, `mod`, `rem`（正正・正負・負正・負負の 4 象限すべて）
   - ゼロ除算（`evaluation_error(zero_divisor)`）、未束縛変数（`instantiation_error`）、浮動小数混在（`1 + 0.5`, `1 =:= 1.0`）のフォールバック一致
   - `setup_call_cleanup/3` + カット（`!` および `->`）直後の `=/2`・算術・型判定
   - 生成 C++ に小整数ファストパス・純定数畳み込み・`rt::unify`・型判定・`cleanup_pending` 譲歩・到達不能継続枠スキップが出力されること
4. 全回帰テストを実行する：
   - `ctest --preset macos-clang` 全通過（ASan+UBSan ビルドおよび `MOSA_GC_STRESS=1` 含む）
   - `MOSA_WERROR=1` で `mosatest --diff tests/pl` および `mosatest --diff tests/conformance`（差分 0）
   - `mosatest --suite tests/conformance`（ISO 99.3% 維持）
5. `docs/bench.md` の全 7 本（`nrev`, `queens`, `zebra`, `tak`, `deriv`, `crypt`, `bigint`）および `tools/bench_compare.sh`（SWI-Prolog `-O` 比較）を計測して改善前後の数値を報告・記録し、`docs/STATUS.md`・`docs/open-items.md` を更新して論理単位ごとにコミットする。
