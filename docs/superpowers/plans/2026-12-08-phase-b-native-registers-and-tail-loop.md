# Phase B: `mosac` WAM 風固定引数レジスタ・O(1) 単位解決・有界自己末尾再帰ループ（ADR 0031） Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `mosac` 生成コードにおけるネイティブ述語間呼び出しの毎回のヒープゴール枠確保、`rt::regs` の線形単位走査、および自己末尾再帰の毎回の `run_loop` トランポリン往復を除去し、ISO 準拠性・GC 安全性・`setup_call_cleanup/3`・デバッガ・論理更新ビューを完全に保ったまま呼び出し・後戻り性能を大幅に引き上げる。

**Architecture:**
- `Impl::native_units` を要素番地が不変な `std::deque<rt::UnitState>` に変更したうえで、`Predicate`・`rt::NativeCall`・`Entry`・`Impl::native_next_unit` に `const rt::UnitState*` を保持し（`Ctrl::Native` 継続枠の語 1 上位 10 ビットにも単位スロットを詰め、1,023 単位以上は `native_proc_units` にフォールバック）、`call_native`・`resume_native`・`redo_native` から解決済みの `rt::Regs&` を `NativeProc` へ直接渡すことで `rt::regs(m, kUnit)` の線形走査と外側ラッパ関数を撤廃する。
- `Machine::Impl` に 16 個の固定引数レジスタ群（`native_args`, `native_arity`, `native_name`, `native_module`, `native_cont`, `native_cut`, `native_reg_active`）を設け、アタッチ済みネイティブ述語（`arity <= 16`、デバッガ非アクティブ、`pending_cleanups` 空）への `rt::call_goal` はヒープを確保せず `ip = rt::kRegFrame` で受け渡す。選択点作成（`rt::push_alternative`）・IR フォールバック節（`rt::interpret_clause`）・カット後始末（`settle_cleanups`）・指令退避（`park_exec`）の境界でのみ標準のヒープゴール枠へ 1 度だけ実体化（Spill）し、`visit_roots` は `native_reg_active` 時に `native_args[0..native_arity)` と `native_cont` をルート走査する。
- `!kTrace` の翻訳節が真の末尾位置で同一述語（`arity <= 16`）を呼ぶ場合、新引数と継続を局所に退避したうえで `rt::can_tail_loop`（`r.tail_budget > 0`・GC 閾値・`halt_now`/`abort_now`・`pending_cleanups`・デバッガ・未 `detach_native` を一括検査しメタデータと `cut` を更新）を通れば `goto` を使わず `kTailLoopBudget = 64` 周以内のループでディスパッチ先頭へ直行し、予算満了または条件不成立時は `rt::call_goal` で `run_loop` に譲る。

**Tech Stack:** C++20 標準ライブラリ、CMake 3.25+、テストは `tests/cpp/harness.hpp`（`mosa_test::check`）と `mosatest`（`tests/pl/`、`--suite`、`--diff`、`--manual`、`--bench`）および `tools/bench_compare.sh`。

**Spec:** `docs/adr/0031-native-registers-and-tail-loop.md`（ADR 0009・ADR 0010 の改訂）、`docs/adr/0009-native-code.md`、`docs/adr/0010-gc-heap-growth.md`、`docs/adr/0011-bounded-native-stack.md`、`docs/adr/0016-call-cleanup.md`、`docs/adr/0028-debugger-box.md`、`AGENTS.md`、`docs/SPEC.md` 第 6 節・第 8 節。

## Global Constraints

- **1 フェーズ 1 ブランチ**: 作業は専用ワークツリー `.worktrees/phase-b-native-registers`（ブランチ `phase-b-native-registers`）で行い、実装コードを書く前に Task 1 で ADR 0031（英語正本＋`.ja.md`、各節 3 行以内）をコミットする。
- 依存は C++20 標準ライブラリと CMake 3.25 以上のみ（外部依存禁止）。`-Wall -Wextra -Wpedantic -Werror`（MSVC `/W4 /WX`）および生成コードの `MOSA_WERROR=1` で警告ゼロを厳守する。
- 生の `new`/`delete`、`reinterpret_cast`、C 配列、マクロ、コンパイラ拡張、生成コードの `goto`（ADR 0009）は禁止。1 関数 60 行以内、1 ファイル 800 行以内とする（519 行の `tests/cpp/native_test.cpp` は膨らませず新規単体テストを `tests/cpp/native_reg_test.cpp` に分け、606 行の `tests/cpp/codegen_test.cpp` も 700 行以下に収める）。
- コードコメントとコミットメッセージは日本語（なぜこの順序・方法かを説明する）。ドキュメントは英語正本＋`*.ja.md` 同時更新、`docs/STATUS.md`（15 行以内・各行 100 字前後）と `docs/open-items.md` は英語のみ。`docs/bench.json`・`docs/conformance*.json`・`docs/agreement.{md,json}` はツール生成出力のみとし手編集しない。
- 既存テストを一切弱めない。一時ファイルは `tests/tmp/` 配下のみに作る。`tests/pl/` を変更するタスクでは `ctest --preset macos-clang -L diff` を通して `docs/agreement.md`・`docs/agreement.json` を同じコミットに含める。
- 各タスク開始時に `docs/STATUS.md` の `In progress` を更新し、各タスク終了時にビルドとテストを通して `STATUS.md` を更新のうえ 1 論理単位 1 行の日本語コミットメッセージでコミットする。

## Review Focus

1. **Spill 境界でのメタデータ整合・ヒープ水位順序・二重実体化防止（自己末尾ループ 2 周目以降の非決定分岐を含む）**：ヒープ枠や `redo_native`／`resume_native` から自己末尾ループに入って `frame == rt::kRegFrame` に遷移した 2 周目以降（例: `app([1|X], [2], [1, 2, 3])` で 1 周目は決定節、2 周目は未束縛 `X` で `push_alternative` に達する形）でも、`native_name`・`native_arity`・`native_module`・`native_cont` が必ず現在の呼び出しを指し、`entry.heap_mark` を取る前に 1 度だけヒープゴール枠へ実体化して先頭節（`interpret_clause` を含む）にもそのヒープ `frame` を渡し、開いた選択点下の再 `consult`（`detach_native`、H-05）でも残りの節が節順に返る（Task 3・Task 4 `native_reg_test.cpp`、`tests/pl/native.pl`）。
2. **カット直後の `setup_call_cleanup/3` 後始末（`pending_cleanups`）と `kRegFrame` の衝突防止**：節内の `!` が `CallCleanup` を切って `pending_cleanups` を積んだ直後に `rt::call_goal` や自己末尾再帰が続くとき、自己末尾ループは `can_tail_loop` で必ず `run_loop` へ譲り、`settle_cleanups` は `native_next` を落とす前に `native_reg_active` ならレジスタをヒープゴール枠へ Spill して `cont` に繋ぐことで、Cleanup ゴール内で別のネイティブ述語がレジスタを上書きしても元の呼び出し引数・継続が一切壊れない（Task 3・Task 4 `native_reg_test.cpp`、`tests/pl/native.pl`）。
3. **GC ルート走査範囲・`kRegFrame` 番兵除外・巻き戻し時の `native_reg_active` 不変条件**：`run_loop` の各ステップ境界で常に `machine.native_reg_active == (machine.ip == rt::kRegFrame)` が成り立ち、`visit_roots` は `native_reg_active` が真のときのみ `native_args[0..native_arity)`（`native_arity` 以上の古いスロットは辿らない）と `native_cont` を走査・書き換えし、`Marker::frame` は `kRegFrame` をヒープ枠として積まず、`step` 消費時・`drop_run`・`backtrack`・`propagate_throw`・`run_aborted`・`settle_cleanups` で確実に `native_reg_active = false` に戻す（Task 3 `native_reg_test.cpp`）。
4. **`arity = 16 / 17` 境界・import 経由呼び出し・デバッガ有効時・`kTrace` 有効時のフォールバック**：`arity = 0, 1, 16` のアタッチ済み同一モジュール呼び出しはゴール枠ヒープ確保 0 語で動き、`arity >= 17`・組み込み・未アタッチ／動的述語・別モジュールからの未修飾 import 呼び出し（`enter_user` 経由）・デバッガ有効時（`debug_on && debug.console`）はヒープゴール枠経路を取り、`kTrace == true`（`mosac build --debug`）では自己末尾ループを抑止して節ごとのトレース行を漏れなく出す（Task 3・Task 4 `native_reg_test.cpp`、`codegen_test.cpp`、`tests/pl/native.pl`）。
5. **実行時 `use_module(library(...))` による `native_units` 追加時の `UnitState*` 安定性と、自己末尾ループ中の動的変化（カット境界・`detach_native`・`abort`・`heap_limit`）**：`std::deque<rt::UnitState>` により実行中に新しい翻訳単位が追加されても既存の `UnitState*` が無効化されず、自己末尾ループの各周で `r.cut`（`native_cut`）を `stack.size()` に更新するため前周の選択点を次周の `!` が誤って切らず、ループ途中の再 `consult` による自己 `detach_native` や無限末尾再帰（`p :- p.` および `g(X) :- g(f(X)).`）での `--heap-max`・`abort_now` が `kTailLoopBudget`（64 周）以内に確実に効く（Task 2・Task 4 `native_reg_test.cpp`、`tests/pl/native.pl`）。

---

### Task 1: ADR 0031 の作成・登録と `ADR 0009`・`ADR 0010`・`SPEC` の同期（文書のみ）

**Files:**
- Create: `docs/adr/0031-native-registers-and-tail-loop.md`
- Create: `docs/adr/0031-native-registers-and-tail-loop.ja.md`
- Modify: `docs/adr/README.md`, `docs/adr/README.ja.md`
- Modify: `docs/adr/0009-native-code.md`, `docs/adr/0009-native-code.ja.md`
- Modify: `docs/adr/0010-gc-heap-growth.md`, `docs/adr/0010-gc-heap-growth.ja.md`
- Modify: `docs/SPEC.md`, `docs/SPEC.ja.md`
- Modify: `docs/STATUS.md`
- Track: `docs/superpowers/plans/2026-12-08-phase-b-native-registers-and-tail-loop.md`

**Interfaces:**
- Produces: 承認済み `ADR 0031`（日英、各基本 4 節を物理 3 行以内で記述）および `SPEC` 第 6 節の参照更新（後続 Tasks 2–5 の設計根拠）。

- [ ] **Step 1: `docs/adr/0031-native-registers-and-tail-loop.{md,ja.md}` を作成し、`docs/adr/README.{md,ja.md}` と `ADR 0009`・`ADR 0010` の Status 行を更新する**
  - `0031-native-registers-and-tail-loop.md`（および対訳 `.ja.md`）：`AGENTS.md` の規約に従い、`## Context`・`## Decision`・`## Rejected alternatives`・`## Consequences` の各節をそれぞれ **3 行以内** に収めて承認済み仕様（1: `UnitState*` 保持と `Regs` 直接渡しによる O(1) 単位解決、2: `arity <= 16` の固定引数レジスタ群と `kRegFrame` 番兵および `push_alternative`/`interpret_clause`/`settle_cleanups` でのヒープ枠 Spill、3: `native_reg_active` 時の `visit_roots` ルート走査と巻き戻し時の解除、4: `!kTrace` 時の `kTailLoopBudget = 64` 有界自己末尾再帰ループと `can_tail_loop` 検査）を漏れなく記述する。`Status: Approved (2026-12-08; amends ADR 0009 calling convention for native-to-native calls and ADR 0010 root set)` とする。
  - `docs/adr/README.md` と `docs/adr/README.ja.md` の末尾に `0031` の行を追加する。
  - `docs/adr/0009-native-code.{md,ja.md}` と `docs/adr/0010-gc-heap-growth.{md,ja.md}` の `Status:` 行に `Amended by ADR 0031 (2026-12-08)` / `ADR 0031 で改訂（2026-12-08）` を追記する（既存の 3 行以内の各節は崩さない）。

- [ ] **Step 2: `docs/SPEC.{md,ja.md}` 第 6 節と `docs/STATUS.md` を更新する**
  - `docs/SPEC.md` と `docs/SPEC.ja.md` の第 6 節 Runtime 表 `Execution model` 行の ADR 参照を `(ADR 0003, 0009, 0011, 0031)`、`Heap & GC` 行を `(ADR 0010, 0031)` に更新する。
  - `docs/STATUS.md` の `In progress` を `Phase B Task 2 (O(1) NativeUnit resolution & direct Regs passing)` に更新する（15 行以内・各行 100 字前後）。

- [ ] **Step 3: ADR 各節の行数制約・`STATUS.md` 行数・マニュアル検査を実行する**
  - Run:
    ```bash
    ./build/mosatest --manual docs/manual --all-tables
    wc -l docs/STATUS.md docs/adr/0031-native-registers-and-tail-loop.md docs/adr/0031-native-registers-and-tail-loop.ja.md
    ```
  - Expected: `0 failed`、`STATUS.md` が 15 行以下、`0031` 日英の各節（Context / Decision / Rejected alternatives / Consequences）がすべて 3 行以下。

- [ ] **Step 4: Commit**
  ```bash
  git add docs/superpowers/plans/2026-12-08-phase-b-native-registers-and-tail-loop.md \
    docs/adr/0031-native-registers-and-tail-loop.md docs/adr/0031-native-registers-and-tail-loop.ja.md \
    docs/adr/README.md docs/adr/README.ja.md \
    docs/adr/0009-native-code.md docs/adr/0009-native-code.ja.md \
    docs/adr/0010-gc-heap-growth.md docs/adr/0010-gc-heap-growth.ja.md \
    docs/SPEC.md docs/SPEC.ja.md docs/STATUS.md
  git commit -m "[保守] ADR 0031（ネイティブ引数レジスタ・O(1) 単位解決・有界自己末尾ループ）と実装計画を起草（文書だけ、manual 通過）"
  ```

---

### Task 2: O(1) `UnitState` 解決と `NativeProc` への `Regs` 直接渡し（Decision 1）

**Files:**
- Modify: `include/mosa/runtime.hpp`
- Modify: `src/machine/internal.hpp`
- Modify: `src/machine/frames.hpp`
- Modify: `src/machine/pred_table.hpp`
- Modify: `src/machine/native.cpp`
- Modify: `src/machine/native_redo.cpp`
- Modify: `src/machine/native_control.cpp`
- Modify: `src/machine/engine.cpp`
- Modify: `src/machine/gc_mark.cpp`
- Modify: `src/machine/choice.cpp`, `src/machine/catch.cpp`, `src/machine/load_directive.cpp`, `src/builtins/cleanup.cpp`
- Modify: `src/codegen/emit.cpp`, `src/codegen/emit_body.cpp`, `src/codegen/emit_dispatch.cpp`
- Modify: `tests/cpp/native_units.hpp`, `tests/cpp/native_units.cpp`, `tests/cpp/native_test.cpp`
- Create: `tests/cpp/native_reg_test.cpp`
- Modify: `tests/tests.cmake`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Modifies（`include/mosa/runtime.hpp`）:
  ```cpp
  struct Regs;
  using NativeProc = void (*)(Machine::Impl& machine, Regs& regs, std::uint64_t frame, std::uint32_t state);

  inline constexpr std::uint64_t kNativeCountMask = 0x1FFFFFU;  // Ctrl::Native 語 1 の変数個数欄（bits 32..52）
  inline constexpr unsigned kNativeUnitShift = 53;              // Ctrl::Native 語 1 の単位スロット欄（bits 53..62）
  inline constexpr std::uint32_t kNativeUnitUnknown = 0x3FFU;

  [[nodiscard]] std::uint64_t resume_frame(Machine::Impl& machine, const Regs& regs, NativeProc proc,
                                           std::uint32_t state, std::size_t cut, std::uint64_t cont,
                                           std::span<const Cell> vars);
  ```
- Modifies（`src/machine/internal.hpp`, `src/machine/frames.hpp`, `src/machine/pred_table.hpp`）:
  - `rt::NativeCall` に `const UnitState* unit = nullptr;`、`rt::UnitState` に `std::uint32_t slot = 0;` を追加する。
  - `Predicate` に `const rt::UnitState* native_unit = nullptr;`、`Entry` に `const rt::UnitState* native_unit = nullptr;` を追加する（`static_assert(std::is_nothrow_move_constructible_v<Predicate>)` を維持）。
  - `Machine::Impl::native_units` を `std::deque<rt::UnitState>` に変更し、`const rt::UnitState* native_next_unit = nullptr;` と 1,023 単位超フォールバック用の `std::unordered_map<rt::NativeProc, std::uint32_t> native_proc_units;` を追加する。
  - `void call_native(Impl& machine, rt::NativeProc proc, const rt::UnitState* unit, std::uint64_t frame);`
  - `[[nodiscard]] rt::Regs make_native_regs(Impl& machine, const rt::UnitState* unit, std::size_t cut);`
  - `[[nodiscard]] const rt::UnitState* frame_native_unit(const Impl& machine, std::uint64_t frame);`

- [ ] **Step 1: 失敗する単体テスト `tests/cpp/native_reg_test.cpp` を作成し、既存手書きユニットのシグネチャを更新する（Review Focus 5）**
  - `tests/tests.cmake` に `native_reg_test`（`target_include_directories(native_reg_test PRIVATE tests/cpp src)`、`target_link_libraries(native_reg_test PRIVATE mosa_lib)`、`ENVIRONMENT "MOSA_LIB=${CMAKE_SOURCE_DIR}/lib"`）を追加する。
  - `tests/cpp/native_reg_test.cpp` に以下の検査を書く：
    - `check_o1_unit_resolution_across_deque_growth`（Review Focus 5）：先に手書き単位 U0 を `install_unit` して `Predicate::native_unit` と `NativeCall::unit` の番地を控えたあと、別の 32 個の `NativeUnit` を後から連続 `install_unit` して `native_units`（`std::deque`）のブロック境界を越えて伸長させても、U0 の `Predicate::native_unit`・`NativeCall::unit` の番地が 1 ビットも変わらず、`call`・`resume_frame` 再開・`push_alternative` 再試行・`push_branch` 分岐再試行の全 4 経路で `r.unit` と `r.atoms` が常に正しい単位を指すこと。
    - `check_unit_slot_overflow_fallback`：1,030 個の空 `NativeUnit` を登録した後にアタッチした 1,031 個目の単位（`slot >= kNativeUnitUnknown`）でも、`resume_frame` からの再開と `push_branch` の再試行が `native_proc_units` フォールバック経由で正しい `r.unit` を解決すること。
  - `tests/cpp/native_units.hpp`, `tests/cpp/native_units.cpp`, `tests/cpp/native_test.cpp` の手書き `NativeProc` 9 関数を新シグネチャ `(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state)` に更新し、先頭の `rt::regs(m, ...)` 呼び出しを除去して `resume_frame(m, r, ...)` に揃える。

- [ ] **Step 2: ビルドして失敗（赤）を確認する**
  - Run: `cmake --build build --target native_reg_test`
  - Expected: `NativeProc`・`resume_frame`・`Predicate::native_unit` が未更新のためコンパイルエラーで FAIL する。

- [ ] **Step 3: O(1) `UnitState` 保持・`Regs` 直接渡し・生成コードからの外側ラッパ除去を実装する**
  - `src/machine/native.cpp`：
    - `prepare_native_unit` で `state.slot = static_cast<std::uint32_t>(slot);` を設定する。
    - `attach(Impl& machine, Predicate& predicate, rt::NativeProc proc, const rt::UnitState* unit)` で `predicate.native = proc; predicate.native_unit = unit; machine.native_proc_units[proc] = unit->slot;` を記録し、全 `unit.calls` の一致エントリに `call.proc = proc; call.unit = unit;` を設定する。`attach_unit` 後半の `calls` 初期化でも `call.unit = predicate == nullptr ? nullptr : predicate->native_unit;` を設定し、`detach_native` で `predicate.native_unit = nullptr;` と一致 `call.unit = nullptr;` と `native_proc_units.erase(old_proc)` を行う。
    - `call_goal` で `machine.native_next = callee.proc; machine.native_next_unit = callee.unit;` を設定する。`native_next = nullptr` にしている全箇所（`engine.cpp` の `step` / `drop_run`、`choice.cpp` の `backtrack`、`catch.cpp` の `propagate_throw`、`cleanup.cpp` の `run_aborted` / `settle_cleanups`、`load_directive.cpp`）で `native_next_unit = nullptr` も同時に落とす。
    - `enter_user`（`choice.cpp`）の `if (predicate->native != nullptr)` を `call_native(machine, predicate->native, predicate->native_unit, goal.at);` に更新する。
  - `src/machine/native_redo.cpp`・`src/machine/native_control.cpp`・`src/machine/gc_mark.cpp`：
    - `resume_frame` は `vars.size() > kNativeCountMask` なら `throw ResourceLimit("heap_limit");` とし、`const std::uint32_t slot = (regs.unit != nullptr && regs.unit->slot < kNativeUnitUnknown) ? regs.unit->slot : kNativeUnitUnknown;` を `words[1]` の `kNativeUnitShift`（bits 53..62）に詰める。`gc_mark.cpp` の `k_count_mask` を `rt::kNativeCountMask` に揃える。
    - `frame_native_unit(machine, frame)` は `words[1]` から `slot` を取り出し、`< kNativeUnitUnknown` なら `&machine.native_units[slot]`、番兵なら `words[4]` の `proc` を `native_proc_units` で引いて `&machine.native_units[it->second]` を返す。
    - `push_alternative` は `entry.native_unit = regs.unit;`、`push_branch` は `entry.native_unit = frame_native_unit(machine, frame);` を保存する。
    - `call_native`・`resume_native`・`redo_native` はすべて `rt::Regs regs = make_native_regs(machine, unit, cut);` をスタック上に組んで `proc(machine, regs, frame, state);` を直接呼ぶ。
  - `src/codegen/emit.cpp`・`src/codegen/emit_body.cpp`・`src/codegen/emit_dispatch.cpp`：
    - `proc_signature(proc)` を `void <proc>(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state)` に変更し、従来の `<proc>_run` と `rt::regs(m, kUnit)` ラッパを廃止して `<proc>` 自身に `switch (state)` を出す。
    - `kHelpers`・`function_text`・`dispatch_text` の `const rt::Regs& r` を `rt::Regs& r` に更新し、`make_frame` の `rt::resume_frame(m, r, ...)` に `r` を渡す。

- [ ] **Step 4: 単体テスト・差分テスト・全 CTest を実行して通過（緑）を確認する**
  - Run:
    ```bash
    cmake --build build
    ./build/native_reg_test
    ./build/native_test
    ./build/codegen_test
    ctest --test-dir build --exclude-regex "stack_deep|mosac_deep" --output-on-failure
    ```
  - Expected: すべて PASS（同梱ライブラリ `mosa_pl_*` も新シグネチャで再生成・ビルド成功）。`STATUS.md` の `In progress` を Task 3 に更新する。

- [ ] **Step 5: Commit**
  ```bash
  git add include/mosa/runtime.hpp src/machine/internal.hpp src/machine/frames.hpp \
    src/machine/pred_table.hpp src/machine/native.cpp src/machine/native_redo.cpp \
    src/machine/native_control.cpp src/machine/engine.cpp src/machine/gc_mark.cpp \
    src/machine/choice.cpp src/machine/catch.cpp src/machine/load_directive.cpp \
    src/builtins/cleanup.cpp src/codegen/emit.cpp src/codegen/emit_body.cpp \
    src/codegen/emit_dispatch.cpp tests/cpp/native_units.hpp tests/cpp/native_units.cpp \
    tests/cpp/native_test.cpp tests/cpp/native_reg_test.cpp tests/tests.cmake docs/STATUS.md
  git commit -m "[保守] UnitState の直接保持と NativeProc への Regs 直接渡しで単位解決を O(1) 化（ADR 0031、native_reg_test・ctest 通過）"
  ```

---

### Task 3: 固定引数レジスタ（`arity <= 16`）・Spill 境界・GC ルート統合（Decisions 2 & 3）

**Files:**
- Modify: `include/mosa/runtime.hpp`
- Modify: `src/machine/internal.hpp`
- Modify: `src/machine/native.cpp`
- Modify: `src/machine/native_redo.cpp`
- Modify: `src/machine/engine.cpp`
- Modify: `src/machine/gc.hpp`
- Modify: `src/machine/gc.cpp`
- Modify: `src/machine/gc_mark.cpp`
- Modify: `src/machine/choice.cpp`
- Modify: `src/machine/catch.cpp`
- Modify: `src/machine/load_directive.cpp`
- Modify: `src/builtins/cleanup.cpp`
- Modify: `src/codegen/emit.cpp`
- Modify: `tests/cpp/native_reg_test.cpp`
- Modify: `tests/pl/native.pl`
- Regenerate: `docs/agreement.md`, `docs/agreement.json`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Produces（`include/mosa/runtime.hpp`）:
  ```cpp
  inline constexpr std::size_t kMaxRegArgs = 16;
  inline constexpr std::uint64_t kRegFrame = ~std::uint64_t{0} - 1;  // kNoFrame (UINT64_MAX) と異なるレジスタ枠番兵

  struct Regs {
    const std::uint64_t* words;
    const std::uint32_t* atoms;
    const UnitState* unit;
    std::size_t cut;
    Cell* reg_args;
    std::uint64_t* reg_cont;
    std::uint32_t* reg_module;
    std::uint32_t tail_budget = 0;
    bool tail_loop = false;
  };

  [[nodiscard]] inline Cell arg(const Regs& regs, std::uint64_t frame, std::size_t index) {
    if (frame == kRegFrame) return regs.reg_args[index];
    return Cell{regs.words[frame + kFrameHead + index]};
  }
  inline void set_reg_arg(const Regs& regs, std::size_t index, Cell value) { regs.reg_args[index] = value; }
  [[nodiscard]] inline std::uint64_t frame_cont(const Regs& regs, std::uint64_t frame) {
    if (frame == kRegFrame) return *regs.reg_cont;
    return regs.words[frame + 3];
  }
  inline void set_reg_cont(const Regs& regs, std::uint64_t cont) { *regs.reg_cont = cont; }
  [[nodiscard]] inline std::uint32_t frame_module(const Regs& regs, std::uint64_t frame) {
    if (frame == kRegFrame) return *regs.reg_module;
    return goal_word_module(regs.words[frame + 1]);
  }

  std::uint64_t push_alternative(Machine::Impl& machine, const Regs& regs, std::uint64_t frame, NativeProc proc,
                                 std::span<const std::uint32_t> states, std::span<const std::uint32_t> other = {});
  ```
- Modifies（`src/machine/internal.hpp`）:
  - `static_assert(rt::kMaxRegArgs == kInlineGoalArgs);` および `static_assert(rt::kRegFrame != kNoFrame);` を置く。
  - `Machine::Impl` に `std::array<Cell, rt::kMaxRegArgs> native_args{};`, `std::uint16_t native_arity = 0;`, `std::uint32_t native_name = 0;`, `std::uint32_t native_module = 0;`, `std::uint64_t native_cont = kNoFrame;`, `bool native_reg_active = false;` を追加する（既存の `native_cut` と並ぶ固定レジスタブロック）。
  - `[[nodiscard]] std::uint64_t spill_native_regs(Impl& machine, std::size_t cut);` と `void clear_native_call(Impl& machine);` を宣言する。

- [ ] **Step 1: 失敗する単体テストと Prolog テストを追加する（Review Focus 1–4）**
  - `tests/cpp/native_reg_test.cpp` に以下の検査を追加する：
    - `check_zero_heap_frame_on_deterministic_calls`（Review Focus 4）：アタッチ済みの決定的なネイティブ述語チェーン（`arity = 0`、`arity = 1`、`arity = 16`）を `rt::call_goal` で呼び出したとき、`impl.heap.size()` が呼び出し前後で **1 語も増えない**（ゴール枠確保ゼロ）こと、一方 `arity = 17`・未アタッチ述語・組み込み述語・`debug_on && debug.console` 有効時は従来通りヒープゴール枠（`kFrameHead + arity` 語）が確保されて正しく動くこと。
    - `check_spill_on_choice_and_interpret_no_double_alloc`（Review Focus 1）：`frame == rt::kRegFrame` で入った非決定述語（第 1 節が `interpret_clause`、第 2 節がネイティブ節）で `first_of` が `frame = rt::push_alternative(...)` を呼んだとき、ヒープにゴール枠が **ちょうど 1 回だけ**（`entry.heap_mark` より下に）確保され、バックトラックの `restore_state` 後も第 2 節が正しい引数と `cont` と `module` を読み、さらに 1 解目の後に再 `consult` で `detach_native` しても 2 解目が返ること。
    - `check_gc_roots_and_stale_slots`（Review Focus 3）：最初に 16 引数のネイティブ呼び出しを行って `native_args[2..15]` にヒープ複合項を残したあと、2 引数のネイティブ述語を `call_goal` して `step` 実行前の状態（`native_reg_active == true`, `ip == rt::kRegFrame`, `native_arity == 2`）で `collect_garbage(impl)` を強制実行し、`native_args[0..1]` の複合項と `native_cont` の継続枠は新しい番地へ正確にコンパクション移動される一方、`native_args[2..15]` の死んだ複合項は回収されて `heap.size()` が縮むこと。また `drop_run`・`backtrack`・`propagate_throw` 後に `native_reg_active == false` になること。
    - `check_settle_cleanups_spills_reg_frame`（Review Focus 2）：ネイティブ節内で `rt::cut_to` が `setup_call_cleanup/3` の選択点を切って `pending_cleanups` を立てた直後に別のネイティブ述語 `q(Term)` を呼ぶケース（および強制的に `native_reg_active = true` で `settle_cleanups` に入ったケース）で、Cleanup ゴールが別の 16 引数ネイティブ述語を実行して `native_args` を全上書きしても、Cleanup 完了後に `q(Term)` が元の引数で正常に成功すること。
  - `tests/pl/native.pl` に 16 引数・17 引数・20 引数の静的述語チェーン（決定呼び出し・バックトラック・`meta_predicate` 文脈モジュール伝播・`setup_call_cleanup/3` カット直後のネイティブ呼び出し）のテストを追加する。

- [ ] **Step 2: ビルド・実行して失敗（赤）を確認する**
  - Run: `cmake --build build --target native_reg_test`
  - Expected: `kRegFrame`・`Impl::native_args` 等が未実装のため FAIL する。

- [ ] **Step 3: レジスタ受け渡し・Spill 境界 4 箇所・GC ルート・巻き戻し解除を実装する**
  - `include/mosa/runtime.hpp`・`src/machine/internal.hpp` に Interfaces の定数・`Regs` 拡張・inline アクセサ・`Impl` フィールドを追加する。`make_native_regs` で `reg_args = machine.native_args.data()`, `reg_cont = &machine.native_cont`, `reg_module = &machine.native_module` を結ぶ。
  - `src/machine/native.cpp`：
    - `clear_native_call(Impl& machine)`：`machine.native_next = nullptr; machine.native_next_unit = nullptr; machine.native_reg_active = false;`。
    - `spill_native_regs(Impl& machine, std::size_t cut)`：`kFrameHead + machine.native_arity` 語をヒープに確保して `[native_name, pack_goal_word(native_arity, native_module), cut, native_cont, native_args[0..native_arity)]` を書き込み、`machine.native_reg_active = false;` にして枠添字 `at` を返す。
    - `rt::call_goal`：`callee.proc != nullptr && args.size() <= kMaxRegArgs && !(machine.debug_on && machine.debug.console) && machine.pending_cleanups.empty()` のとき、ヒープを確保せず `native_args[0..arity)`, `native_arity`, `native_name`, `native_module`, `native_cont = cont`, `native_reg_active = true`, `ip = kRegFrame`, `native_next = callee.proc`, `native_next_unit = callee.unit` を設定して返る。それ以外は従来のヒープ枠パスで `native_reg_active = false` とする。
    - `rt::interpret_clause`：先頭で `if (frame == kRegFrame) frame = spill_native_regs(machine, regs.cut);` を行う。
  - `src/machine/native_redo.cpp`・`src/codegen/emit.cpp`：
    - `rt::push_alternative`：先頭（`entry.heap_mark = machine.heap.size()` より**前**）で `if (frame == kRegFrame) frame = spill_native_regs(machine, regs.cut);` を行い、末尾で `return frame;` を返す。
    - `emit.cpp` の `kHelpers` の `first_of`：`frame = rt::push_alternative(m, r, frame, proc, next_states, next_other);` として Spill 済みの `frame` を `run(m, r, frame, first)` に渡す。
  - `src/machine/engine.cpp`・`src/machine/choice.cpp`・`src/machine/catch.cpp`・`src/builtins/cleanup.cpp`・`src/machine/load_directive.cpp`：
    - `run_loop` 先頭に `assert(machine.native_reg_active == (machine.ip == rt::kRegFrame));` を置く。
    - `step`：`native_next != nullptr` の分岐で `frame = machine.ip` を取り出した直後、`clear_native_call(machine)` を呼び、`if (frame == rt::kRegFrame) machine.ip = kNoFrame;` としてから `call_native(machine, proc, unit, frame)` に入る。
    - `drop_run`・`backtrack`・`propagate_throw`・`run_aborted`（および `run_loop` の `Failure` 終了時）：`clear_native_call(machine)` で `native_reg_active` も確実に下ろす。
    - `settle_cleanups` と `park_exec`：先頭で `if (machine.native_reg_active) machine.ip = spill_native_regs(machine, machine.stack.size());` を行ってから `clear_native_call(machine)` する。
  - `src/machine/gc.cpp`・`src/machine/gc_mark.cpp`・`src/machine/gc.hpp`：
    - `visit_roots`：`if (machine.native_reg_active)` のとき `for (std::uint16_t i = 0; i < machine.native_arity; ++i) visitor.cell(machine.native_args[i]);` と `visitor.frame(machine.native_cont);` を辿る。
    - `Marker::frame`：`if (index != kNoFrame && index != rt::kRegFrame) frames_.push_back(index);`。`gc.hpp` のルート一覧コメントに `native_args` / `native_cont` を追記する。

- [ ] **Step 4: 単体テスト・`MOSA_GC_STRESS=1`・差分テストを実行して通過（緑）を確認する**
  - Run:
    ```bash
    cmake --build build
    ./build/native_reg_test
    MOSA_GC_STRESS=1 ./build/native_reg_test
    MOSA_GC_STRESS=1 ./build/native_test
    ctest --preset macos-clang -L diff
    ctest --test-dir build --exclude-regex "stack_deep|mosac_deep" --output-on-failure
    ```
  - Expected: `MOSA_GC_STRESS=1` と `diff`（不一致 0）を含めすべて PASS。`STATUS.md` の `In progress` を Task 4 に更新する。

- [ ] **Step 5: Commit**
  ```bash
  git add include/mosa/runtime.hpp src/machine/internal.hpp src/machine/native.cpp \
    src/machine/native_redo.cpp src/machine/engine.cpp src/machine/gc.hpp \
    src/machine/gc.cpp src/machine/gc_mark.cpp src/machine/choice.cpp \
    src/machine/catch.cpp src/machine/load_directive.cpp src/builtins/cleanup.cpp \
    src/codegen/emit.cpp tests/cpp/native_reg_test.cpp tests/pl/native.pl \
    docs/agreement.md docs/agreement.json docs/STATUS.md
  git commit -m "[保守] 16 引数以下のネイティブ間レジスタ呼び出し・境界 Spill・GC ルートを実装（ADR 0031、GC-stress・diff 通過）"
  ```

---

### Task 4: 有界自己末尾再帰ループ（`kTailLoopBudget = 64`・`rt::can_tail_loop`）の実装（Decision 4）

**Files:**
- Modify: `include/mosa/runtime.hpp`
- Modify: `src/machine/native.cpp`
- Modify: `src/codegen/emit_state.hpp`
- Modify: `src/codegen/emit_body.cpp`
- Modify: `src/codegen/emit_dispatch.cpp`
- Modify: `src/codegen/emit.cpp`
- Modify: `tests/cpp/codegen_test.cpp`
- Modify: `tests/cpp/native_reg_test.cpp`
- Modify: `tests/pl/native.pl`
- Regenerate: `docs/agreement.md`, `docs/agreement.json`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Produces（`include/mosa/runtime.hpp`）:
  ```cpp
  inline constexpr std::uint32_t kTailLoopBudget = 64;

  // 自己末尾ループの継続可否（残り予算 > 0、GC 閾値未満、halt/abort/pending_cleanups/デバッガ無し、未 detach）を判定し、
  // 真なら残り予算を 1 減らして native_name/module/arity/cut と regs.cut・regs.tail_loop を更新して返す。
  [[nodiscard]] bool can_tail_loop(Machine::Impl& machine, Regs& regs, std::uint32_t callee);
  ```
- Modifies（`src/codegen/emit_state.hpp`）:
  - `ClauseCode` に `bool has_tail_loop = false;`、`ClauseCtx` に `bool trace = false;` を追加し、`emit_clause` に `bool trace = false`、`dispatch_text` に `bool has_tail_loop = false` を渡す。

- [ ] **Step 1: 失敗するコード生成テスト・実行時境界テスト・Prolog テストを追加する（Review Focus 1, 2, 4, 5）**
  - `tests/cpp/codegen_test.cpp`（合計 700 行以下に収める）に `self_tail_loop_emitted` を追加する：
    - `app/3`・0 引数 `inf :- inf.`・16 引数自己末尾再帰・再開状態 `_s1` 末尾の自己再帰・`(A -> p(X1) ; p(X2))` 枝末尾の自己再帰では `rt::can_tail_loop(` と `r.tail_budget = rt::kTailLoopBudget;` が出力され、`goto` や `__` を一切含まないこと。
    - 一方、17 引数自己再帰・非末尾自己再帰 `len/2`・相互再帰 `even/1`↔`odd/1`・`emit_module(..., /*trace=*/true)`（`--debug`）では `rt::can_tail_loop(` と `tail_budget` が一切出力されないこと。
  - `tests/cpp/native_reg_test.cpp` に以下の検査を追加する：
    - `check_tail_loop_abort_and_heap_limit`（Review Focus 5）：`emit_module` 相当の自己末尾ループを持つ手書き述語について、① 0 引数の無限ループ `inf :- inf.` で 1 ステップ実行前に `impl.abort_now = true`（または `halt_now = true`）を立てた状態で `StopKind::Abort`（/`StopKind::Halt`）で即停止し、またループ途中のサブルーチンや `RootScope` 相当で `abort_now` が立っても 64 周以内に停止すること、② ヒープを伸ばす無限末尾再帰 `grow(X) :- grow(f(X)).` が小さな上限 `Machine::create(4096)` で `ResourceLimit("heap_limit")` により安全に停止し `drop_run` 後に次クエリが動くこと、③ 1000 回回る決定的な自己末尾再帰 `countdown(1000)` が `MOSA_GC_STRESS` 無しでは `NativeProc` 外側エントリ呼び出し回数が `ceil(1000 / 65) = 16` 回前後に抑えられ（実際にループが回っていることの直接証明）、`gc_trigger = 0`（`MOSA_GC_STRESS` 状態）では毎回トランポリンへ戻って 1001 回呼ばれること。
  - `tests/pl/native.pl` に以下のテストを追加する（`mosatest --diff` でインタプリタとの完全一致を検証）：
    - 自己末尾ループ 1 周目が決定節、2 周目が未束縛第 1 引数で `push_alternative` に Spill するテスト（`app([1, 2|X], [3], [1, 2, 3, 4])` の全解列挙、Review Focus 1）。
    - 前周で選択点を積んだ後に自己末尾再帰し、次周で `!` を実行しても前周の選択点が消えないカット境界テスト（Review Focus 5）。
    - 自己末尾ループの中から `setup_call_cleanup/3` を呼び、ループ中の `!` で切られるケースと自然終了・例外脱出するケース（Review Focus 2）。
    - 自己末尾ループの途中ゴールで当該述語自身を再 `consult`（`h05_reload`）して `detach_native` させた直後の末尾自己呼び出しが新しい定義へ切り替わるテスト（Review Focus 5）。

- [ ] **Step 2: ビルド・実行して失敗（赤）を確認する**
  - Run:
    ```bash
    cmake --build build --target codegen_test native_reg_test
    ./build/codegen_test
    ```
  - Expected: `can_tail_loop` 未宣言または `self_tail_loop_emitted` が FAIL する。

- [ ] **Step 3: `rt::can_tail_loop` と `mosac` 自己末尾再帰ループコード生成を実装する**
  - `include/mosa/runtime.hpp` に `kTailLoopBudget = 64` と `can_tail_loop` を宣言し、`src/machine/native.cpp` に実装する：
    - `if (regs.tail_budget == 0) return false;`
    - `if (machine.heap.size() + machine.heap.state() >= machine.gc_trigger) return false;`
    - `if (machine.halt_now || machine.abort_now || !machine.pending_cleanups.empty()) return false;`
    - `if (machine.debug_on && machine.debug.console) return false;`
    - `const NativeCall& callee = regs.unit->calls[number]; if (callee.proc == nullptr) return false;`
    - `--regs.tail_budget; regs.tail_loop = true;`
    - `machine.native_name = callee.name; machine.native_module = callee.module; machine.native_arity = callee.arity;`
    - `machine.native_cut = machine.stack.size(); regs.cut = machine.native_cut; return true;`
  - `src/codegen/emit_body.cpp`：
    - `is_self_tail_call(const ClauseCtx& ctx, const GoalRef& ref, std::span<const GoalRef> rest, const BodyEnv& env, std::size_t arity)`：`!ctx.trace && rest.empty() && env.cont == "rt::frame_cont(r, frame)" && arity <= rt::kMaxRegArgs && ref.term->tag != IrTag::Var && ref.module == ctx.predicate.module` かつ呼び出し名（`IrTag::List` は `"."`、他は `atoms.name(goal.atom)`）が `atoms.name(ctx.predicate.name)`、引数の数 `arity == ctx.predicate.arity` と一致するときのみ真。
    - `emit_call` で `is_self_tail_call` が真のとき、`ctx.code.has_tail_loop = true;` を立て、引数配列 `args`（0 引数なら不要）と `const std::uint64_t contX = rt::frame_cont(r, frame);` を先に局所変数へ評価したうえで、`if (rt::can_tail_loop(m, r, callee)) { rt::set_reg_arg(...); ...; rt::set_reg_cont(r, contX); return; }` を出し、直後にフォールバック `rt::call_goal(m, r, callee, args, contX, env.cut);` を出す（60 行以内を守るため補助関数 `emit_self_tail_call` に分ける）。
  - `src/codegen/emit.cpp`・`src/codegen/emit_dispatch.cpp`：
    - `emit_predicate` でいずれかの節の `code.has_tail_loop` が真なら、`dispatch_text` の `first_of` 第 5 引数 `run` には内部 1 ステップ関数 `&<proc>_step` を渡し、公開エントリ `<proc>` は `r.tail_budget = rt::kTailLoopBudget; while (true) { <proc>_step(m, r, frame, state); if (!r.tail_loop) return; r.tail_loop = false; frame = rt::kRegFrame; state = rt::kCall; }` を出す。`has_tail_loop` が偽の述語は Task 2 の単一関数 `<proc>` のままにし、余分な関数やループを出さない。

- [ ] **Step 4: 単体テスト・`--debug` トレーステスト・差分テスト・GC ストレステストを実行する**
  - Run:
    ```bash
    cmake --build build
    ./build/codegen_test
    ./build/native_reg_test
    MOSA_GC_STRESS=1 ./build/native_reg_test
    ctest --preset macos-clang -L diff
    ctest --test-dir build -R "^(codegen|native|mosac_debug_trace|prolog_native)" --output-on-failure
    ```
  - Expected: すべて PASS、`diff` 不一致 0。`STATUS.md` の `In progress` を Task 5 に更新する。

- [ ] **Step 5: Commit**
  ```bash
  git add include/mosa/runtime.hpp src/machine/native.cpp \
    src/codegen/emit_state.hpp src/codegen/emit_body.cpp \
    src/codegen/emit_dispatch.cpp src/codegen/emit.cpp \
    tests/cpp/codegen_test.cpp tests/cpp/native_reg_test.cpp tests/pl/native.pl \
    docs/agreement.md docs/agreement.json docs/STATUS.md
  git commit -m "[保守] mosac に kTailLoopBudget=64 の有界自己末尾再帰ループを実装（ADR 0031、codegen・native_reg・diff 通過）"
  ```

---

### Task 5: 全ゲート検証（ASan/UBSan・`MOSA_GC_STRESS`・`MOSA_WERROR=1 --diff`）とベンチマーク再計測・文書更新

**Files:**
- Regenerate: `docs/bench.json`
- Modify: `docs/bench.md`, `docs/bench.ja.md`
- Modify: `README.md`, `README.ja.md`
- Modify: `docs/open-items.md`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Consumes: Tasks 1–4 の全変更。
- Produces: 更新済みのベンチマーク実測値（`docs/bench.json`, `docs/bench.md`, `docs/bench.ja.md`, `README.md`, `README.ja.md`）、更新済みの `docs/open-items.md` と完了状態の `docs/STATUS.md`。

- [ ] **Step 1: Release 全 CTest・`MOSA_WERROR=1` 両スイート差分テスト・準拠スイート・マニュアル検査を実行する**
  - Run:
    ```bash
    cmake --build build
    ctest --preset macos-clang
    MOSA_WERROR=1 ./build/mosatest --diff tests/pl
    MOSA_WERROR=1 ./build/mosatest --diff tests/conformance
    ./build/mosatest --suite tests/conformance
    ./build/mosatest --manual docs/manual --all-tables
    git diff --exit-code -- docs/conformance.json docs/conformance-library.json docs/conformance.md
    ```
  - Expected: 1 MiB 小スタックテストを含む全 CTest が PASS、`MOSA_WERROR=1 --diff` 両スイートで不一致 0・警告 0、ISO 2317/2334 (99.3%)・library 600/605 (99.2%) 維持、マニュアル `0 failed`。

- [ ] **Step 2: CI 同一の 2 段階 `MOSA_GC_STRESS`（`N=1` および `N=1000`）検証を実行する**
  - Run:
    ```bash
    MOSA_GC_STRESS=1 ctest --preset macos-clang -E "^(gc|heap_growth|mosac_heap_limit|state_limit|long_literal|mosac_long_list|machine_deep|stack_deep_write|stack_deep_builtins|stack_deep_collect|mosac_deep_collect|index_scale|write_scale|pred_scale|sub_atom_scale|term_scale|solutions_scale|debugger_scale|stdin_scale|goal_shared|assert_shared|stack_deep_read|mosac_deep_file|pair_limit)$|install|bench|package" --no-tests=error
    MOSA_GC_STRESS=1000 ctest --preset macos-clang -R "^(gc|heap_growth|mosac_heap_limit|state_limit|long_literal|mosac_long_list|machine_deep|stack_deep_collect|mosac_deep_collect|mosac_deep_file|goal_shared|assert_shared|pair_limit)$" --no-tests=error
    ```
  - Expected: 両段階とも 100% PASS。

- [ ] **Step 3: Debug + ASan/UBSan ビルドと全対象テストを実行する**
  - Run:
    ```bash
    cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_CXX_COMPILER=clang++ \
      -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" \
      -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
    cmake --build build-asan
    ctest --test-dir build-asan -j 4 --output-on-failure -E "^(mosac_(emit|build|run|dist|long|deep)_.*|mosac_(cache_reuse|internal_error|debug_trace|module_names|catalog_names)(_direct)?|mosac_(embed_root|heap_limit|installed_layout|interactive)|standalone_.*|diff_(tests_pl|conformance)|package_layout|mosatest_bench|manual_en_ja|mosa_std_binary|.*_scale|stack_deep_(write|read|builtins|collect)|machine_deep|bigint_limit|repl_heap)$" --no-tests=error
    ./build-asan/mosatest --suite tests/conformance
    ```
  - Expected: `native_reg_test` を含む全テスト・適合性スイートがメモリエラー・未定義動作ゼロで PASS。

- [ ] **Step 4: ベンチマーク 7 本と `swipl -O` 比較を再計測し、`docs/bench.{json,md,ja.md}`・`README.{md,ja.md}`・`docs/open-items.md`・`docs/STATUS.md` を更新する**
  - Run（他プロセス負荷のない静かな状態で実行）:
    ```bash
    rm -f docs/bench.json
    for run in nrev:20000 queens:80 zebra:120 tak:100 deriv:30000 crypt:300 bigint:12; do
      LANG=C ./build/mosatest --bench bench/${run%%:*}.pl --count ${run#*:} --work tests/tmp/bench --report docs/bench.json
    done
    ./tools/bench_compare.sh
    ```
  - `docs/bench.md` と `docs/bench.ja.md`：「Main results / 主な結果」表、「Comparison with SWI-Prolog / SWI-Prolog との比較」表と解説文、および「Feature overhead summaries / 主な機能のオーバーヘッド」に Phase B（ADR 0031: WAM-style argument registers, O(1) unit resolution, and bounded self-tail-recursion loops）の改善内容と実測値を日英一致で反映する。
  - `README.md` と `README.ja.md`：Performance 表の `mosac (ms)`・`swipl -O (ms)`・`mosa (ms)` 列と解説文および最大高速化倍率記述を最新の実測値に同期させる。
  - `docs/open-items.md`：`Active design decisions` の `mosac & tools` 項目に ADR 0031（`arity <= 16` argument registers with spill-on-choice/IR/cleanup, O(1) unit resolution, and `kTailLoopBudget = 64` self-tail loops）を追記する。
  - `docs/STATUS.md`：`In progress: none.`、`Last done` に Phase B（ADR 0031）完了と代表的な改善幅を記録し、`Next` を更新する（15 行以内・各行 100 字前後）。
  - Run（文書更新後の整合確認）:
    ```bash
    ctest --test-dir build -R "^(bench_report|manual_|mosatest_bench)" --output-on-failure
    ./build/mosatest --manual docs/manual --all-tables
    wc -l docs/STATUS.md
    ```
  - Expected: すべて PASS、`STATUS.md` が 15 行以下。

- [ ] **Step 5: Commit**
  ```bash
  git add docs/bench.json docs/bench.md docs/bench.ja.md \
    README.md README.ja.md docs/open-items.md docs/STATUS.md
  git commit -m "[保守] Phase B（ADR 0031）後のベンチマーク実測値と設計決定を docs/bench・README・open-items・STATUS に反映（全ゲート通過）"
  ```
