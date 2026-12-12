[English](review-2026-12-12-phase-a-b-round5.md) | 日本語

# Phase A・Phase B の第 4 回レビュー後の修正および全体再レビュー、2026-12-12（第 5 回）

[review-2026-12-11-phase-a-b-round4.ja.md](review-2026-12-11-phase-a-b-round4.ja.md) 完了後に `main` へ入ったコミット群（`9719f694..9519a8c0`：`79b029cb`、`55c8238e`、`e24837df`、`ca885c1b`、`7ac5509f`、`9519a8c0`）および Phase A・Phase B 全体（`6d3e0116..9519a8c0`、全 113 ファイル）について、[ADR 0031](adr/0031-native-registers-and-tail-loop.ja.md)・[SPEC.ja.md](SPEC.ja.md) 第 6 節・[AGENTS.md](../AGENTS.md) に照らして実施した再レビュー記録。

- **判定**：**承認（`Approve`）**。Critical 0、Important 0、Minor 3（`AB6-m01`〜`AB6-m03`）。
- **確かめたこと**：
  - **Phase A（`e24837df` と全差分）**：`valid_builtin_specs()` のオープンアドレス FNV-1a 重複検査（`seen` 要素数 `2 * N = 362`、負荷率 `0.5`）は演算子優先順位・符号なし昇格・有界線形探査・衝突時の `(arity, name)` 厳密照合のいずれも健全である。組込手続き全 180 種、直結 `builtin_*` ハンドラ 61 個、非組込フック `^^/1`、`:-/1,2` の `neck_static`、内部組込 `$...` 9 種、および `embody_leaf` の 16 引数以下スタック配列化は、意味論・ヒープ割り当て順序・GC 安全性・`ResourceLimit("heap_limit")` 例外安全性を完全に保っている。
  - **Phase B（`ca885c1b`・`7ac5509f` と全差分）**：`emit_predicate` で述語単位に 1 度だけ `allow_tail_loop` を計算する変更は従来の末尾呼び出しごとの判定と論理的に同値であり、全呼び出し箇所で真偽値の反転もない。`attach_bundled_library` が `state.bundled == &unit` で不変の同梱 `UnitState` を再利用する変更も、`BundledLibrary` がプロセス寿命の `std::deque` 上で全文字列と表を深いコピーで所有し、`AtomTable` が `reject_load` を跨いで追記専用であり、`rollback_preds` が消去述語を `detach_native` したうえで再試行時の `attach_native_unit` が送受信 `NativeCall` を再解決するため安全である。
  - **Release / Debug + ASan/UBSan の実機テスト**：
    - Release（`build`）：コンパイラ警告 0 件、コア CTest 283/283 件通過（`diff` とレビューサンドボックスが `ulimit -s` を拒む小スタック系を除く）、スケールテスト 9/9 件通過、`MOSA_GC_STRESS=1` 単体テスト通過、`mosatest --diff tests/pl`（一致 4,223/4,223・違い 0 件）、`mosatest --suite tests/conformance`（ISO 2317/2334・ライブラリ 600/605）、`mosatest --manual docs/manual --all-tables`（検査 268 件・スキップ 40 件・失敗 0 件）。
    - Debug + ASan/UBSan（`build-asan`）：コンパイラ警告 0 件、対象 11 本（`builtin_dispatch`、`embody_alloc`、`native`、`native_reg`、`native_tail`、`native_reattach`、`codegen`、`choice_exit`、`portray_halt`、`debugger`、`diff_codegen_smoke`）すべて通過、ならびに主要 7 本と `diff_codegen_smoke` の `MOSA_GC_STRESS=1` 実行すべて通過。
  - **変異テストと生成コード確認**（確認後にソースを復元）：
    - `attach_unit` の送信側 `state.calls` 解決ループ（`src/machine/native.cpp:185-190`）を無効化すると、`AB6-m02` 適用後の `native_reattach` が初回アタッチ・再利用 `UnitState` 再試行の双方で失敗して検出できることを確認した。
    - `AB6-m01` 適用後の `diff_codegen_smoke` が生成した `u0_0.cpp` に `rt::push_soft`、`rt::soft_commit`、および `sm_choice`・`sm_meta_choice`・`sm_keyed`・`sm_soft` の `kCalls` エントリが直接出力されることを確認した。
  - **`AGENTS.md` 規約の機械検査**：全変更ファイルで 800 行超え 0 件、60 行超え関数 0 件、禁止構文 0 件、日英対訳ペア同期、ADR 0031 各節 3 行以内、`STATUS.md` 15 行以内を確認した。

## 一覧

| ID | フェーズ | 重大度 | 項目 | 場所 | 状態 |
| --- | --- | --- | --- | --- | --- |
| AB6-m01 | Phase B | Minor | `diff_codegen_smoke` が `findall/3` にゴールをデータ項渡ししており、生成コードの `push_soft`/`soft_commit` と `prefers_heap` 直接 `call_goal` 経路を通らない | `tests/mosac/diff_smoke/smoke.pl:32-53` | done (`15057310`) |
| AB6-m02 | Phase B | Minor | 同梱単位再利用テストの送信側 `calls` が空で、再利用 `UnitState` 自身の送信 `state.calls` クリアと再結合を検証していない | `tests/cpp/native_reattach_test.cpp:84-158` | done (`f7478b4f`) |
| AB6-m03 | Phase A/B | Minor | コミット `e24837df..9519a8c0` に対応する日英の第 5 回レビュー文書と項目 ID 追跡記録がない | `docs/STATUS.md:7-8`、コミット `e24837df..9519a8c0` | done（本コミット） |

---

### AB6-m01. `diff_codegen_smoke` がゴールを `findall/3` のデータ項で包んでいる

- **状態**：done (`15057310`)
- **場所**：`tests/mosac/diff_smoke/smoke.pl:32-53`
- **問題**：
  1. `sm_soft(L) :- findall(X, ((X = 1 ; X = 2) *-> true ; X = 3), L).` は `findall/3` の第 2 引数を `rt::put_struct` でヒープ上のデータ項に組むため、36 行目のコメントに反して生成 C++ に `rt::push_soft` と `rt::soft_commit` が出力されず、インタプリタ側で `*->` が実行されていた。
  2. `sm_heap_choice` と `sm_meta_heap` も `findall/3` にデータ項渡ししていたため、生成単位の `kCalls` に載らず、`rt::call_goal` におけるネイティブ間の `callee.prefers_heap` ヒープ枠直接呼び出し経路を通っていなかった。
- **修正**：`*->` を独立述語 `sm_soft/2`（条件成功の確定側と失敗の `else` 側の両方）として翻訳させ、`sm_choice/2` と `sm_meta_choice/2` は `findall/3` で包まず `test/3` のゴールへ直接書いて `$mosa_diff_goal` から `rt::call_goal` 経由で呼び出し、さらに未束縛第 1 引数の `sm_keyed/2` を加えて `kRegFrame` からの `rt::push_alternative` Spill と `redo_native` バックトラックも評価するようにした。

### AB6-m02. 同梱 `UnitState` 再利用テストの送信側 `state.calls` が空になっている

- **状態**：done (`f7478b4f`)
- **場所**：`tests/cpp/native_reattach_test.cpp:84-158`（`check_failed_bundled_load_detaches_erased_preds`）
- **問題**：`rb_ghost_lib` の `calls` が空（`{}`）で登録されているため、呼び出し元の受信側 `native_units[0].calls` の再結合は検証されていたが、再利用される同梱 `UnitState` 自身の送信側 `native_units[1].calls`（`src/machine/native.cpp:185-190` の `attach_unit` 後半ループを含む）のロールバック時クリアと再試行時再結合が検証されていなかった。
- **修正**：`rb_ghost_lib` に同梱内部の補助述語（`rb_ghost_mod:rb_helper/1`）と既存呼び出し元単位の述語（`user:rb_caller_ok/1`）への送信 `NativeCallee` を持たせ、ロールバック時に内部送信スロットが `nullptr` にクリアされること、および再試行時に両送信スロットが再結合されネイティブ関数として実呼び出しされることを検証した。

### AB6-m03. コミット `e24837df..9519a8c0` の追跡記録の整備

- **状態**：done（本コミット）
- **場所**：`docs/STATUS.md:7-8`、コミット `e24837df..9519a8c0`
- **問題**：第 4 回の `AB5-m05` と同様、`9519a8c0` で要約された保守 3 コミットに対応する日英の `docs/review-*.md` が無いため、`STATUS.md`（15 行制限）の次回更新時に対応履歴が失われる状態だった。
- **修正**：本第 5 回レビュー文書（日英）に `e24837df..9519a8c0` の対応記録と `AB6-*` 修正コミットのハッシュを記録した。
- **`e24837df..9519a8c0` の対応記録**：
  1. Clang 定数評価ステップ上限に対して十分な余裕を持たせる `valid_builtin_specs()` のオープンアドレス FNV-1a 重複検査の軽量化：`e24837df`。
  2. 末尾呼び出しごとの `always_pushes_choice` 再走査を避ける `emit_predicate` での述語単位 `allow_tail_loop` 判定：`ca885c1b`。
  3. 親ロード失敗後の再試行時における不変同梱ライブラリの `UnitState`（`UnitState::bundled`）再利用：`7ac5509f`（`AB6-m02` の `f7478b4f` で送信側 `calls` 再結合テストを拡充）。
  4. 上記 3 件と検証結果の `STATUS.md` への記録：`9519a8c0`。
