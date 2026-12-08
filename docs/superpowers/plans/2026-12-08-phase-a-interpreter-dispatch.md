# Phase A: `mosa` インタプリタ高速化（`run_builtin` O(1) 振り分け + `embody_leaf` 脱 `std::vector`） Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `mosa` インタプリタの毎ゴール実行時に発生している 2 つの定数倍ボトルネック（`run_builtin` の約 30 関数・約 130 回の文字列比較連鎖と、`embody_leaf` の毎回の `std::vector<Cell>` 動的確保）を、セマンティクス・ヒープ割り当て順序・GC 安全性を一切変えずに除去する。

**Architecture:**
- `Machine::Impl` 初期化時に全組み込み述語名（`kBuiltins` 170 個 + `call/1..8` + `halt/0..1`）と `"^^"`・`":-"` を事前 `intern` し、`atom_id` で直接引ける 2 段フラット索引 `BuiltinTable`（1 行 12 バイト × 約 140 行 ≈ 1.7 KiB、アリティ `0..8`）を構築する。一般の利用者述語（`goal.name >= rows.size()`）は配列参照すら行わない整数比較 1 回で即 `false` を返して `enter_user` へ直行し、組み込みヒット時も `.rodata` 上の関数ポインタ配列 `kBuiltinHandlers` から対象ハンドラへ O(1) で直行する（ホットな算術・型検査・順序・項操作・リスト・制御・アトム組込は述語別の個別ハンドラへ直結して内部の文字列比較もゼロにする）。
- `embody_leaf` は `arity <= 16`（`kInlineGoalArgs = 16`）のゴールについてスタック上の `std::array<Cell, 16>` に左から順へ全引数を `materialize` した後に `allocate_words(kFrameHead + count)` でゴール枠を確保・書き込みすることで動的確保をゼロにし、`arity > 16` のみ `std::vector<Cell>` にフォールバックする。`Cell` 表現・IR・ゴール枠レイアウト・GC ルート・公開 API は不変のため新規 ADR は不要（Phase B で ADR 0031 を起草する）。

**Tech Stack:** C++20 標準ライブラリ、CMake 3.25+、テストは `tests/cpp/harness.hpp`（`mosa_test::check`）と `mosatest`（`tests/pl/`、`--suite`、`--diff`、`--manual`、`--bench`）および `tools/bench_compare.sh`。

**Spec:** `AGENTS.md`、`docs/SPEC.md` 第 6 節・第 8 節、`docs/adr/0010-gc-heap-growth.md`（GC 安全点・極小ヒープ上限）、`docs/adr/0011-bounded-native-stack.md`（1 MiB 小スタック制約）、`docs/adr/0022-shared-asserted-terms.md`（`SharedTable` / `SharedMemo`）、`docs/adr/0028-debugger-box.md`（`run_boxed` と `$once`/`$not`）。

## Global Constraints

- **1 フェーズ 1 ブランチ・1 セッション**: Phase A はワークツリー `.worktrees/phase-a-interpreter`（ブランチ `phase-a-interpreter`）のみで完結させ、Phase B の要素（`mosac` レジスタ渡し・ADR 0031）には一切手を付けない。
- 依存は C++20 標準ライブラリと CMake 3.25 以上のみ（外部依存禁止）。`-Wall -Wextra -Wpedantic -Werror`（MSVC `/W4 /WX`）および生成コードの `MOSA_WERROR=1` で警告ゼロを厳守する。
- 生の `new`/`delete`（大域 `operator new` を置き換える単体テスト実行ファイルを除く）、`reinterpret_cast`、C 配列、マクロ、コンパイラ拡張は禁止。1 関数 60 行以内、1 ファイル 800 行以内とする（701 行の `src/machine/engine.cpp` は膨らませず、組み込み表とディスパッチを `src/machine/builtin_table.hpp` / `src/machine/builtin_dispatch.cpp` へ分離する）。
- コードコメントとコミットメッセージは日本語（なぜこの順序・方法かを説明する）。ドキュメントは英語正本＋`*.ja.md` 同時更新、`docs/STATUS.md`（15 行以内・各行 100 字前後）と `docs/open-items.md` は英語のみ。`docs/bench.json`・`docs/conformance*.json`・`docs/agreement.{md,json}` はツール生成出力のみとし手編集しない。
- 既存テストを一切弱めない。一時ファイルは `tests/tmp/` 配下のみに作る。`tests/pl/` を変更するタスクでは `ctest --preset macos-clang -L diff` を通して `docs/agreement.md`・`docs/agreement.json` を同じコミットに含める。
- 各タスク開始時に `docs/STATUS.md` の `In progress` を更新し、各タスク終了時にビルドとテストを通して `STATUS.md` を更新のうえ 1 論理単位 1 行の日本語コミットメッセージ（例: `[保守] run_builtin を事前 intern 表で O(1) 振り分け化（builtin_dispatch・ctest 全通過）`）でコミットする。

## Review Focus

1. **`suite_super`（`^^/1`）の非組込性と `Skip` フォールスルー**：`^^/1` は `run_builtin` でフックされるが `is_builtin_procedure` と `builtin_procedures()` には含まれず、`suite_super == nullptr` または `SuiteSuper::Skip` のときは利用者定義の `'^^'/1` へフォールスルーし、`predicate_property('^^'(_), built_in)` は失敗し `assertz('^^'(ok))` は許可される（Task 1 `builtin_dispatch_test.cpp`、`tests/pl/database.pl`）。
2. **制御構文 6 種（`catch/3`, `throw/1`, `,/2`, `;/2`, `->/2`, `*->/2`）・`:-/1,2`・組込同名異アリティ述語の境界**：制御構文 6 種は `is_builtin_procedure == true` かつ `run_builtin` の `slot == 0`、`:-/1,2` は `neck_static == true` かつ `is_builtin_procedure == false`、`call/0`・`call/9`・`halt/2`・`length/3`・`is/3` 等は `is_builtin_procedure == false` で利用者述語として定義・呼び出しできる（Task 1 `builtin_dispatch_test.cpp`、`tests/pl/control.pl`）。
3. **`$once/1`・`$not/1` を含む `$...` 内部組込全 9 種の個別直結時のエラー文脈とデバッガ不可視性**：個別ハンドラ化しても `$once/1` と `$not/1` はエラー送出時に公開名 `once/1`・`(\+)/1` の文脈（`named_as`）で例外を投げ、全 9 種の `$...` 内部組込（`$call_cleanup/2`, `$format_float/4`, `$stream_column/2`, `$format_radix/4`, `$dcg_translate/2`, `$upcase_atom/2`, `$char_width/2`, `$once/1`, `$not/1`）が漏れなく動作する（Task 1・Task 2 `builtin_dispatch_test.cpp`、`tests/pl/control.pl`）。
4. **`embody_leaf` の `arity = 16 / 17` 境界でのヒープ割り当て順序（変数の標準順序 `@<`）と `ADR 0022` `SharedTable` 共有同一性**：`arity = 0, 1, 16, 17, 32` のすべてで `allocate_words` より前に左から全引数を `materialize` するため匿名変数のヒープ番地昇順（`A1 @< A2 @< ...`）が保たれ、`assertz` 節の共有複合項は 16 引数・17 引数ゴールでも同一枠内で 1 度だけ実体化され `MOSA_GC_STRESS=1` 下でも壊れない（Task 3 `embody_alloc_test.cpp`、`tests/pl/control.pl`）。
5. **`embody_leaf` のゼロアロケーション保証・極小ヒープ上限下での `ResourceLimit("heap_limit")` 例外安全性・評価順罠**：葉引数を持つ `arity = 0, 1, 16` の `embody_leaf` は大域 `operator new` を 1 度も呼ばず（GCC/MSVC の関数引数評価順で文字列結合の確保を混ぜないよう計測値を先に確定させる）、また引数 `materialize` 途中や枠確保で `heap_limit` に達しても未初期化セルを読まず安全に停止して次クエリを実行できる（Task 3 `embody_alloc_test.cpp`）。

---

### Task 1: `BuiltinTable` と `builtin_dispatch.cpp` の導入による `run_builtin`・`is_builtin_procedure` の O(1) テーブル化

**Files:**
- Create: `src/machine/builtin_table.hpp`
- Create: `src/machine/builtin_dispatch.cpp`
- Modify: `CMakeLists.txt`
- Modify: `src/machine/internal.hpp`
- Modify: `src/machine/engine.cpp`
- Create: `tests/cpp/builtin_dispatch_test.cpp`
- Modify: `tests/tests.cmake`
- Modify: `tests/pl/control.pl`, `tests/pl/database.pl`
- Regenerate: `docs/agreement.md`, `docs/agreement.json`
- Modify: `docs/STATUS.md`
- Track: `docs/superpowers/plans/2026-12-08-phase-a-interpreter-dispatch.md`

**Interfaces:**
- Produces（`src/machine/builtin_table.hpp`）:
  ```cpp
  namespace mosa {

  struct Goal;

  using BuiltinFn = bool (*)(Machine::Impl& machine, const Goal& goal);
  inline constexpr std::uint16_t kBuiltinArityCap = 9;  // arity 0..8 (kCallArityMax + 1)

  struct BuiltinAtomRow {
    std::array<std::uint8_t, kBuiltinArityCap> slot{};
    std::uint16_t proc_mask = 0;
  };

  struct BuiltinTable {
    std::vector<BuiltinAtomRow> rows;
    std::uint32_t neck_atom = 0;
  };

  void init_builtins(Machine::Impl& machine);

  }  // namespace mosa
  ```
- Modifies（`src/machine/internal.hpp`）:
  - `builtin_table.hpp` を include し、`static_assert(kBuiltinArityCap == kCallArityMax + 1);` を置く。
  - `Machine::Impl` に `BuiltinTable builtins;` を持たせ、`Impl(std::size_t limit)` 内の `install_modules(*this);` の直後に `init_builtins(*this);` を呼ぶ。
  - `is_builtin_procedure`、`builtin_procedures`、`neck_static`、`run_builtin` の公開シグネチャは既存のままとし、実装を `src/machine/builtin_dispatch.cpp` へ移す。

- [ ] **Step 1: `STATUS.md` を更新し、失敗する単体テスト `tests/cpp/builtin_dispatch_test.cpp` と Prolog テストを書く（Review Focus 1–3）**
  - `docs/STATUS.md` の `In progress` を `Phase A Task 1 (O(1) builtin dispatch table)` に更新する。
  - `tests/tests.cmake` に `builtin_dispatch_test`（`target_include_directories(builtin_dispatch_test PRIVATE tests/cpp src)`、`target_link_libraries(builtin_dispatch_test PRIVATE mosa_lib)`、`ENVIRONMENT "MOSA_LIB=${CMAKE_SOURCE_DIR}/lib"`）を追加する。
  - `tests/cpp/builtin_dispatch_test.cpp` に以下の検査を書く：
    - `check_table_completeness`: `builtin_procedures()` がちょうど 180 個（`kBuiltins` 170 + `call/1..8` + `halt/0..1`）を返し、全要素について `id = impl.atoms.intern(item.name)` が `id < impl.builtins.rows.size()` かつ `is_builtin_procedure(impl, id, item.arity) == true` であること。制御構文 6 種（`catch/3`, `throw/1`, `,/2`, `;/2`, `->/2`, `*->/2`）は `slot[arity] == 0`、残り 174 個はすべて `slot[arity] != 0` であること。
    - `check_non_builtins_and_neck`（Review Focus 2）: `:-/1,2` は `neck_static == true` かつ `is_builtin_procedure == false`（`:-/0,3` は両方 `false`）。`call/0`, `call/9`, `halt/2`, `length/3`, `is/3`, `true/1` および新規 intern した利用者アトム `user_fast_pred`（`id >= impl.builtins.rows.size()`）の全アリティ `0..10` で `is_builtin_procedure == false` かつダミー `Goal` に対する `run_builtin == false` であること。
    - `check_suite_super_hook`（Review Focus 1）: `"^^"` アトムは `id < impl.builtins.rows.size()` かつ `rows[id].slot[1] != 0` だが `is_builtin_procedure(impl, id, 1) == false` であること。`suite_super == nullptr` の通常 `Machine` では利用者節 `'^^'(hello).` を `load_program` して `'^^'(X)` が `X = hello` で成功し、`suite_super` コールバックを設定した状態では `SuiteSuper::Ok` で成功・`SuiteSuper::No` で失敗・`SuiteSuper::Skip` で利用者節 `'^^'(hello)` へフォールスルーすること。
    - `check_internal_dollar_builtins`（Review Focus 3）: `$call_cleanup/2`, `$format_float/4`, `$stream_column/2`, `$format_radix/4`, `$dcg_translate/2`, `$upcase_atom/2`, `$char_width/2`, `$once/1`, `$not/1` の全 9 種が `is_builtin_procedure == true` かつ `slot[arity] != 0` で実際にクエリ実行できること。
  - `tests/pl/database.pl` に `predicate_property('^^'(_), built_in)` が `fail` し、`assertz('^^'(phase_a_ok)), retract('^^'(phase_a_ok))` が `true` になるテスト行を 2 行追加する。
  - `tests/pl/control.pl` に利用者定義の `call/9` と `length/3` を定義して呼び出せるテスト行を追加する。

- [ ] **Step 2: ビルドして失敗（赤）を確認する**
  - Run: `cmake --build .worktrees/phase-a-interpreter/build --target builtin_dispatch_test`
  - Expected: `builtin_table.hpp` および `Impl::builtins` が未定義のためコンパイルエラーで FAIL する。

- [ ] **Step 3: `src/machine/builtin_table.hpp` と `src/machine/builtin_dispatch.cpp` を実装し、`engine.cpp`・`internal.hpp`・`CMakeLists.txt` を接続する**
  - `src/machine/builtin_dispatch.cpp`：
    - `=/2`, `\=/2`, `true/0`, `fail/0`（`false/0` 共用）, `!/0`, `run_suite_super` の小関数（各 20 行以内）と、`kBuiltinHandlers` 配列（添字 `0` は `nullptr`、添字 `1..N` は上記基本ハンドラ＋既存の `run_consult`, `run_load_goal`, `run_phrase`, `run_subsumes_term`, `run_dcg_translate`, `run_qualify`, `run_types`, `run_order`, `run_terms`, `run_control`, `run_arith`, `run_atoms`, `run_flags`, `run_statistics`, `run_debugger`, `run_database`, `run_module_prop`, `run_module_goal`, `run_lists`, `run_format_float`, `run_format_support`, `run_case`, `run_char_width`, `run_solutions`, `run_streams`, `run_char_io`, `run_byte_io`, `run_with_output`, `run_write`, `run_read`, `run_operators`, `run_term_text`, `run_global_vars`, `run_cleanup`）を定義し、`static_assert(kBuiltinHandlers.size() <= 256);` を置く。
    - 単一の `constexpr` 仕様配列 `kBuiltinSpecs`（`{name, arity, handler_id, is_proc}`：全 170 個の旧 `kBuiltins` エントリ + `call/1..8` + `halt/0..1` + `{"^^", 1, kSuiteSuperId, false}`）から `init_builtins`・`builtin_procedures()` を駆動する。
    - `init_builtins(Impl& machine)`：`machine.builtins.neck_atom = machine.atoms.intern(":-");` を登録し、`kBuiltinSpecs` を走査して `atoms.intern(spec.name)` を行い `rows` を必要サイズへ `resize` して `slot[spec.arity] = spec.handler_id` と `if (spec.is_proc) proc_mask |= (1u << spec.arity)` を設定する。
    - `run_builtin`、`is_builtin_procedure`、`neck_static` を `machine.builtins` の O(1) 参照で実装する。
  - `src/machine/engine.cpp`：旧 `kBuiltins`・`kHaltArityMax`・`run_suite_super`・`neck_static`・`is_builtin_procedure`・`builtin_procedures`・`run_builtin` を削除する（701 行 → 約 500 行）。
  - `CMakeLists.txt`：`mosa_lib` のソース一覧に `src/machine/builtin_dispatch.cpp` を追加する。

- [ ] **Step 4: テスト・差分テスト・マニュアル表照合を実行して通過（緑）を確認する**
  - Run（ワークツリー `.worktrees/phase-a-interpreter` にて）:
    ```bash
    cmake --build build
    ./build/builtin_dispatch_test
    ctest --test-dir build -R "^(machine|suite_super_test|manual_lists|prolog_tests|diff_tests_pl)$" --output-on-failure
    ./build/mosatest --manual docs/manual --all-tables
    ```
  - Expected: すべて PASS（`manual_lists` と `--manual --all-tables` で組込一覧の過不足ゼロも検証される）。`STATUS.md` の `In progress` を Task 2 に更新する。

- [ ] **Step 5: Commit**
  ```bash
  git add docs/superpowers/plans/2026-12-08-phase-a-interpreter-dispatch.md \
    CMakeLists.txt src/machine/builtin_table.hpp src/machine/builtin_dispatch.cpp \
    src/machine/internal.hpp src/machine/engine.cpp \
    tests/tests.cmake tests/cpp/builtin_dispatch_test.cpp \
    tests/pl/control.pl tests/pl/database.pl \
    docs/agreement.md docs/agreement.json docs/STATUS.md
  git commit -m "[保守] run_builtin と is_builtin_procedure を事前 intern 表で O(1) 振り分け化（builtin_dispatch・manual・diff 通過）"
  ```

---

### Task 2: ホット組込述語の個別ハンドラ直結（組込内部の `atoms.name()` 文字列比較の除去）

**Files:**
- Modify: `src/machine/builtin_api.hpp`
- Modify: `src/machine/builtin_dispatch.cpp`
- Modify: `src/builtins/arith.cpp`
- Modify: `src/builtins/types.cpp`
- Modify: `src/builtins/order.cpp`
- Modify: `src/builtins/terms.cpp`
- Modify: `src/builtins/lists.cpp`
- Modify: `src/builtins/control.cpp`
- Modify: `src/builtins/atoms.cpp`, `src/builtins/atoms_number.cpp`
- Modify: `src/builtins/case.cpp`, `src/builtins/char_width.cpp`, `src/builtins/format_float.cpp`, `src/builtins/term_text.cpp`, `src/builtins/write_capture.cpp`, `src/module/qualify.cpp`
- Modify: `tests/cpp/builtin_dispatch_test.cpp`, `tests/pl/control.pl`
- Regenerate: `docs/agreement.md`, `docs/agreement.json`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Produces（`src/machine/builtin_api.hpp` に追加する `BuiltinFn` 互換の個別エントリ、すべて `[[nodiscard]] bool builtin_*(Impl& machine, const Goal& goal);`）:
  - `arith.cpp`（7 個）: `builtin_is`, `builtin_arith_eq`, `builtin_arith_ne`, `builtin_arith_lt`, `builtin_arith_le`, `builtin_arith_gt`, `builtin_arith_ge`
  - `types.cpp`（13 個）: `builtin_var`, `builtin_nonvar`, `builtin_atom`, `builtin_integer`, `builtin_float`, `builtin_atomic`, `builtin_compound`, `builtin_number`, `builtin_callable`, `builtin_ground`, `builtin_acyclic_term`, `builtin_is_list`, `builtin_unify_occurs`
  - `order.cpp`（7 個）: `builtin_term_lt`, `builtin_term_le`, `builtin_term_eq`, `builtin_term_ge`, `builtin_term_gt`, `builtin_term_ne`, `builtin_compare`
  - `terms.cpp`（6 個）: `builtin_functor`, `builtin_arg`, `builtin_univ`, `builtin_copy_term`, `builtin_term_variables`, `builtin_numbervars`
  - `lists.cpp`（4 個）: `builtin_length`, `builtin_sort`, `builtin_sort4`, `builtin_keysort`
  - `control.cpp`（9 個）: `builtin_call`, `builtin_not`, `builtin_once`, `builtin_repeat`, `builtin_forall`, `builtin_if`, `builtin_halt`, `builtin_dollar_once`, `builtin_dollar_not`
  - `atoms.cpp` / `atoms_number.cpp`（9 個）: `builtin_atom_length`, `builtin_atom_concat`, `builtin_sub_atom`, `builtin_atom_chars`, `builtin_atom_codes`, `builtin_char_code`, `builtin_number_chars`, `builtin_number_codes`, `builtin_atom_number`

- [ ] **Step 1: 失敗する単体テストとエラー文脈テストを追加する（Review Focus 3）**
  - `tests/cpp/builtin_dispatch_test.cpp` に `check_direct_handlers` を追加する：
    - 上記 55 個の個別 `builtin_*` シンボルおよび単機能直結組込（`run_phrase`, `run_subsumes_term`, `run_dcg_translate`, `run_format_float`, `run_case`, `run_char_width`, `run_term_text`, `run_with_output`, `run_qualify`）について、同じカテゴリ内の異なる述語（例: `is/2` と `=:=/2` と `=\=/2`、`var/1` と `integer/1`、`sort/2` と `keysort/2`、`number_chars/2` と `number_codes/2`、`$once/1` と `$not/1`）が異なる `slot` ハンドラ番号に割り当てられていることを検証する。
  - `tests/pl/control.pl`（Review Focus 3）に、`$once(_)` と `$not(_)` が `error(instantiation_error, context(PI, _))` を投げたときの `PI` が内部名ではなく `once/1` と `(\+)/1` になること、および `$once(1)` と `$not(1)` の `PI` も `once/1` と `(\+)/1` になるテスト行を追加する。

- [ ] **Step 2: ビルドして失敗（赤）を確認する**
  - Run: `cmake --build .worktrees/phase-a-interpreter/build --target builtin_dispatch_test`
  - Expected: `builtin_is` 等の個別ハンドラが未宣言・未登録のため FAIL する。

- [ ] **Step 3: 7 カテゴリの個別 `builtin_*` ハンドラを実装し、`builtin_dispatch.cpp` の `kBuiltinHandlers`・`kBuiltinSpecs` に直結する**
  - 各 `.cpp` ファイルでは既存の内部 `static` 実装関数（`run_functor`, `run_sort`, `run_call`, `run_once`, `ordered` 等）をそのまま呼び出す 3〜10 行の薄いラッパーとして `builtin_*` を定義し、ハンドラ内で `machine.atoms.name(goal.name)` を一切呼ばないようにする（全関数 60 行以内・全ファイル 800 行以内を確認）。
  - `control.cpp` の `builtin_dollar_once` と `builtin_dollar_not` は従来通り `named_as(machine, goal, "once")` / `named_as(machine, goal, "\\+")` を通してエラー文脈を維持する。
  - `atoms_number.cpp` の `run_number_atoms(Impl&, const Goal&, bool codes)` は `bool codes` を引数で受け取り、`builtin_number_chars`（`false`）と `builtin_number_codes`（`true`）から文字列比較なしで直接呼ぶ。
  - `qualify.cpp` の `run_qualify` 先頭の冗長な `machine.atoms.name(goal.name) != ":"`、および単機能ファイル（`case.cpp`, `char_width.cpp`, `format_float.cpp`, `term_text.cpp`, `write_capture.cpp`）先頭の冗長な `atoms.name` 比較も除去する（念のため `goal.arity` アサートまたはガードのみ残す）。
  - 使われなくなった旧ディスパッチ関数（`run_arith`, `run_types`, `run_order`, `run_terms`, `run_lists`, `run_control`, `run_atoms`）は、他所からの呼び出しが 0 件であることを確認したうえで削除してデッドコードを残さない。

- [ ] **Step 4: テストと差分テストを実行して通過（緑）を確認する**
  - Run:
    ```bash
    cmake --build build
    ./build/builtin_dispatch_test
    ctest --test-dir build -R "^(machine|debugger|prolog_tests|diff_tests_pl)$" --output-on-failure
    ```
  - Expected: すべて PASS。`STATUS.md` の `In progress` を Task 3 に更新する。

- [ ] **Step 5: Commit**
  ```bash
  git add src/machine/builtin_api.hpp src/machine/builtin_dispatch.cpp \
    src/builtins/arith.cpp src/builtins/types.cpp src/builtins/order.cpp \
    src/builtins/terms.cpp src/builtins/lists.cpp src/builtins/control.cpp \
    src/builtins/atoms.cpp src/builtins/atoms_number.cpp \
    src/builtins/case.cpp src/builtins/char_width.cpp src/builtins/format_float.cpp \
    src/builtins/term_text.cpp src/builtins/write_capture.cpp src/module/qualify.cpp \
    tests/cpp/builtin_dispatch_test.cpp tests/pl/control.pl \
    docs/agreement.md docs/agreement.json docs/STATUS.md
  git commit -m "[保守] ホット組込述語を個別ハンドラへ直結し組込内部の文字列比較を除去（builtin_dispatch・prolog_tests・diff 通過）"
  ```

---

### Task 3: `embody_leaf` の脱 `std::vector`（`arity <= 16` スタック固定長配列化 + `> 16` フォールバック）

**Files:**
- Modify: `src/machine/internal.hpp`
- Modify: `src/machine/engine.cpp`
- Create: `tests/cpp/embody_alloc_test.cpp`
- Modify: `tests/tests.cmake`
- Modify: `tests/pl/control.pl`
- Regenerate: `docs/agreement.md`, `docs/agreement.json`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Produces（`src/machine/internal.hpp`）:
  ```cpp
  // embody_leaf が動的確保なしでスタック上に並べる引数の上限。超えたゴールだけ std::vector に逃がす。
  inline constexpr std::size_t kInlineGoalArgs = 16;
  ```
- Modifies（`src/machine/engine.cpp`）:
  - `embody_leaf(Impl& machine, const IrTerm& goal, std::uint64_t cont, std::size_t cut, const std::vector<Cell>& cells, std::uint32_t module, const SharedTable* shared)`（シグネチャ不変、内部で `write_goal_frame` と `materialize_goal_args` を使い 1 関数 60 行以内）。

- [ ] **Step 1: ゼロアロケーションと境界条件を検証する失敗テスト `tests/cpp/embody_alloc_test.cpp` と Prolog テストを書く（Review Focus 4–5）**
  - `tests/tests.cmake` に `atom_alloc_test`・`ir_release_test` と同一形式で `embody_alloc_test`（`target_include_directories(embody_alloc_test PRIVATE tests/cpp src)`、`target_link_libraries(embody_alloc_test PRIVATE mosa_lib)`、`add_test(NAME embody_alloc ...)`）を追加する。
  - `tests/cpp/embody_alloc_test.cpp`（`tests/cpp/ir_release_test.cpp` と同じく大域 `operator new` / `operator delete` で確保回数 `g_news` と未解放数 `g_live` を計測する。GCC/MSVC の引数評価順罠を避けるため、必ず文字列構築の前に `const std::size_t news = g_news - before;` を確定させる）：
    - `check_zero_alloc_up_to_16`（Review Focus 5）：変数・アトム・小整数・匿名の葉引数を持つ `arity = 0`（`IrTag::Atom`）および `arity = 1, 2, 8, 16`（`IrTag::Fun`）の `IrTerm` に対して `embody_leaf` を呼び、`news == 0` であり、返ったゴール枠のヘッダ 4 語と全引数セルが期待通りであることを検証する。
    - `check_fallback_above_16_and_order`（Review Focus 4）：`arity = 17` と `arity = 32` で全引数を `IrTag::Anon` にした `embody_leaf` を呼び、`news == 1` かつ終了後にフォールバックバッファが解放されること、さらに生成された全引数 `arg(0) .. arg(arity - 1)` が未束縛 `Tag::Ref` でヒープ番地が厳密に単調増加（`compare_cells(impl, arg(i), arg(i + 1)) < 0`）し、かつ最後の引数番地がゴール枠先頭 `impl.heap.data() + at` より小さい（＝必ず `allocate_words` より前に全引数が `materialize` されている）ことを検証する。
    - `check_shared_terms_across_boundary`（Review Focus 4）：`compile_asserted` で引数間に同じ複合項 `f(g(1, 2), h(3, 4))` を複数回持つ 16 引数節と 17 引数節を作り、`embody_leaf(..., clause.shared.get())` で組んだ枠の共有引数どうしが同一の `Cell::raw()` を指すこと、および `MOSA_GC_STRESS` 相当で直後に `collect_garbage(impl)`（`impl.ip = at`）を走らせても全引数の構造と共有が保たれることを検証する。
    - `check_heap_limit_safety`（Review Focus 5）：小さな上限 `Machine::create(64)` で複合項引数の `materialize` 途中、および `allocate_words(kFrameHead + count)` 直前に `ResourceLimit("heap_limit")` が送出される `arity = 16` と `arity = 17` の両ケースで、例外を捕捉して `drop_run(impl)` した後に通常のクエリ `X is 1 + 1` が正常に成功することを検証する。
  - `tests/pl/control.pl` に 16 引数・17 引数・20 引数の利用者述語呼び出し（静的節、および `assertz` した共有複合項＋匿名変数の標準順序 `A1 @< A2, A16 @< A17` 検査）を追加する。

- [ ] **Step 2: テストをビルド・実行して失敗（赤）を確認する**
  - Run:
    ```bash
    cmake --build build --target embody_alloc_test
    ./build/embody_alloc_test
    ```
  - Expected: `arity = 1, 2, 8, 16` で現行の `std::vector<Cell>::reserve` が `operator new` を 1 回呼ぶため、`check_zero_alloc_up_to_16` が `news == 1` で FAIL する。

- [ ] **Step 3: `src/machine/engine.cpp` の `embody_leaf` を `std::array<Cell, kInlineGoalArgs>` + フォールバックで実装する**
  - `materialize_goal_args(Impl& machine, std::span<const IrTerm> terms, const std::vector<Cell>& cells, const SharedTable* shared, std::span<Cell> out)`：
    - `shared == nullptr` なら左から順に `out[i] = materialize(machine, terms[i], cells);`、非 null なら `SharedMemo memo{machine, *shared};` を 1 度だけ作って `out[i] = materialize(machine, terms[i], cells, memo);` を埋める。
  - `write_goal_frame(Impl& machine, std::uint32_t atom, std::uint32_t module, std::size_t cut, std::uint64_t cont, std::span<const Cell> args)`：
    - `const auto at = machine.heap.allocate_words(kFrameHead + args.size());` で確保し、ヘッダ 4 語と引数 `args.size()` 語を書き込んで `at` を返す。
  - `embody_leaf`：
    - `if (goal.tag == IrTag::Atom || goal.args.empty()) return write_goal_frame(machine, goal.atom, module, cut, cont, {});`
    - `goal.args.size() <= kInlineGoalArgs` なら `std::array<Cell, kInlineGoalArgs> local;` の先頭 `count` 要素を `materialize_goal_args` で埋めて `write_goal_frame` に渡す。
    - `goal.args.size() > kInlineGoalArgs` なら `std::vector<Cell> overflow(goal.args.size());` を `materialize_goal_args` で埋めて `write_goal_frame` に渡す。

- [ ] **Step 4: テストと差分テストを実行して通過（緑）を確認する**
  - Run:
    ```bash
    cmake --build build
    ./build/embody_alloc_test
    ctest --test-dir build -R "^(embody_alloc|builtin_dispatch|assert_shared|gc|prolog_tests|diff_tests_pl)$" --output-on-failure
    ```
  - Expected: `embody_alloc_test` が `news == 0` で PASS し、関連テスト・差分テストもすべて PASS。`STATUS.md` の `In progress` を Task 4 に更新する。

- [ ] **Step 5: Commit**
  ```bash
  git add src/machine/internal.hpp src/machine/engine.cpp \
    tests/tests.cmake tests/cpp/embody_alloc_test.cpp tests/pl/control.pl \
    docs/agreement.md docs/agreement.json docs/STATUS.md
  git commit -m "[保守] embody_leaf の 16 引数以下をスタック配列化し動的確保を除去（embody_alloc・assert_shared・diff 通過）"
  ```

---

### Task 4: 全ゲート検証（`MOSA_GC_STRESS`・ASan/UBSan・`--suite`・`--diff`）とベンチマーク 7 本計測・文書更新

**Files:**
- Regenerate: `docs/bench.json`
- Modify: `docs/bench.md`, `docs/bench.ja.md`
- Modify: `README.md`, `README.ja.md`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Consumes: Tasks 1–3 の全変更。
- Produces: 更新済みのベンチマーク実測値（`docs/bench.json`, `docs/bench.md`, `docs/bench.ja.md`, `README.md`, `README.ja.md`）と完了状態の `docs/STATUS.md`。

- [ ] **Step 1: Release 全 CTest と `MOSA_WERROR=1` 差分テスト・準拠スイート・マニュアル検査を実行する**
  - Run（ワークツリー `.worktrees/phase-a-interpreter` にて）:
    ```bash
    cmake --build build
    ctest --preset macos-clang
    MOSA_WERROR=1 ./build/mosatest --diff tests/pl
    MOSA_WERROR=1 ./build/mosatest --diff tests/conformance
    ./build/mosatest --suite tests/conformance
    ./build/mosatest --manual docs/manual --all-tables
    git diff --exit-code -- docs/conformance.json docs/conformance-library.json docs/conformance.md
    ```
  - Expected: 全テスト PASS（`small_stack.cmake` が `ulimit -s 1024` を呼ぶ 9 本を含む全 289 テスト通過）、`--diff` 両スイートで不一致 0、ISO 2317/2334 (99.3%)・library 600/605 (99.2%) 維持、マニュアル 0 failed。

- [ ] **Step 2: `MOSA_GC_STRESS`（`N=1` および `N=1000`）検証を実行する**
  - Run（`.github/workflows/ci.yml` の `linux-gc-stress` と同一の 2 段階ゲート）:
    ```bash
    MOSA_GC_STRESS=1 ctest --preset macos-clang -E "^(gc|heap_growth|mosac_heap_limit|state_limit|long_literal|mosac_long_list|machine_deep|stack_deep_write|stack_deep_builtins|stack_deep_collect|mosac_deep_collect|index_scale|write_scale|pred_scale|sub_atom_scale|term_scale|solutions_scale|debugger_scale|stdin_scale|goal_shared|assert_shared|stack_deep_read|mosac_deep_file|pair_limit)$|install|bench|package" --no-tests=error
    MOSA_GC_STRESS=1000 ctest --preset macos-clang -R "^(gc|heap_growth|mosac_heap_limit|state_limit|long_literal|mosac_long_list|machine_deep|stack_deep_collect|mosac_deep_collect|mosac_deep_file|goal_shared|assert_shared|pair_limit)$" --no-tests=error
    ```
  - Expected: 両段階とも 100% PASS。

- [ ] **Step 3: Debug + ASan/UBSan ビルドと検証を実行する**
  - Run（`build-asan` ディレクトリに Debug + `-fsanitize=address,undefined -fno-sanitize-recover=all` を構成。`embody_alloc` も既存の `atom_alloc`・`ir_release` と同じく ASan 下でそのまま実行する）:
    ```bash
    cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_CXX_COMPILER=clang++ \
      -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" \
      -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
    cmake --build build-asan
    ctest --test-dir build-asan -j 4 --output-on-failure -E "^(mosac_(emit|build|run|dist|long|deep)_.*|mosac_(cache_reuse|internal_error|debug_trace|module_names|catalog_names)(_direct)?|mosac_(embed_root|heap_limit|installed_layout|interactive)|standalone_.*|diff_(tests_pl|conformance)|package_layout|mosatest_bench|manual_en_ja|mosa_std_binary|.*_scale|stack_deep_(write|read|builtins|collect)|machine_deep|bigint_limit|repl_heap)$" --no-tests=error
    ./build-asan/mosatest --suite tests/conformance
    ```
  - Expected: メモリエラー・未定義動作ゼロで全件 PASS。

- [ ] **Step 4: ベンチマーク 7 本を再計測し、`docs/bench.{json,md,ja.md}`・`README.{md,ja.md}`・`docs/STATUS.md` を更新する**
  - Run（他プロセス負荷のない静かな状態で実行）:
    ```bash
    rm -f docs/bench.json
    for run in nrev:20000 queens:80 zebra:120 tak:100 deriv:30000 crypt:300 bigint:12; do
      LANG=C ./build/mosatest --bench bench/${run%%:*}.pl --count ${run#*:} --work tests/tmp/bench --report docs/bench.json
    done
    ./tools/bench_compare.sh
    ```
  - `docs/bench.md` と `docs/bench.ja.md` の「Main results / 主な結果」表、「Comparison with SWI-Prolog / SWI-Prolog との比較」表、および「Feature overhead summaries / 主な機能のオーバーヘッド」の箇条書きに Phase A（O(1) built-in dispatch + stack-allocated leaf goal arguments）の改善内容と実測値を日英一致で反映する。
  - `README.md` と `README.ja.md` の Performance 表（`mosa (ms)` 列等）および倍率記述を新しい実測値に同期させる。
  - `docs/STATUS.md` の `In progress` を `none`、`Last done` に Phase A 完了と代表的な改善幅、`Next` に Phase B（別ブランチで ADR 0031 起草から開始）を 15 行以内・各行 100 字前後で記載する。
  - Run（文書更新後の整合性確認）:
    ```bash
    ctest --test-dir build -R "^(bench_report|manual_|mosatest_bench)" --output-on-failure
    ./build/mosatest --manual docs/manual --all-tables
    ```
  - Expected: すべて PASS、`wc -l docs/STATUS.md` が 15 行以下。

- [ ] **Step 5: Commit**
  ```bash
  git add docs/bench.json docs/bench.md docs/bench.ja.md README.md README.ja.md docs/STATUS.md
  git commit -m "[保守] Phase A インタプリタ最適化後のベンチマーク実測値を docs/bench・README・STATUS に反映（全7本再計測・manual 通過）"
  ```
