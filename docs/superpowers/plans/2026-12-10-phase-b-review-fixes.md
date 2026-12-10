# Phase B マージ前コードレビュー指摘修正（2026-12-10） Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `phase-b-native-registers` ブランチに対するマージ前コードレビュー（`docs/review-2026-12-10.md`：Important 4 件 `PB-I01`–`PB-I04`、Minor 4 件 `PB-m01`–`PB-m04`）を、実コード検証と失敗する回帰テスト先行（TDD）で 1 論理単位ずつ修正し、`main` へのマージ準備を完了する。

**Architecture:**
- デバッガ有効時（`debug_on && debug.console`）の `rt::call_goal` ヒープ枠フォールバックでは `native_next*` を空のままにして `step` の `debug_wants_box` / `open_box` を通す（箱を開いた後は `run_boxed` → `enter_user` → `call_native`、ライブラリ内部などの箱不要ゴールは `enter_user` → `call_native` でそのままネイティブ実行される）。
- `prepare_native_unit` のタグ一致スロット上書き（`unit_slot`）を廃止して常に `native_units` 末尾へ追記し（`rt::regs` は逆順走査で最新登録を解決）、プロセス静的な `BundledLibrary` は `NativeUnit` 内の全文字列とメタデータ配列を自己所有コピーしてダングリング `std::span` を構造的に根絶する。
- `rt::frame_cut` を `Ctrl::Native` 継続枠専用アクセサに統一して全 inline アクセサに境界・番兵 `assert` を整備し、`close_cleanups` / `run_abort_cleanups` / `drop_run` のネイティブ状態清掃と `use_file` の `apply_imports` 成功後アタッチを徹底する。

**Tech Stack:** C++20 標準ライブラリ、CMake 3.25+、Ninja、Clang（Release `build/` および Debug+ASan+UBSan `build-asan/`）、`tests/cpp/harness.hpp`、`mosatest`（`--suite`、`--diff`、`--manual`）。

**Spec:** `docs/review-2026-12-10.md`（日本語対訳 `docs/review-2026-12-10.ja.md`）、`docs/adr/0031-native-registers-and-tail-loop.md`、`docs/adr/0009-native-code.md`、`docs/adr/0016-call-cleanup.md`、`docs/adr/0028-debugger-box.md`、`AGENTS.md`、`docs/SPEC.md` 第 6 節・第 8 節。

## Global Constraints

- **作業場所**: 専用ワークツリー `/Users/hiro/Projetct/GitHub/mosa-prolog/.worktrees/phase-b-native-registers`（ブランチ `phase-b-native-registers`）で作業する。`push` や `main` へのマージは持ち主から明示的に頼まれるまで行わない。
- **ビルド・警告制約**: 外部依存追加禁止。`-Wall -Wextra -Wpedantic -Werror`（MSVC `/W4 /WX`）および生成コードの `MOSA_WERROR=1` で警告ゼロ。生の `new`/`delete`、`reinterpret_cast`、C 配列、マクロ、`src/platform/` 外の `#ifdef`、生成コードの `goto`/`__` は禁止。
- **行数上限**: 1 関数 **60 行以内**、1 ファイル **800 行以内**。特に `tests/cpp/native_reg_test.cpp` は現在 **772 行** のため新規テスト関数を追加せず、余裕のある `tests/cpp/native_test.cpp`（現在 518 行）と `tests/cpp/native_tail_test.cpp`（現在 595 行）に配分して各ファイル 720 行以下に保つ。
- **TDD とテスト整合性**: 振る舞いが変わる全 6 項目（Tasks 1–6）は、実装変更の前に必ず「現状で失敗する（赤になる）回帰テスト」を書いて赤を確認してから最小限の修正を入れる。既存テストを弱めたり期待値を実装に合わせて書き換えたりしない（`PB-I04` の誤った不変条件検査のみ正しい継続枠検査へ置き換える）。
- **Debug + ASan/UBSan 必須検証**: `macos-clang` プリセット（`build/`）は `Release`（`NDEBUG` 有効）であるため、`assert` とメモリ安全性（OOB / UAF）の検証には必ず `build-asan/`（Debug + `-fsanitize=address,undefined`）でのビルド・実行を併用する。
- **言語・コミット規約**: 識別子は英語、コードコメント（「何をするか」ではなく「なぜこの順序・方法か」）とコミットメッセージ（1 論理単位 1 行）は日本語。各タスク開始・終了時に `docs/STATUS.md`（英語のみ、15 行以内・各行 100 字前後）を更新する。

## File Structure

| ファイル | 現在行数 | 変更後の目安 | 責務と今回の変更内容 |
| --- | ---: | ---: | --- |
| `src/machine/native.cpp` | 583 | ~580 | `PB-I01`（`rt::call_goal` のデバッガ有効時 `native_next*` 抑止）、`PB-I02`（`unit_slot` 廃止・`prepare_native_unit` 追記専用化・`rt::regs` 逆順走査） |
| `src/machine/native_library.cpp` | 112 | ~155 | `PB-I03`（`BundledLibrary` で `NativeUnit` の全文字列・`entries`・`atoms`・`calls`・`dispatches` を自己所有コピー） |
| `include/mosa/runtime.hpp` | 331 | ~342 | `PB-I03`（`bundle_library` 契約コメント）、`PB-I04`（`rt::frame_cut` を `Ctrl::Native` 継続枠専用に統一）、`PB-m02`（inline アクセサの Debug `assert` 追加） |
| `src/builtins/cleanup.cpp` | 303 | 305 | `PB-m01`（`close_cleanups` と `run_abort_cleanups` の `machine.ip = kNoFrame` 直前に `clear_native_call(machine)` を追加） |
| `src/machine/engine.cpp` | 470 | 471 | `PB-m01`（`drop_run` に `machine.native_pred = PredKey{};` を追加） |
| `src/machine/load_use.cpp` | 294 | 296 | `PB-m04`（`use_file` で新規読み込み判定 `fresh` を控え、`apply_imports` 成功後に `attach_bundled_library` を呼ぶ） |
| `src/machine/frames.hpp` | 191 | 192 | `PB-m03`（`Pick::Native` のコメントを `pred_*` 刻印＋`kNoClause`/`scan_log` 除外の現設計に更新） |
| `tests/cpp/native_test.cpp` | 518 | ~615 | `PB-I01`（`nrev/2`・`app/3`・同梱 `library` での 4 ポート箱一致検査）、`PB-I03`（`check_bundled_library` 静的配列化＋一時ベクタ破棄後のロード検査）、`PB-m01`（`close_cleanups` / `run_abort_cleanups` / `drop_run` 回帰テスト） |
| `tests/cpp/native_tail_test.cpp` | 595 | ~675 | `PB-I01`（自己末尾ループ脱出時の再帰各段 `DebugBox` 検査）、`PB-I02`（開いた選択点下の同一 `UnitTag*` 再登録回帰テスト）、`PB-I03` & `PB-m04`（`lib_entries` 静的配列化と `apply_imports` 失敗時のスロット非消費検査）、`PB-I04`（ヒープ枠経路と `Ctrl::Native` 再開枠の `frame_cut` 検査） |
| `docs/review-2026-12-10.md`, `.ja.md` | 96 / 96 | 96 / 96 | 全 8 項目の状態を `open` から確定コミットハッシュ付き `done (<commit>)` に更新して追跡対象に追加（閲覧用 `.html` は過去の `docs/review-*` と同様コミットしない） |
| `docs/STATUS.md` | 10 | 10 | タスク進行中・完了時の状態更新（15 行以内） |

## Review Focus

1. **デバッガ有効時の 4 ポート箱生成と同梱ライブラリ内部呼び出し非表示（ADR 0028）の両立（`PB-I01`）**：ユーザー定義のネイティブ述語間呼び出しおよび `can_tail_loop` 脱出後の自己末尾再帰では、`Creep` やスパイ付き `Leap` で再帰各段の Call/Exit/Redo/Fail ポートがインタプリタと 1 文字単位で一致し、同時に `library(lists)` 等の `Module::library == true` 内部のネイティブ間呼び出しは `debug_wants_box` で弾かれて内部ポートを漏らさないこと（Task 1 `native_test.cpp`、`native_tail_test.cpp`）。
2. **開いた `Pick::Native` 選択点が生存中の同一 `UnitTag*` 再登録と `rt::regs` の最新単位解決（`PB-I02`）**：旧単位 U1 の選択点が開いたまま同じ `&kTag` で短い `atoms`/`calls` を持つ別述語単位 U2 を `rt::install_unit` で成功登録した直後の `Machine::next()` でも、旧選択点と未上書き述語は不変の旧 `UnitState` を参照して ASan OOB を起こさず、`rt::regs(m, kTag)` は逆順走査で最新の U2 を返すこと（Task 2 `native_tail_test.cpp`）。
3. **`rt::bundle_library` における全ネスト参照（`entries`・`atoms`・`calls`・`dispatches`・`DispatchSpec::states`・各文字列）の寿命独立性（`PB-I03`）**：`NativeUnit` を構成するローカル `std::vector` と動的 `std::string` がすべて破棄・上書きされた後に新規 `Machine` が `use_module(library(...))` と第 1 引数ディスパッチを実行しても、`BundledLibrary` の自己所有ストレージのみで ASan UAF なく動作すること（Task 3 `native_test.cpp`、`native_tail_test.cpp`）。
4. **`caller_cut != callee_cut` におけるヒープゴール枠経路と `Ctrl::Native` 再開枠のカット境界契約（`PB-I04` & `PB-m02`）**：呼び手が選択点を積んだ直後に呼ばれるネイティブ述語が、`kRegFrame` 経路でもヒープゴール枠経路（デバッガ有効時等）でも `kCall` では `r.cut`（`callee_cut`）を使って同じ解列を返し、`Ctrl::Native` 再開枠（`words[frame] == 0`）でのみ `rt::frame_cut(r, frame)` を読み、不正枠・範囲外レジスタ添字は Debug `assert` で即捕捉されること（Task 4 `native_tail_test.cpp`、Task 7 `runtime.hpp`）。
5. **未消費レジスタ枠（`native_reg_active == true`）下の `close_cleanups` / `run_abort_cleanups` 清掃と、取り込み失敗時の単位スロット非消費（`PB-m01` & `PB-m04`）**：開いた `Pick::CallCleanup` 下で `rt::call_goal` が `kRegFrame` を予約した直後に次の `Machine::query` を呼んでも Debug `assert` 失敗も Release での予約枠の誤 Spill 実行も起きず、`drop_run` が `native_pred` を空に戻し、さらに `use_module(library(L), [no_such/1])` の取り込み失敗では `UnitState` スロット自体が消費されないこと（Task 5 `native_test.cpp`、Task 6 `native_tail_test.cpp`）。

---

### Task 1: デバッガ有効時の `rt::call_goal` 短絡抑止と 4 ポート箱検査（`PB-I01`）

**Files:**
- Modify: `src/machine/native.cpp:510-514`
- Modify: `tests/cpp/native_test.cpp`
- Modify: `tests/cpp/native_tail_test.cpp`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Modifies behavior of `mosa::rt::call_goal` (`src/machine/native.cpp:482-514`): シグネチャ不変。ヒープゴール枠フォールバック分岐で `const bool direct = callee.proc != nullptr && !(machine.debug_on && machine.debug.console);` とし、`!direct` のときは `native_next = nullptr`、`native_next_unit = nullptr`、`native_next_pred = PredKey{}` とする。

- [ ] **Step 1: `docs/STATUS.md` の `In progress` を更新し、失敗するデバッガ箱回帰テストを `native_test.cpp` と `native_tail_test.cpp` に追加する（Review Focus 1）**
  - `docs/STATUS.md` の `In progress` を `Phase B review fixes (PB-I01: debugger box on native calls)` に更新する。
  - `tests/cpp/native_test.cpp` に `check_native_debugger_boxes()` を追加し `main()` から呼ぶ（1 関数 60 行以内；必要ならコンソール設定補助 `attach_creep_console(Machine&, std::string& out)` を分離）：
    - `install_list_unit` 済みの `native` マシンと `load_program(kListSource)` のみの `interp` マシンの双方で `message_lang = mosa::MessageLanguage::En` とし、`DebugConsole`（`write` が `out` に追記、`read_line` が `line = "c\n"; return true;`）を接続する。
    - (a) `Creep` モード：`hits() = {};` のあと `(trace, nrev([a, b], R)).` を両マシンで実行し、解答が共に `R = [b, a]`、かつ `native_out == interp_out`（内側の `nrev([b], ...)`・`nrev([], ...)`・`app(...)` の Call/Exit 行を含む）、かつ `hits().nrev == 3 && hits().app == 3`（ネイティブ関数として実行された）を `check` する。
    - (b) スパイ付き `Leap`＋非決定 `Redo`：`hits() = {};` のあと `(nodebug, spy(app/3), debug, nrev([a, b], R)).` で `native_out == interp_out`（`app/3` の箱のみ開く）かつ `!native_out.empty()`、さらに `(trace, app(X, Y, [a]), X = [b]).`（失敗まで全ポート追跡）で Redo/Fail ポートも `native_out == interp_out` を `check` する。
    - (c) 同梱ライブラリ内部非表示：`check_bundled_library()` 実行後（または `bundled_x` 登録後）に `use_module(library(bundled_x)).`（`Module::library == true`）を呼ぶユーザー述語を `trace` で動かしたとき、ライブラリ外側の呼び出しだけ箱が開き内部詳細が漏れないことがインタプリタと一致する。
  - `tests/cpp/native_tail_test.cpp` に `check_tail_loop_yields_to_debugger_boxes()` を追加し `main()` から呼ぶ：
    - `check_generated_lists_tail_loop` と同様の自己末尾再帰（例: `tl_len([a, b], 0, N)`）に `Creep` コンソールを繋いで `(trace, tl_len([a, b], 0, N)).` を実行し、`can_tail_loop` 脱出後の `rt::call_goal` で `tl_len([b], 1, ...)` と `tl_len([], 2, ...)` の Call/Exit ポートがすべて出力される（`occurrences(ports, "tl_len(") >= 6`）ことを `check` する。

- [ ] **Step 2: ビルドしてテストが失敗（赤）することを確認する**
  - Run:
    ```bash
    cmake --build build --target native_test native_tail_test
    ./build/native_test
    ./build/native_tail_test
    ```
  - Expected: `native_test` と `native_tail_test` が共に FAIL（内側のネイティブ間呼び出しが `machine.native_next` で `open_box` を素通りし、ポート出力がインタプリタより少ない／空になる）。

- [ ] **Step 3: `src/machine/native.cpp` の `rt::call_goal` を修正する**
  - `src/machine/native.cpp:510-514` で、デバッガ有効時（`machine.debug_on && machine.debug.console`）は `step` の `debug_wants_box` / `open_box` を通すため `direct` が真のときのみ `native_next`・`native_next_unit`・`native_next_pred` を設定するよう変更する（なぜデバッガ有効時に空にするかを日本語コメントで 1–2 行記す）。

- [ ] **Step 4: Release と Debug+ASan の両方でテストが通過（緑）することを確認する**
  - Run:
    ```bash
    cmake --build build --target native_test native_reg_test native_tail_test
    ./build/native_test && ./build/native_reg_test && ./build/native_tail_test
    cmake --build build-asan --target native_test native_reg_test native_tail_test
    ./build-asan/native_test && ./build-asan/native_reg_test && ./build-asan/native_tail_test
    ```
  - Expected: すべて PASS（0 failures）。`docs/STATUS.md` の `In progress` を `PB-I02` に進める。

- [ ] **Step 5: Commit**
  ```bash
  git add src/machine/native.cpp tests/cpp/native_test.cpp tests/cpp/native_tail_test.cpp docs/STATUS.md
  git commit -m "[保守] PB-I01: デバッガ有効時の rt::call_goal で native_next 短絡を抑止し 4 ポート箱を通すよう修正（回帰テスト追加・ASan 通過）"
  ```

---

### Task 2: `prepare_native_unit` の追記専用化と `rt::regs` 逆順走査（`PB-I02`）

**Files:**
- Modify: `src/machine/native.cpp:170-178`, `401-412`, `440-446`
- Modify: `tests/cpp/native_tail_test.cpp`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Removes internal helper `unit_slot(Impl&, const rt::UnitTag*)` in `src/machine/native.cpp`.
- Modifies `prepare_native_unit(Impl& machine, const rt::NativeUnit& unit)`: `build_unit(machine, unit)` を構築した後に `const std::size_t slot = machine.native_units.size();` として常に `machine.native_units.push_back(std::move(state));` と `machine.native_unit_ptrs.push_back(&machine.native_units.back());` で末尾追記する（既存の `UnitState` は `Machine` の寿命全体で不変）。
- Modifies `rt::regs(Machine::Impl& machine, const UnitTag& unit)`: `machine.native_units.rbegin()` から `rend()` へ逆順走査し、同一 `&unit` が複数回登録された場合は最新の `UnitState` を返す。

- [ ] **Step 1: 同一 `UnitTag*` 再登録で既存 `UnitState` が破壊される失敗テストを `native_tail_test.cpp` に追加する（Review Focus 2）**
  - `tests/cpp/native_tail_test.cpp` に `check_reinstall_same_unit_tag_preserves_live_state()` を追加し `main()` から呼ぶ（補助関数を含め各関数 60 行以内）：
    - 共有タグ `constinit rt::UnitTag kReinstTag{};` を用意する。
    - 単位 U1：ソース `"ri_keep(X) :- ri_leaf(X).\nri_keep(X) :- ri_leaf2(X).\nri_leaf(u1_first).\nri_leaf2(u1_second).\n"`、4 要素の `atoms`（`{"pad0", "pad1", "u1_first", "u1_second"}`、あえて添字 `2`・`3` を使用）と 2 要素の `calls`（`ri_leaf/1`, `ri_leaf2/1`）を持つ手書き `NativeProc` を `rt::install_unit(*machine, U1)` で登録する。
    - `const auto first = machine->query("ri_keep(X).");` で第 1 解 `X = u1_first`（`first.more == true`、U1 の `&native_units[0]` を指す `Pick::Native` 選択点が生存中）を確認する。
    - 開いた選択点と競合しない別述語だけの単位 U2（**同一 `&kReinstTag`**、ソース `"ri_fresh(u2_only).\n"`、1 要素の `atoms = {"u2_only"}`、空の `calls = {}`）を `rt::install_unit(*machine, U2)` で登録し、成功（`true`）することを確認する。
    - 直後に (1) `rt::regs(impl, kReinstTag).atoms[0] == impl.atoms.intern("u2_only")`（最新単位の解決）、(2) `machine->next()` が開いた選択点から `r.unit->calls[1]` と `r.atoms[3]` を安全に辿って第 2 解 `X = u1_second` を返すこと、(3) 新規クエリ `ri_keep(X)` と `ri_fresh(Y)` が両方正しい解を返すことを `check` する。

- [ ] **Step 2: Debug+ASan でビルド・実行し、領域外参照（赤）を確認する**
  - Run:
    ```bash
    cmake --build build-asan --target native_tail_test
    ./build-asan/native_tail_test
    ```
  - Expected: `native_units[0]` が U2 で上書きされた後の `r.unit->calls[1]` / `r.atoms[3]` アクセスにより ASan `heap-buffer-overflow`（または FAIL）で赤になる。

- [ ] **Step 3: `src/machine/native.cpp` の `prepare_native_unit` と `rt::regs` を修正する**
  - `unit_slot` を削除し、`prepare_native_unit` を末尾追記専用に、`rt::regs` を `rbegin()` からの逆順走査に変更する（既存選択点・継続枠・未上書き述語が握る `UnitState*` の不変性を保つ理由をコメントに記す）。

- [ ] **Step 4: Release と Debug+ASan の両方でテスト通過（緑）を確認する**
  - Run:
    ```bash
    cmake --build build --target native_test native_reg_test native_tail_test
    ./build/native_test && ./build/native_reg_test && ./build/native_tail_test
    cmake --build build-asan --target native_test native_reg_test native_tail_test
    ./build-asan/native_test && ./build-asan/native_reg_test && ./build-asan/native_tail_test
    ```
  - Expected: すべて PASS（ASan エラーゼロ）。`docs/STATUS.md` の `In progress` を `PB-I03` に進める。

- [ ] **Step 5: Commit**
  ```bash
  git add src/machine/native.cpp tests/cpp/native_tail_test.cpp docs/STATUS.md
  git commit -m "[保守] PB-I02: prepare_native_unit を追記専用化し同一 UnitTag 再登録時の UnitState 上書き UB を解消（ASan 回帰テスト通過）"
  ```

---

### Task 3: `rt::bundle_library` の `NativeUnit` メタデータ完全所有コピーとテスト静的配列化（`PB-I03`）

**Files:**
- Modify: `src/machine/native_library.cpp:24-65`
- Modify: `include/mosa/runtime.hpp:311-315`
- Modify: `tests/cpp/native_tail_test.cpp:391-404`
- Modify: `tests/cpp/native_test.cpp:326-355`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Modifies internal `BundledLibrary` in `src/machine/native_library.cpp`: `source` だけでなく `unit.name`、`entries`（および各 `module`/`name` 文字列）、`atoms`、`calls`（および各 `module`/`name` 文字列）、`dispatches`（各 `DispatchSpec::states` 配列と外側スパン配列）を `BundledLibrary` 自身のメンバ（`std::deque<std::string>` 等、要素番地不変）へディープコピーしてから `added.unit` の各 `string_view` / `span` を自前ストレージへ結び直す。
- Updates comment on `rt::bundle_library` in `include/mosa/runtime.hpp`: 原文と単位メタデータの表はプロセス一覧側へ所有コピーされる（`UnitTag` 番地のみ呼び出し元の識別子番地を保持する）旨を明記する。

- [ ] **Step 1: 一時ベクタ・一時文字列で登録した同梱ライブラリをスコープ外からロードする失敗テストを追加する（Review Focus 3）**
  - `tests/cpp/native_test.cpp` に補助関数 `register_ephemeral_bundle()` と検証 `check_ephemeral_bundled_library_lifetime()` を追加し `main()` から呼ぶ：
    - `register_ephemeral_bundle()` 内で、ヒープ上の `std::string` と `std::vector<NativeEntry>`・`std::vector<std::string_view>`（`atoms`）・`std::vector<rt::NativeCallee>`（`calls`）・`std::vector<std::uint32_t>` / `std::vector<rt::DispatchSpec>`（`dispatches`）をローカル変数として構築し、`rt::bundle_library("ephemeral_uaf_lib", unit)` を呼んだ直後に全ローカルバッファを別内容で上書きして関数を抜ける。
    - 呼び出し元の `check_ephemeral_bundled_library_lifetime()` で新規 `Machine` を作り、`:- use_module(library(ephemeral_uaf_lib)).` と登録述語の呼び出し・`lookup_dispatch` が成功することを `check` する。

- [ ] **Step 2: Debug+ASan でビルド・実行し、Heap-Use-After-Free（赤）を確認する**
  - Run:
    ```bash
    cmake --build build-asan --target native_test
    ./build-asan/native_test
    ```
  - Expected: `AddressSanitizer: heap-use-after-free`（解放済みローカル `vector` への `span` アクセス）で FAIL（赤）。

- [ ] **Step 3: `BundledLibrary` の完全所有コピーと既存テストの `static const std::array` 化を実装する**
  - `src/machine/native_library.cpp` の `BundledLibrary` に `own_text(std::string_view)` と `store_unit(const rt::NativeUnit&)`（各関数 60 行以内）を実装し、`add_bundled` で `NativeUnit` の全 `string_view` / `span` を自己所有コピーする。
  - あわせて `tests/cpp/native_tail_test.cpp:399` の `lib_entries` と `tests/cpp/native_test.cpp:334` の `entries` も関数内 `static const std::array<rt::NativeEntry, 2>` に整理し、`include/mosa/runtime.hpp` の `bundle_library` コメントを更新する。

- [ ] **Step 4: Release と Debug+ASan の両方でテスト通過（緑）を確認する**
  - Run:
    ```bash
    cmake --build build --target native_test native_tail_test
    ./build/native_test && ./build/native_tail_test
    cmake --build build-asan --target native_test native_tail_test
    ./build-asan/native_test && ./build-asan/native_tail_test
    ```
  - Expected: すべて PASS（ASan UAF ゼロ）。`docs/STATUS.md` の `In progress` を `PB-I04` に進める。

- [ ] **Step 5: Commit**
  ```bash
  git add src/machine/native_library.cpp include/mosa/runtime.hpp tests/cpp/native_test.cpp tests/cpp/native_tail_test.cpp docs/STATUS.md
  git commit -m "[保守] PB-I03: bundle_library の NativeUnit メタデータを所有コピー化しテストのダングリング span を解消（ASan 通過）"
  ```

---

### Task 4: `rt::frame_cut` の `Ctrl::Native` 継続枠専用契約への統一とテスト修正（`PB-I04`）

**Files:**
- Modify: `include/mosa/runtime.hpp:191-194`
- Modify: `tests/cpp/native_tail_test.cpp:431-494`, `592`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Modifies `mosa::rt::frame_cut` in `include/mosa/runtime.hpp`:
  ```cpp
  // Ctrl::Native 再開枠（語 0 == 0）に保存された述語自身のカット境界を読む。節入口（kCall）は regs.cut を使う。
  [[nodiscard]] inline std::uint64_t frame_cut(const Regs& regs, std::uint64_t frame) {
    assert(frame != kRegFrame && frame != ~std::uint64_t{0} && regs.words[frame] == 0);
    return regs.words[frame + 2];
  }
  ```

- [ ] **Step 1: ヒープゴール枠経路で現行 `inst_p(K, V)` が矛盾失敗することを露呈するテストを先に書く（Review Focus 4）**
  - `tests/cpp/native_tail_test.cpp` の `check_failed_install_unit_and_reg_frame_cut` 末尾（`machine->next()` の後）に、同じ `inst_p(K, V)` をヒープゴール枠経路（`impl.debug.console.emplace(); impl.debug_on = true; impl.debug.mode = mosa::DebugMode::Leap;`）で実行して `K = a, V = ok` と `K = b, V = ok` の 2 解が得られる `check` を追加する。

- [ ] **Step 2: ビルドして現行コードがヒープゴール枠経路で失敗（赤）することを確認する**
  - Run:
    ```bash
    cmake --build build --target native_tail_test
    ./build/native_tail_test
    ```
  - Expected: `inst_p_proc` が選択点を積んだ後のヒープゴール枠では `words[frame + 2]`（`caller_cut == 1`）と `r.cut`（`callee_cut == 2`）が異なるため、`inst_leaf_proc` の `rt::frame_cut(r, frame) != r.cut` で FAIL（赤）する。

- [ ] **Step 3: `rt::frame_cut` を `Ctrl::Native` 継続枠専用に統一し、`inst_leaf_proc` を再開枠での `frame_cut` 検査に改める**
  - `include/mosa/runtime.hpp:191-194` の `rt::frame_cut` から `if (frame == kRegFrame)` 分岐を除去し、`assert(frame != kRegFrame && frame != ~std::uint64_t{0} && regs.words[frame] == 0);` を入れる。
  - `tests/cpp/native_tail_test.cpp` の `inst_leaf_proc`（および `kInstSafeSrc` / `kInstSafeCalls`）を、`kCall` では `r.cut` を `rt::resume_frame` に保存して `true/0`（または葉述語）を呼び、`state == rt::state_of(1, 1)`（`Ctrl::Native` 再開枠）で `rt::frame_cut(r, frame)` が保存した `callee_cut` と一致すること（`kRegFrame` 経路とデバッガ有効時のヒープゴール枠経路の双方）を検証する `check_failed_install_unit_and_resume_frame_cut` に更新する。

- [ ] **Step 4: Release と Debug+ASan の両方で全ネイティブ／コード生成テスト通過（緑）を確認する**
  - Run:
    ```bash
    cmake --build build --target native_test native_reg_test native_tail_test codegen_test
    ./build/native_test && ./build/native_reg_test && ./build/native_tail_test && ./build/codegen_test
    cmake --build build-asan --target native_test native_reg_test native_tail_test codegen_test
    ./build-asan/native_test && ./build-asan/native_reg_test && ./build-asan/native_tail_test && ./build-asan/codegen_test
    ```
  - Expected: すべて PASS（手書き `native_units.cpp` や生成コードを含む全 `frame_cut` 呼び出しが `Ctrl::Native` 再開枠のみであることを Debug `assert` でも実証）。`docs/STATUS.md` の `In progress` を `PB-m01` に進める。

- [ ] **Step 5: Commit**
  ```bash
  git add include/mosa/runtime.hpp tests/cpp/native_tail_test.cpp docs/STATUS.md
  git commit -m "[保守] PB-I04: rt::frame_cut を Ctrl::Native 継続枠専用契約に統一しヒープ枠・再開枠テストを修正（ASan 通過）"
  ```

---

### Task 5: `close_cleanups` / `run_abort_cleanups` の `clear_native_call` 追加と `drop_run` の `native_pred` リセット（`PB-m01`）

**Files:**
- Modify: `src/builtins/cleanup.cpp:235-242`, `289-291`
- Modify: `src/machine/engine.cpp:450-468`
- Modify: `tests/cpp/native_test.cpp`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Modifies `close_cleanups` and `run_abort_cleanups` in `src/builtins/cleanup.cpp`: `machine.ip = kNoFrame;` の前に `clear_native_call(machine);` を呼ぶ。
- Modifies `drop_run` in `src/machine/engine.cpp`: `clear_native_call(machine);` の直後に `machine.native_pred = PredKey{};` をリセットする。

- [ ] **Step 1: 未消費 `kRegFrame` 予約下の `close_cleanups` と `drop_run` 後の `native_pred` 残留を突く失敗テストを追加する（Review Focus 5）**
  - `tests/cpp/native_test.cpp` に `check_cleanup_and_drop_run_clear_native_state()` を追加し `main()` から呼ぶ：
    - 呼ばれるとカウンタ `++g_spurious_reg_call` を増やす手書き 0 引数 `NativeProc` を持つ小単位を登録し、あわせて `:- dynamic(cc_done/0).\ncc_open(X) :- setup_call_cleanup(true, (X = 1 ; X = 2), assertz(cc_done)).\n` を読み込む。
    - (a) `drop_run` 検査：ネイティブ述語を 1 回実行して `impl.native_pred != mosa::PredKey{}` になったことを確認した直後に `mosa::drop_run(impl)` を呼び、`check(impl.native_pred == mosa::PredKey{}, "drop_run clears native_pred")` を検査する。
    - (b) `close_cleanups` 検査：`machine->query("cc_open(X).")` で開いた `Pick::CallCleanup` を残した状態にし、`rt::call_goal(impl, regs, 0, {}, mosa::kNoFrame, 0)` で `impl.native_reg_active == true && impl.ip == rt::kRegFrame` を作ってから次の `machine->query("cc_done.")` を呼ぶ。`cc_done.` が成功し、かつ破棄されたはずの予約ゴールが誤実行されていないこと（`g_spurious_reg_call == 0`、Debug では `engine.cpp:370` の `assert` も発火しないこと）を `check` する。
    - (c) `abort` 後始末検査：同様に開いた `Pick::CallCleanup` と `abort` ポート（または `impl.abort_now = true` からの `run_loop` 停止経路）を経た後に `!impl.native_reg_active && impl.native_next == nullptr` であることを `check` する。

- [ ] **Step 2: Release と Debug+ASan でビルド・実行し、失敗（赤）を確認する**
  - Run:
    ```bash
    cmake --build build --target native_test && ./build/native_test
    cmake --build build-asan --target native_test && ./build-asan/native_test
    ```
  - Expected: Release（`build`）では `drop_run` の `native_pred` 残留および `settle_cleanups` の誤 Spill 実行（`g_spurious_reg_call == 1`）で FAIL、Debug（`build-asan`）では `engine.cpp:370` の `Assertion failed: (machine.native_reg_active == (machine.ip == rt::kRegFrame))` で即座に ABORT（赤）。

- [ ] **Step 3: `src/builtins/cleanup.cpp` と `src/machine/engine.cpp` を修正する**
  - `src/builtins/cleanup.cpp` の `close_cleanups`（238 行直前）と `run_abort_cleanups`（290 行直前）に `clear_native_call(machine);` を追加する。
  - `src/machine/engine.cpp` の `drop_run`（461 行直後）に `machine.native_pred = PredKey{};` を追加する。

- [ ] **Step 4: Release と Debug+ASan の両方でテスト通過（緑）を確認する**
  - Run:
    ```bash
    cmake --build build --target native_test && ./build/native_test
    cmake --build build-asan --target native_test && ./build-asan/native_test
    ```
  - Expected: 両ビルドとも PASS（0 failures、assert 違反ゼロ）。`docs/STATUS.md` の `In progress` を `PB-m04` に進める。

- [ ] **Step 5: Commit**
  ```bash
  git add src/builtins/cleanup.cpp src/machine/engine.cpp tests/cpp/native_test.cpp docs/STATUS.md
  git commit -m "[保守] PB-m01: close_cleanups・run_abort_cleanups の clear_native_call と drop_run の native_pred 清掃を追加（ASan 通過）"
  ```

---

### Task 6: `use_file` における `attach_bundled_library` の `apply_imports` 成功後への移動（`PB-m04`）

**Files:**
- Modify: `src/machine/load_use.cpp:152-177`
- Modify: `tests/cpp/native_tail_test.cpp:405-429`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Modifies `use_file` in `src/machine/load_use.cpp`: `const bool fresh = !file_ready(machine, scan, file);` を先に控え、`open_prolog_file` 直後の `attach_bundled_library` を `apply_imports` が成功した直後（`if (fresh && bundled) attach_bundled_library(machine, *bundled);`）へ移す。

- [ ] **Step 1: `apply_imports` 失敗時に余分な `UnitState` スロットが確保されないことを検査する失敗テストを追加する（Review Focus 5）**
  - `tests/cpp/native_tail_test.cpp` の `check_failed_bundled_load_detaches_erased_preds` ループ内（`bad_load` 2 ケース：1 つ目が `no_such/1` の取り込み失敗、2 つ目が取り込み成功後の `broken(.` 構文エラー）で、1 つ目のケースでは `check(impl.native_units.size() == 1, "import-list failure allocates no bundled UnitState slot");` を追加する（2 つ目のケースは引き続きアタッチ後の `rollback_preds` → `detach_native` を検証する）。

- [ ] **Step 2: ビルドしてテストが失敗（赤）することを確認する**
  - Run:
    ```bash
    cmake --build build --target native_tail_test
    ./build/native_tail_test
    ```
  - Expected: 1 つ目のケースで `impl.native_units.size()` が `2` になっており FAIL（赤）。

- [ ] **Step 3: `src/machine/load_use.cpp` の `use_file` を修正する**
  - `fresh` を控えて `apply_imports` 成功後にのみ `attach_bundled_library` を呼ぶよう変更する（取り込み検査失敗時の不要な単位スロット確保・アタッチ／デタッチ往復を省く理由をコメントに記す）。

- [ ] **Step 4: Release と Debug+ASan の両方でテスト通過（緑）を確認する**
  - Run:
    ```bash
    cmake --build build --target native_test native_tail_test && ./build/native_test && ./build/native_tail_test
    cmake --build build-asan --target native_test native_tail_test && ./build-asan/native_test && ./build-asan/native_tail_test
    ```
  - Expected: すべて PASS（1 つ目のケースはスロット未消費、2 つ目のケースはアタッチ後ロールバックで `detach_native` 済み、続く正常 `use_module` で再アタッチ成功）。`docs/STATUS.md` の `In progress` を `PB-m02/PB-m03 & final verification` に進める。

- [ ] **Step 5: Commit**
  ```bash
  git add src/machine/load_use.cpp tests/cpp/native_tail_test.cpp docs/STATUS.md
  git commit -m "[保守] PB-m04: use_file で apply_imports 成功後に attach_bundled_library を呼ぶよう順序を修正（単体テスト通過）"
  ```

---

### Task 7: inline アクセサの Debug `assert` 補強・`Pick::Native` コメント更新（`PB-m02`・`PB-m03`）と全退行ゲート・レビュー記録同期

**Files:**
- Modify: `include/mosa/runtime.hpp:182-210`
- Modify: `src/machine/frames.hpp:82-83`
- Track & Update: `docs/review-2026-12-10.md`, `docs/review-2026-12-10.ja.md`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Modifies inline accessors in `include/mosa/runtime.hpp`:
  - `arg`: `kRegFrame` 分岐に `assert(index < kMaxRegArgs);`、ヒープ分岐に `assert(frame != ~std::uint64_t{0});`
  - `set_reg_arg`: `assert(index < kMaxRegArgs);`
  - `var`: `assert(frame != kRegFrame && frame != ~std::uint64_t{0} && regs.words[frame] == 0);`
  - `heap_cont`: `assert(frame != kRegFrame && frame != ~std::uint64_t{0});`
  - `frame_cont`: ヒープ分岐に `assert(frame != ~std::uint64_t{0});`
  - `frame_module`: ヒープ分岐に `assert(frame != ~std::uint64_t{0});`

- [ ] **Step 1: `include/mosa/runtime.hpp` の Debug `assert` 補強（`PB-m02`）と `src/machine/frames.hpp` の `Pick::Native` コメント更新（`PB-m03`）を行う**
  - `include/mosa/runtime.hpp:182-210` の上記 6 アクセサに `assert` を追加する（`frame_cut` は Task 4 で対応済み）。
  - `src/machine/frames.hpp:82-83` の `Pick::Native` コメントを「選択点作成時に定義先 `PredKey` を `pred_*` に刻印し、`detach_native`（`hold_alternatives`）前は `cursor == kNoClause` かつ `scan_log` 未登録であることで節走査から除外する」現設計に合わせて更新する。

- [ ] **Step 2: Release ビルドと Debug+ASan 全スイート（187 テスト＋準拠スイート）を流して新規 `assert` に違反が一切ないことを検証し、コード変更をコミットする**
  - Run:
    ```bash
    cmake --build --preset macos-clang
    cmake --build build-asan
    ctest --test-dir build-asan -j 4 --output-on-failure -E "^(mosac_(emit|build|run|dist|long|deep)_.*|mosac_(cache_reuse|internal_error|debug_trace|module_names|catalog_names)(_direct)?|mosac_(embed_root|heap_limit|installed_layout|interactive)|standalone_.*|diff_(tests_pl|conformance)|package_layout|mosatest_bench|manual_en_ja|mosa_std_binary|.*_scale|stack_deep_(write|read|builtins|collect)|machine_deep|bigint_limit|repl_heap)$" --no-tests=error
    ./build-asan/mosatest --suite tests/conformance
    ```
  - Expected: Debug+ASan CTest 全件 PASS、準拠スイート（ISO 2317/2334、library 600/605）PASS。
  - Commit:
    ```bash
    git add include/mosa/runtime.hpp src/machine/frames.hpp
    git commit -m "[保守] PB-m02・PB-m03: runtime.hpp アクセサの Debug assert 補強と Pick::Native コメントを現設計へ同期（ASan 全通過）"
    ```

- [ ] **Step 3: Release 全テスト・`MOSA_WERROR=1` 差分テスト・`MOSA_GC_STRESS=1`・行数規約・バッジ不変の全退行ゲートを実行する**
  - Run:
    ```bash
    ctest --preset macos-clang -LE diff
    MOSA_WERROR=1 ctest --preset macos-clang -L diff -V --no-tests=error
    ./build/mosatest --suite tests/conformance
    MOSA_WERROR=1 ./build/mosac build tests/mosac/hello.pl -o tests/tmp/hello-review --cxx clang++ && ./tests/tmp/hello-review && rm -f tests/tmp/hello-review
    MOSA_GC_STRESS=1 ctest --preset macos-clang -R "^(native_test|native_reg_test|native_tail_test|codegen_test|debugger_test|debugger_abort_test)$" --no-tests=error
    wc -l src/machine/native.cpp src/machine/native_library.cpp src/builtins/cleanup.cpp src/machine/engine.cpp src/machine/load_use.cpp src/machine/frames.hpp include/mosa/runtime.hpp tests/cpp/native_test.cpp tests/cpp/native_reg_test.cpp tests/cpp/native_tail_test.cpp
    git diff --exit-code -- docs/conformance.json docs/conformance-library.json docs/agreement.json docs/conformance.md docs/agreement.md
    ```
  - Expected:
    - Release CTest 全件・`MOSA_WERROR=1` 差分テスト（`7,416/7,416`）・準拠スイート・単独ビルド・`MOSA_GC_STRESS=1` がすべて PASS。
    - 変更した全ファイルが 800 行以内、変更・追加した全関数が 60 行以内。
    - 生成バッジ／レポートに意図しない差分なし。

- [ ] **Step 4: `docs/review-2026-12-10.{md,ja.md}` の全 8 項目を確定コミットハッシュ付き `done (<commit>)` に更新し、`docs/STATUS.md` を完了状態にしてコミットする**
  - `git log --oneline -8` で Tasks 1–6 および Task 7 Step 2 の 7 コミットハッシュ（8 桁）を確認し、`docs/review-2026-12-10.md` と `docs/review-2026-12-10.ja.md` の Summary table および各詳細節の `Status` / `状態` を `done (<commit>)` に更新する（過去の `docs/review-*.{md,ja.md}` の慣例に従い、閲覧用の未追跡ファイル `docs/review-2026-12-10.html` は追跡対象に含めない）。
  - `docs/STATUS.md` の `In progress` を `none.`、`Last done` を `Phase B 2026-12-10 pre-merge review fixes (PB-I01..I04, PB-m01..m04; ADR 0031).` に更新し、15 行以内・各行 100 字前後であることを確認する。
  - Commit:
    ```bash
    git add docs/review-2026-12-10.md docs/review-2026-12-10.ja.md docs/superpowers/plans/2026-12-10-phase-b-review-fixes.md docs/STATUS.md
    git commit -m "[保守] 2026-12-10 Phase B レビュー指摘全 8 件の完了記録と STATUS.md を同期（全 292 テスト・ASan・WERROR diff 7416 通過）"
    ```
