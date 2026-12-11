# 2026-12-10 Phase A・Phase B レビュー指摘修正 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 2026-12-10 の Phase A・Phase B 合同レビュー（Important 1 件 `AB-I01`・Minor 7 件 `AB-m01`〜`AB-m07`）の全 8 件を、対応するブランチ（`main` および `phase-b-native-registers`）でテスト付きで修正し、`phase-b-native-registers` を `main` へ安全に統合・検証する。

**Architecture:**
- **Wave 1（`main`、Phase A 修正）**: `AB-m02`（`embody_alloc_test.cpp` の大域 `operator new`/`delete` 全オーバーロード置換と動的キャリブレーション）、`AB-m03`（`valid_builtin_specs()` の `consteval` 不変条件強化）、`AB-m04`（事前 intern 済みアトムの高アリティ境界テスト追加＋直結 `builtin_*` 6 箇所の到達不能分岐除去）を 1 指摘 1 コミットで反映する。
- **Wave 2（`phase-b-native-registers` ワークツリー `.worktrees/phase-b-native-registers`、Phase B 修正）**: `AB-I01`（`tl_len_3` の自己末尾ループ契約修正と非トレース・トレース双方の回帰テスト補強）、`AB-m05`（`prepare_native_unit` の `native_unit_ptrs.reserve` 例外安全化）、`AB-m06`（`docs/open-items.md` への埋め込み `DebugConsole` 既知制限追記）、`AB-m07`（`ADR 0031 Decision 4` コメント同期＋未追跡 HTML 削除）を 1 指摘 1 コミットで反映する。
- **Wave 3（統合マージ・横断仕上げ）**: `main` へ `phase-b-native-registers` をマージし、`AB-m01`（`CHANGELOG.md` / `CHANGELOG.ja.md` の `Unreleased` へ Phase A 項目追記）、レビュー文書 `docs/review-2026-12-10-phase-a-b.{md,ja.md}` の Status 同期、`docs/STATUS.md` 更新、および Release・`MOSA_GC_STRESS=1`・`mosatest --diff`・`mosatest --manual`・ASan/UBSan の最終検証ゲートを通す。

**Tech Stack:** C++20 標準ライブラリ、CMake 3.25+、Ninja、`tests/cpp/harness.hpp`（`mosa_test::check`）、`ctest --preset macos-clang`、`mosatest`（`--diff`・`--manual`）、Clang ASan/UBSan。

**Spec:** [docs/review-2026-12-10-phase-a-b.md](../../review-2026-12-10-phase-a-b.md)（日本語訳: [docs/review-2026-12-10-phase-a-b.ja.md](../../review-2026-12-10-phase-a-b.ja.md)）、[AGENTS.md](../../../AGENTS.md)、[docs/SPEC.md](../../SPEC.md) 第 6 節・第 8 節、`.worktrees/phase-b-native-registers/docs/adr/0031-native-registers-and-tail-loop.md`（ADR 0031）。

## Global Constraints

- 依存は C++20 標準ライブラリと CMake 3.25 以上のみ（新規外部依存禁止）。`-Wall -Wextra -Wpedantic -Werror`（MSVC `/W4 /WX`）で警告ゼロを厳守する。
- 生の `new`/`delete`（大域置換テスト `tests/cpp/embody_alloc_test.cpp` を除く）、`reinterpret_cast`、C 配列、マクロ（`UINT16_MAX` ではなく `std::numeric_limits<std::uint16_t>::max()` を使用）、コンパイラ拡張は禁止。
- 1 関数 60 行以内、1 ファイル 800 行以内を厳守する（特に `tests/cpp/native_tail_test.cpp` は現在 756 行のため増分を最小限に抑える）。
- コードコメント・コミットメッセージは日本語（1 論理単位 1 コミット、1 行）。公開文書（`CHANGELOG.{md,ja.md}`、`docs/review-2026-12-10-phase-a-b.{md,ja.md}`）は英語正本＋`.ja.md` を同一コミットで更新する。`docs/STATUS.md`（15 行以内・各行 100 字前後）と `docs/open-items.md`（各行 100 字前後）は英語のみ。
- 既存テストを弱めない・スキップしない。Cell 表現・IR・公開 API（`include/mosa/mosa.hpp`）は変更しない。
- `git push` はプロジェクトオーナーから明示的に指示されない限り実行しない。

## Review Focus

1. **Release ビルドのヒープ確保除去（heap elision）によるキャリブレーション誤計測（`AB-m02`）**: Clang `-O2`/`-O3` が未使用の一時 `std::vector<mosa::Cell>` の確保を最適化で消し `expected_news == 0` となる恐れがある。`volatile` 読み取りでエスケープを強制し `expected_news >= 1` を明示検証する（Task 1）。
2. **`nothrow`・配列 `operator new[]`/`delete[]` の ASan ペア整合と `g_live` 収支（`AB-m02`）**: 置換漏れによる `alloc-dealloc-mismatch` や `g_live` アンダーフローを防ぐため、10 個の全標準オーバーロードを単一ヘルパへ集約し、全経路の確保・解放収支を単体検証して ASan で通す（Task 1、Task 8）。
3. **継続ゴール付き自己末尾ループの「偽成功」見逃し（`AB-I01`）**: 継続が真になるクエリ `(tl_len([a, b], [], N), N == [x, x]).` だけでは `rt::set_reg_cont` 欠落で継続が捨てられた場合も誤って `Success` になる。継続が偽になるクエリ `(tl_len([a, b], [], N), N == [x]).` が `StopKind::Failure` になることを必ず併記して検証する（Task 4）。
4. **事前 intern 済みアトムでの 32 ビットシフト UB 境界（`arity >= 32`）（`AB-m04`）**: `name < table.rows.size()` を通過した後の右辺ガード `arity >= kBuiltinArityCap` を `arity = 16, 31, 32, kMaxFunctorArity, max()` で Release と UBSan の両方で実行し、`1u << arity` の UB が出ないことを実証する（Task 3、Task 8）。
5. **ファイル 800 行・関数 60 行上限とマージ時 `docs/STATUS.md` 競合（`AGENTS.md`）**: `tests/cpp/native_tail_test.cpp`（756 行）と `tests/cpp/builtin_dispatch_test.cpp`（`check_non_builtins_and_neck` 46 行）が上限に近いため新規検証は独立関数へ分け、`main` と `phase-b-native-registers` で異なる `docs/STATUS.md` 行 7–8 はマージ時に 15 行以内で統合する（Task 3、Task 4、Task 8）。

---

## Wave 1: Phase A 修正（`main` ブランチ）

作業ディレクトリ: `/Users/hiro/Projetct/GitHub/mosa-prolog`（ブランチ `main`、起点 `88fef6ce`）

### Task 1 (`AB-m02`): `embody_alloc_test.cpp` の大域 `operator new`/`delete` 全置換と MSVC `/MTd` キャリブレーション

**Files:**
- Modify: `tests/cpp/embody_alloc_test.cpp:18-40`, `142-175`, `321-329`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Consumes: `mosa::embody_leaf`, `mosa::Cell`, `mosa_test::check`
- Produces: `tests/cpp/embody_alloc_test.cpp` 内の計数ヘルパ `alloc_counted(std::size_t) noexcept` / `free_counted(void*) noexcept`、標準置換可能 `operator new`/`new[]`/`delete`/`delete[]` 全 10 オーバーロード、キャリブレーション関数 `measure_vector_allocs(std::size_t arity)`、および検証関数 `check_allocator_overloads()`

- [ ] **Step 1: `docs/STATUS.md` の `In progress` を更新し、全オーバーロード置換と `check_allocator_overloads` を実装する**
  - `docs/STATUS.md` の `In progress:` を `Phase A/B review fixes: AB-m02 (embody_alloc_test).` に更新する。
  - `tests/cpp/embody_alloc_test.cpp` の無名名前空間に以下を追加する：
    - `void* alloc_counted(std::size_t size) noexcept`: `++g_news;` のあと `std::malloc(size == 0 ? 1 : size)` を呼び、非 `nullptr` のときのみ `++g_live;` して返す。
    - `void free_counted(void* block) noexcept`: `block == nullptr` なら即 return、そうでなければ `--g_live; std::free(block);`。
  - 大域 `operator new`/`delete` 10 オーバーロードを定義し、すべて `alloc_counted` / `free_counted` に委譲する：
    ```cpp
    void* operator new(std::size_t size);  // nullptr なら throw std::bad_alloc{}
    void* operator new(std::size_t size, const std::nothrow_t&) noexcept;
    void* operator new[](std::size_t size);  // nullptr なら throw std::bad_alloc{}
    void* operator new[](std::size_t size, const std::nothrow_t&) noexcept;
    void operator delete(void* block) noexcept;
    void operator delete(void* block, std::size_t) noexcept;
    void operator delete(void* block, const std::nothrow_t&) noexcept;
    void operator delete[](void* block) noexcept;
    void operator delete[](void* block, std::size_t) noexcept;
    void operator delete[](void* block, const std::nothrow_t&) noexcept;
    ```
  - Review Focus 2 の検証として `check_allocator_overloads()` を追加し、以下の 3 ペアそれぞれで `g_news` が 1 増え、解放後に `g_live` が元へ戻ることを `mosa_test::check` で確かめ、`main()` の先頭から呼ぶ：
    ```cpp
    ::operator new(16, std::nothrow)     / ::operator delete(p, std::nothrow)
    ::operator new[](32)                 / ::operator delete[](q, 32)
    ::operator new[](32, std::nothrow)   / ::operator delete[](r, std::nothrow)
    ```

- [ ] **Step 2: `check_fallback_above_16_and_order()` の固定値 `news == 1` を動的キャリブレーションへ置き換える（Review Focus 1）**
  - ヘルパ `std::size_t measure_vector_allocs(std::size_t arity)` を無名名前空間に追加する：
    ```cpp
    std::size_t measure_vector_allocs(std::size_t arity) {
      const std::size_t before = g_news;
      std::vector<mosa::Cell> probe(arity);
      // Release ビルドのヒープ確保除去を防ぐため、先頭要素を volatile 経由で観測する。
      const volatile std::uint64_t touched = probe.empty() ? 0 : probe[0].raw();
      (void)touched;
      return g_news - before;
    }
    ```
  - `check_fallback_above_16_and_order()` のループ内で `const std::size_t expected_news = measure_vector_allocs(arity);` を `embody_leaf` 計測の前に取得し、161 行目の `mosa_test::check(news == 1, ...)` を以下へ変更する：
    ```cpp
    mosa_test::check(expected_news >= 1 && news == expected_news,
                     label + ": expected " + std::to_string(expected_news) +
                         " fallback allocations, got " + std::to_string(news));
    ```

- [ ] **Step 3: Release ビルドおよび単体テストを実行する**
  - Run: `cmake --build --preset macos-clang --target embody_alloc_test && ctest --preset macos-clang -R "^embody_alloc_test$" --output-on-failure`
  - Expected: 警告ゼロでビルド成功、`embody_alloc_test` PASS（1/1）。関数行数 <= 60・ファイル行数 <= 800 を確認する。

- [ ] **Step 4: コミットする**
  - `git add tests/cpp/embody_alloc_test.cpp docs/STATUS.md`
  - `git commit -m "[保守] AB-m02: embody_alloc_test の大域 new/delete を全オーバーロード置換し vector 確保回数を動的較正（embody_alloc_test 通過）"`

---

### Task 2 (`AB-m03`): `consteval valid_builtin_specs()` の 3 不変条件強化

**Files:**
- Modify: `src/machine/builtin_dispatch.cpp:445-459`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Consumes: `kBuiltinHandlers`, `kBuiltinSpecs`, `kBuiltinArityCap`, `HandlerId::kNone`（すべて `src/machine/builtin_dispatch.cpp` 内無名名前空間）
- Produces: `consteval bool is_control_spec(std::string_view name, std::uint16_t arity)` および強化された `consteval bool valid_builtin_specs()`（`static_assert(valid_builtin_specs())` でコンパイル時強制）

- [ ] **Step 1: `docs/STATUS.md` を更新し、`valid_builtin_specs()` に 3 不変条件を追加する**
  - `docs/STATUS.md` の `In progress:` を `Phase A/B review fixes: AB-m03 (consteval valid_builtin_specs).` に更新する。
  - `src/machine/builtin_dispatch.cpp` の無名名前空間に以下を追加し、`valid_builtin_specs()` を更新する：
    1. `consteval bool is_control_spec(std::string_view name, std::uint16_t arity)`: `(name == "catch" && arity == 3) || (name == "throw" && arity == 1) || (name == "," && arity == 2) || (name == ";" && arity == 2) || (name == "->" && arity == 2) || (name == "*->" && arity == 2)`。
    2. ハンドラ配列の非 null 検査: `kBuiltinHandlers[0] != nullptr` なら `false`、`s = 1 .. kBuiltinHandlers.size() - 1` で `kBuiltinHandlers[s] == nullptr` なら `false`。
    3. `kNone` の厳密限定: `std::array<bool, kBuiltinHandlers.size()> used{};` と `std::size_t control_count = 0;` を持ち、各 `spec` について `is_control_spec(spec.name, spec.arity)` が真なら `spec.handler == kNone && spec.is_proc` を要求して `++control_count`、偽なら `spec.handler != kNone` を要求する。`used[static_cast<std::size_t>(spec.handler)] = true;` を記録する。
    4. 孤立スロット禁止および制御構文件数一致: `control_count != 6` なら `false`、`s = 1 .. used.size() - 1` で `!used[s]` なら `false`。

- [ ] **Step 2: ビルドとテストで検証する**
  - Run: `cmake --build --preset macos-clang --target builtin_dispatch_test && ctest --preset macos-clang -R "^builtin_dispatch_test$" --output-on-failure`
  - Expected: `static_assert(valid_builtin_specs())` が警告ゼロでコンパイル通過、`builtin_dispatch_test` PASS。`valid_builtin_specs()` が 60 行以内であることを確認する。

- [ ] **Step 3: コミットする**
  - `git add src/machine/builtin_dispatch.cpp docs/STATUS.md`
  - `git commit -m "[保守] AB-m03: valid_builtin_specs に非nullハンドラ・kNone限定・孤立スロット禁止の consteval 検査を追加（builtin_dispatch_test 通過）"`

---

### Task 3 (`AB-m04`): 事前 intern 済み高アリティ境界テスト追加と直結ハンドラ 6 箇所の到達不能分岐除去

**Files:**
- Modify: `tests/cpp/builtin_dispatch_test.cpp:1-20`, `242-252`
- Modify: `src/builtins/case.cpp:37-41`
- Modify: `src/builtins/char_width.cpp:32-36`
- Modify: `src/builtins/format_float.cpp:122-126`
- Modify: `src/builtins/term_text.cpp:119-123`
- Modify: `src/builtins/write_capture.cpp:129-133`
- Modify: `src/module/qualify.cpp:104-106`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Consumes: `mosa::kMaxFunctorArity`（`include/mosa/cell.hpp`）、`mosa::is_builtin_procedure`, `mosa::run_builtin`, `mosa::neck_static`、`src/machine/builtin_api.hpp:5-6` の契約（直結 `builtin_*` は `builtin_dispatch.cpp` の事前 intern 済み表からのみ呼び出す）
- Produces: `tests/cpp/builtin_dispatch_test.cpp` の `check_preinterned_high_arity()`、および 6 つの直結 `builtin_*` ハンドラの統一実装

- [ ] **Step 1: `docs/STATUS.md` を更新し、`builtin_dispatch_test.cpp` に高アリティ境界テストを追加する（Review Focus 4・5）**
  - `docs/STATUS.md` の `In progress:` を `Phase A/B review fixes: AB-m04 (high-arity boundary & dead arity guards).` に更新する。
  - `tests/cpp/builtin_dispatch_test.cpp` に `#include "mosa/cell.hpp"` と `#include <limits>` を追加する。
  - `check_non_builtins_and_neck`（現在 46 行）を 60 行以内に保つため、別関数 `void check_preinterned_high_arity()` を無名名前空間に追加し `main()` から呼ぶ：
    - `const auto call_id = impl.atoms.intern("call");` と `mosa_test::check(call_id < impl.builtins.rows.size(), "call pre-interned in builtins.rows");`
    - `const std::array<std::uint16_t, 8> arities{0, 9, 15, 16, 31, 32, mosa::kMaxFunctorArity, std::numeric_limits<std::uint16_t>::max()};`
    - 各 `arity` について `!mosa::is_builtin_procedure(impl, call_id, arity)`、`!mosa::neck_static(impl, call_id, arity)`、および `Goal{name = call_id, arity = arity}` に対する `!mosa::run_builtin(impl, goal)` を `mosa_test::check` で検証する。

- [ ] **Step 2: 6 つの直結 `builtin_*` ハンドラから到達不能な `if (goal.arity != N) return false;` を削除する**
  - 以下 6 箇所の到達不能なアリティ分岐を除去し、他の 55 個の直結ハンドラおよび `src/machine/builtin_api.hpp:5-6` の契約と揃える：
    1. `src/builtins/case.cpp:38`（`builtin_upcase_atom`）
    2. `src/builtins/char_width.cpp:33`（`builtin_char_width`）
    3. `src/builtins/format_float.cpp:123`（`builtin_format_float`）
    4. `src/builtins/term_text.cpp:120`（`builtin_term_to_atom`）
    5. `src/builtins/write_capture.cpp:130`（`builtin_with_output_to`）
    6. `src/module/qualify.cpp:105`（`builtin_qualify`）

- [ ] **Step 3: ビルドおよび Wave 1 全体の CTest を実行する**
  - Run: `cmake --build --preset macos-clang && ctest --preset macos-clang`
  - Expected: 警告ゼロでビルド成功、全 CTest PASS（`builtin_dispatch_test`・`embody_alloc_test`・`lib_strings`・`japanese`・`modules`・`format` 含む）。

- [ ] **Step 4: コミットする**
  - `git add tests/cpp/builtin_dispatch_test.cpp src/builtins/case.cpp src/builtins/char_width.cpp src/builtins/format_float.cpp src/builtins/term_text.cpp src/builtins/write_capture.cpp src/module/qualify.cpp docs/STATUS.md`
  - `git commit -m "[保守] AB-m04: 事前intern済み高アリティ境界テストを追加し直結ハンドラ6箇所の到達不能アリティ分岐を除去（ctest 全通過）"`

---

## Wave 2: Phase B 修正（`phase-b-native-registers` ワークツリー）

作業ディレクトリ: `/Users/hiro/Projetct/GitHub/mosa-prolog/.worktrees/phase-b-native-registers`（ブランチ `phase-b-native-registers`、起点 `eb1425fc`）

### Task 4 (`AB-I01`, Important): `tl_len_3` の自己末尾ループ契約修正と非トレース・トレース回帰テスト補強

**Files:**
- Modify: `.worktrees/phase-b-native-registers/tests/cpp/native_tail_test.cpp:630-679`
- Modify: `.worktrees/phase-b-native-registers/docs/STATUS.md`

**Interfaces:**
- Consumes: `rt::kTailLoopBudget`, `rt::kRegFrame`, `rt::frame_cont`, `rt::set_reg_arg`, `rt::set_reg_cont`, `rt::can_tail_loop`, `rt::call_goal`, `rt::proceed`（`include/mosa/runtime.hpp`）
- Produces: 生成ラッパ契約（`src/codegen/emit.cpp:167-178`）に準拠した `tl_len_3` と、非トレース継続付きループ（成功・失敗両方）およびトレース脱出を検証する `check_tail_loop_yields_to_debugger_boxes`

- [ ] **Step 1: `STATUS.md` を更新し、先に赤い回帰アサーションを `check_tail_loop_yields_to_debugger_boxes` へ追加する（TDD・Review Focus 3）**
  - `.worktrees/phase-b-native-registers/docs/STATUS.md` の `In progress:` を `Phase A/B review fixes: AB-I01 (tl_len_3 tail-loop contract).` に更新する。
  - `tests/cpp/native_tail_test.cpp:671` のトレース実行の前に、非トレース実行（`DebugConsole` は接続済みだが `debug_on == false`）の 2 クエリを追加する。なお `MOSA_GC_STRESS=1` 下でも自己末尾ループ経路を確実に検証できるよう、同ファイル 89–102 行目と同じイディオムで `const auto saved_trigger = impl.gc_trigger; impl.gc_trigger = impl.gc_threshold;` してから非トレース 2 クエリを実行し、トレース実行前に `impl.gc_trigger = saved_trigger;` へ戻す：
    1. `g_dbg_tail_entries = 0;` → `machine->query("(tl_len([a, b], [], N), N == [x, x]).")` が `StopKind::Success` かつ `format_answer == "N = [x,x]"` かつ `g_dbg_tail_entries == 1` であること（実際に自己末尾ループが回った直接証拠）。
    2. `g_dbg_tail_entries = 0;` → `machine->query("(tl_len([a, b], [], N), N == [x]).")` が `StopKind::Failure` かつ `g_dbg_tail_entries == 1` であること（`rt::set_reg_cont` により継続 `N == [x]` が捨てられずに実行された直接証拠）。
  - 続けて `impl.gc_trigger = saved_trigger; ports.clear(); g_dbg_tail_entries = 0;` とし、既存のトレース実行 `"(trace, tl_len([a, b], [], N), N == [x, x])."`（`g_dbg_tail_entries == 3` および Call/Exit ボックス出力確認）を残す。

- [ ] **Step 2: ビルドしてテストが赤（失敗）になることを確認する**
  - Run（ワークツリー内）: `cmake --build --preset macos-clang --target native_tail_test && ctest --preset macos-clang -R "^native_tail_test$" --output-on-failure`
  - Expected: FAIL（現状の `tl_len_3` は `r.tail_budget == 0` のため非トレース時でも `g_dbg_tail_entries == 3 != 1` となり失敗する）。

- [ ] **Step 3: `tl_len_3` を生成コードの自己末尾ループ契約（`emit.cpp:167-178`）へ揃える**
  - `tests/cpp/native_tail_test.cpp:630-651` の `tl_len_3` を以下のとおり修正する：
    - 入口で `r.tail_budget = rt::kTailLoopBudget;` を設定する。
    - 再帰枝で `rt::can_tail_loop` の前に `const std::uint64_t cont = rt::frame_cont(r, frame);` を退避する。
    - `rt::can_tail_loop(m, r, &tl_len_3, 0)` が真のとき、`rt::set_reg_arg(r, 0..2, args[0..2])` に加えて `rt::set_reg_cont(r, cont);` と `r.tail_loop = false;` を行い、`frame = rt::kRegFrame; continue;` とする。
    - 偽のときは `return rt::call_goal(m, r, 0, args, cont, r.cut);` とする。
  - **制約確認（Review Focus 5）**: `native_tail_test.cpp` 全体が 800 行以内、`tl_len_3` および `check_tail_loop_yields_to_debugger_boxes` がともに 60 行以内であることを確認する。

- [ ] **Step 4: ビルドして緑（通過）および `MOSA_GC_STRESS=1` を確認する**
  - Run（ワークツリー内）:
    - `cmake --build --preset macos-clang --target native_tail_test && ctest --preset macos-clang -R "^native_tail_test$" --output-on-failure`
    - `MOSA_GC_STRESS=1 ctest --preset macos-clang -R "^native_tail_test$" --output-on-failure`
  - Expected: 通常実行・`MOSA_GC_STRESS=1` の双方で PASS。

- [ ] **Step 5: コミットする**
  - `git add tests/cpp/native_tail_test.cpp docs/STATUS.md`
  - `git commit -m "[保守] AB-I01: tl_len_3 に tail_budget と set_reg_cont を設定し非トレース継続付きループとトレース脱出を検証（native_tail_test・GCストレス通過）"`

---

### Task 5 (`AB-m05`): `prepare_native_unit` の `native_unit_ptrs.reserve` 例外安全化

**Files:**
- Modify: `.worktrees/phase-b-native-registers/src/machine/native.cpp:391-403`
- Modify: `.worktrees/phase-b-native-registers/docs/STATUS.md`

**Interfaces:**
- Consumes: `Impl::native_units`（`std::deque<rt::UnitState>`）、`Impl::native_unit_ptrs`（`std::vector<const rt::UnitState*>`）
- Produces: 強い例外安全（`native_units.size() == native_unit_ptrs.size()` の不変条件維持）を備えた `prepare_native_unit(Impl& machine, const rt::NativeUnit& unit)`

- [ ] **Step 1: `STATUS.md` を更新し、`prepare_native_unit` に `reserve(slot + 1)` を追加する**
  - `.worktrees/phase-b-native-registers/docs/STATUS.md` の `In progress:` を `Phase A/B review fixes: AB-m05 (prepare_native_unit reserve).` に更新する。
  - `src/machine/native.cpp:400` の `machine.native_units.push_back(std::move(state));` の直前に以下を追加する：
    ```cpp
    // native_units と native_unit_ptrs の push_back 間で bad_alloc が起きても両者の添字がずれないよう先に容量を確保する。
    machine.native_unit_ptrs.reserve(slot + 1);
    ```

- [ ] **Step 2: ビルドとテストで検証する**
  - Run（ワークツリー内）: `cmake --build --preset macos-clang --target native_reg_test native_tail_test && ctest --preset macos-clang -R "^native_(reg|tail)_test$" --output-on-failure`
  - Expected: 警告ゼロでビルド成功、2/2 PASS（`slot >= 1023` の大量登録を含む）。

- [ ] **Step 3: コミットする**
  - `git add src/machine/native.cpp docs/STATUS.md`
  - `git commit -m "[保守] AB-m05: prepare_native_unit で native_unit_ptrs を事前 reserve し bad_alloc 時の添字不整合を防止（native_reg/tail_test 通過）"`

---

### Task 6 (`AB-m06`): 埋め込み `DebugConsole` 下の展開済み `Lib:G` 境界 `DebugBox` 既知制限を `docs/open-items.md` に記録

**Files:**
- Modify: `.worktrees/phase-b-native-registers/docs/open-items.md:77-79`
- Modify: `.worktrees/phase-b-native-registers/docs/STATUS.md`

**Interfaces:**
- Consumes: `src/codegen/emit_walk.cpp:178-181`, `src/machine/debug_box.cpp:208`, `docs/adr/0028-debugger-box.md`
- Produces: `docs/open-items.md` の `### I/O, REPL, modules, and debugger` → `**Debugger**` 記載の更新（英語のみ・各行 100 字前後）

- [ ] **Step 1: `docs/open-items.md` を更新する**
  - `.worktrees/phase-b-native-registers/docs/STATUS.md` の `In progress:` を `Phase A/B review fixes: AB-m06 (open-items debugger note).` に更新する。
  - `.worktrees/phase-b-native-registers/docs/open-items.md:77-78` の `**Debugger**` 項目へ、以下を 100 字前後の折り返しで追記する：
    - 埋め込み呼び出し元や C++ テストが `DebugConsole` を接続した構成では、翻訳済み非ライブラリ述語内の展開済み `Lib:G` 呼び出し（起動時読込済みライブラリ）は `Lib` 文脈の直接 `GoalRef` になるため ADR 0028 の境界 `DebugBox` を開かないこと。
    - 公開 CLI `mosac build`（`--interactive` を含む）は `DebugConsole` を接続しないため影響せず、将来 `--interactive` へ接続する際は `NativeCall` にライブラリ横断修飾フラグを保持して `':'(Lib, G)` 枠を積む方針であること。

- [ ] **Step 2: コミットする**
  - `git add docs/open-items.md docs/STATUS.md`
  - `git commit -m "[保守] AB-m06: DebugConsole 接続時の翻訳済み展開 Lib:G の境界箱スキップを open-items.md に記録（文書のみ）"`

---

### Task 7 (`AB-m07`): `ADR 0031 Decision 4` コメント同期と未追跡 HTML 削除

**Files:**
- Modify: `.worktrees/phase-b-native-registers/tests/cpp/native_reg_test.cpp:1-3`, `623`
- Modify: `.worktrees/phase-b-native-registers/tests/cpp/codegen_test.cpp:579`
- Delete (untracked): `.worktrees/phase-b-native-registers/docs/review-2026-12-10.html`
- Modify: `.worktrees/phase-b-native-registers/docs/STATUS.md`

**Interfaces:**
- Consumes: `.worktrees/phase-b-native-registers/docs/adr/0031-native-registers-and-tail-loop.md`（Decision 1–3）
- Produces: ADR 0031 の実際の番号体系に一致したテストコメントとクリーンなワークツリー

- [ ] **Step 1: 3 箇所のコメントを更新し、未追跡 `.html` を削除する**
  - `.worktrees/phase-b-native-registers/docs/STATUS.md` の `In progress:` を `Phase A/B review fixes: AB-m07 (ADR 0031 comment sync).` に更新する。
  - `tests/cpp/native_reg_test.cpp`:
    - 1–3 行目: `Decisions 1–4` → `Decisions 1–3` に直し、本文を ADR 0031 の 3 項目（`Decision 1: deque 移行と O(1) UnitState* 解決・overflow フォールバック`、`Decision 2: 16 引数レジスタ渡し・Spill 境界`、`Decision 3: GC ルート・巻き戻し解除・kTailLoopBudget = 64 有界自己末尾再帰ループ・中断・上限停止`）へ揃える。
    - 623 行目: `(ADR 0031 Decision 4)` → `(ADR 0031 Decision 3)`。
  - `tests/cpp/codegen_test.cpp`:
    - 579 行目: `（ADR 0031 Decision 4）` → `（ADR 0031 Decision 3）`。
  - `.worktrees/phase-b-native-registers/docs/review-2026-12-10.html` を削除し、`git status --short` に未追跡 HTML が残らないことを確認する。

- [ ] **Step 2: Wave 2 ワークツリーでビルドと全 CTest を確認しコミットする**
  - Run（ワークツリー内）: `cmake --build --preset macos-clang && ctest --preset macos-clang`
  - Expected: 全テスト PASS（`native_reg_test`・`native_tail_test`・`codegen_test` 含む）。
  - `git add tests/cpp/native_reg_test.cpp tests/cpp/codegen_test.cpp docs/STATUS.md`
  - `git commit -m "[保守] AB-m07: テストコメントの ADR 0031 番号を Decisions 1-3 へ同期し未追跡 HTML を削除（ctest 全通過）"`

---

## Wave 3: Phase B の `main` 統合・`AB-m01`・最終検証ゲート

作業ディレクトリ: `/Users/hiro/Projetct/GitHub/mosa-prolog`（ブランチ `main`）

### Task 8 (`AB-m01` + マージ + 記録同期 + 最終検証): `phase-b-native-registers` 統合、`CHANGELOG` 日英追記、レビュー状態・`STATUS.md` 更新

**Files:**
- Merge: `phase-b-native-registers` → `main`（`docs/STATUS.md` の行 7–8 のみ統合解決）
- Modify: `CHANGELOG.md:8-15`
- Modify: `CHANGELOG.ja.md:9-16`
- Modify: `docs/review-2026-12-10-phase-a-b.md`（全 8 項目の Status を `done` に更新し追跡）
- Modify: `docs/review-2026-12-10-phase-a-b.ja.md`（同上の日本語訳を同期し追跡）
- Modify: `docs/STATUS.md`（15 行以内・各行 100 字前後）

**Interfaces:**
- Consumes: `docs/bench.md:99` / `docs/bench.ja.md:101` の Phase A 実測値（`nrev` 3107 ms → 2257 ms, -27.4%; `crypt` -22.2%; `tak` -21.6%; `deriv` -19.0%; `queens` -18.6%; `zebra` -12.4%）
- Produces: Phase A・Phase B 統合済みの `main`、`Unreleased` が日英で網羅された `CHANGELOG.{md,ja.md}`、全件 `done` のレビュー記録、および最終検証済みの `docs/STATUS.md`

- [ ] **Step 1: `main` に `phase-b-native-registers` をマージする（Review Focus 5）**
  - Run: `git merge --no-ff phase-b-native-registers`
  - `docs/STATUS.md` の行 7–8 が競合した場合は、`In progress:` を `Phase A/B review fixes: AB-m01 (CHANGELOG & final gates).`、`Last done:` を Phase A + Phase B 統合完了の内容へ整え（15 行以内・各行 100 字前後）、ソースコード側に競合がないことを確認してマージコミットを完了する（コミットメッセージ例: `[保守] Phase B（ADR 0031 ネイティブ引数レジスタ・自己末尾ループ）とレビュー修正を main へ統合`）。

- [ ] **Step 2: `CHANGELOG.md` / `CHANGELOG.ja.md` の `Unreleased` に Phase A 項目を日英同時追記する（`AB-m01`）**
  - `CHANGELOG.md` の `## Unreleased` → `### Changed` に Phase A の bullet を追加する：
    - O(1) pre-interned `BuiltinTable` dispatch for `run_builtin` and `is_builtin_procedure`, 61 direct `builtin_*` handlers eliminating inner string comparisons, and stack-allocated 16-argument staging in `embody_leaf`; interpreter `nrev` improved from 3107 ms to 2257 ms (-27.4%), with -12.4% to -22.2% reductions across `crypt`, `tak`, `deriv`, `queens`, and `zebra`.
  - `CHANGELOG.ja.md` の `## 未リリース` → `### 変更` に同じ内容・同じ実測値の日本語訳を同時追記する。

- [ ] **Step 3: レビュー記録 `docs/review-2026-12-10-phase-a-b.{md,ja.md}` と `docs/STATUS.md` を更新する**
  - `docs/review-2026-12-10-phase-a-b.md` と `.ja.md` の Summary table および各節の `Status` を、対応コミットハッシュ付きの `done (<hash>)` に更新する。
  - `docs/STATUS.md` を 15 行以内・各行 100 字前後で更新する（`In progress: none.`、`Last done:` に Phase A/B 統合および 2026-12-10 レビュー全 8 件完了を記録、`Next:` に `open-items.md` のオーナー確認事項または次リリース判断を記載）。

- [ ] **Step 4: 最終検証ゲートをすべて実行する（Review Focus 1–5）**
  1. Release ビルド + 全 CTest:
     `cmake --build --preset macos-clang && ctest --preset macos-clang`
     Expected: 全件 PASS（0 failures）。
  2. GC ストレス（重要ネイティブ・確保テスト）:
     `MOSA_GC_STRESS=1 ctest --preset macos-clang -R "^(native_reg_test|native_tail_test|embody_alloc_test|builtin_dispatch_test)$" --output-on-failure`
     Expected: 4/4 PASS。
  3. マニュアル検証:
     `./build/mosatest --manual docs/manual --all-tables`
     Expected: `0 failed`。
  4. インタプリタ／`mosac` 差分一致テスト:
     `ctest --preset macos-clang -L diff --output-on-failure`
     Expected: `100.0%` 一致（`7,416/7,416` 相当、0 diffs）。
  5. Debug + ASan/UBSan 検証（`embody_alloc_test`・`builtin_dispatch_test`・`native_tail_test`・`native_reg_test`、Review Focus 2・4）:
     `cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" && cmake --build build-asan --target embody_alloc_test builtin_dispatch_test native_tail_test native_reg_test && ctest --test-dir build-asan -R "^(embody_alloc_test|builtin_dispatch_test|native_tail_test|native_reg_test)$" --output-on-failure`
     Expected: 4/4 PASS、ASan/UBSan エラー 0 件。
  6. 静的制約確認（Review Focus 5）:
     変更した全 `.cpp` ファイルが 800 行以内、変更関数が 60 行以内、`docs/STATUS.md` が 15 行以内であることを確認する。

- [ ] **Step 5: `AB-m01` と状態同期をコミットする**
  - `git add CHANGELOG.md CHANGELOG.ja.md docs/review-2026-12-10-phase-a-b.md docs/review-2026-12-10-phase-a-b.ja.md docs/superpowers/plans/2026-12-10-phase-a-b-review-fixes.md docs/STATUS.md`
  - `git commit -m "[保守] AB-m01: CHANGELOG 日英へ Phase A 最適化を追記し 2026-12-10 レビュー全 8 件の完了と STATUS を同期（ctest・diff・manual・ASan 通過）"`

---

## 指摘 ID とタスクの対応表

| ID | Phase | Severity | 対応タスク | 対象ブランチ |
| --- | --- | --- | --- | --- |
| AB-I01 | Phase B | Important | Task 4 | `phase-b-native-registers` |
| AB-m01 | Cross | Minor | Task 8 | `main`（統合後） |
| AB-m02 | Phase A | Minor | Task 1 | `main` |
| AB-m03 | Phase A | Minor | Task 2 | `main` |
| AB-m04 | Phase A | Minor | Task 3 | `main` |
| AB-m05 | Phase B | Minor | Task 5 | `phase-b-native-registers` |
| AB-m06 | Phase B | Minor | Task 6 | `phase-b-native-registers` |
| AB-m07 | Phase B | Minor | Task 7 | `phase-b-native-registers` |
