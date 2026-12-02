# `fix/review-2026-11-20` ブランチ レビュー報告書

- **実施日:** 2026-11-23
- **対象ブランチ:** `fix/review-2026-11-20`（`HEAD`: `701dff6e`、`main` / `a78d7290` からの 355 コミット・393 ファイル変更・+18,968 / -6,410 行）
- **対象範囲:** 全 8 領域（コア・メモリ・GC、実行系・ロード・モジュール・デバッガ、組込述語・標準ライブラリ、Read/Write/I/O、`mosac` コード生成・プラットフォーム、`mosatest` 判定器・レポート、テスト・CMake・CI、ドキュメント・ADR・追跡記録）
- **切り分け方針:** [open-items.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/open-items.md) に記載済みの未解決オーナー質問・既知制限・未テスト項目は重複報告から除外し、**新規の不具合・修正の取りこぼし・規約違反・文書不整合**のみを収録しています。リポジトリは一切変更していません（Read-only）。

---

## 総評

`fix/review-2026-11-20` は、前回レビュー 165 件（W1〜W9）の修正を極めて高い品質で完遂しています。

- **Critical 級の新規不具合・リグレッションは 0 件**でした。`C-01`〜`C-04`（ゴール `consult/1` 循環、`bagof/3`・`setof/3` 変数局所化・証人グループ化、`forall/2` 内 `halt`）、`H-01`〜`H-42`、および新規 ADR（[0029-cyclic-term-order.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/adr/0029-cyclic-term-order.md)・[0030-unit-names.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/adr/0030-unit-names.md)）の中核設計はいずれも堅牢です。
- **既存テストの弱体化・期待値改竄は 0 件**、分割された C++/Prolog テストファイルの欠落も 0 件でした。
- 一方で、修正の境界条件・例外安全・判定器の抜け穴・ドキュメント記録に **計 56 件（High 1 / Medium 21 / Low 25 / Note 9）** を検出しました。特に **I/O 層（`R-M05`〜`R-M10`）・デバッガ別名スパイ（`R-M03`, `R-M04`）・`mosatest` 判定器/退行ゲート（`R-H01`, `R-M12`〜`R-M17`）・リリース前整理（`R-M19`〜`R-M21`）** は `0.5.1` リリース前に対応を検討する価値が高い項目です。

### 深刻度別件数

| 深刻度 | 件数 | 主な内容 |
| --- | ---: | --- |
| **Critical** | 0 | なし |
| **High** | 1 | `mosatest` 判定器での `(C -> T ; E)` 破壊による偽合格・偽不合格（実機確認済み） |
| **Medium** | 21 | I/O 境界 6 件、判定器/ゲート 6 件、デバッガ別名スパイ 2 件、コア/メモリ 2 件、コード生成 1 件、CI 1 件、文書/リリース前整理 3 件 |
| **Low** | 25 | 関数長 60 行超過 1 件（`emit_predicate`）、`cache.cpp` エラー消失、`system:import` 許可、`.gitignore` プレフィックス、テスト/ライブラリ/判定器/文書の軽微不整合 |
| **Note** | 9 | 例外時ガード整理、コメント・README 残留、ツール境界チェック等 |
| **合計** | **56** | |

---

## 検証・テスト実施結果

| 検証項目 | コマンド / 範囲 | 結果 |
| --- | --- | --- |
| ビルド | `cmake --build --preset macos-clang` | **成功**（警告 0 件） |
| 全自動テスト | `ctest --preset macos-clang --output-on-failure` | **275/284 通過**（失敗 9 件はすべてサンドボックスの `ulimit` 制限による `small_stack: code=[operation not permitted]` であり、コード起因の失敗は 0 件。`diff` ラベル 2 テスト含む他全件通過） |
| GC ストレス検証 | `MOSA_GC_STRESS=1 ctest ...`（`prolog_tests`, `choice_exit`, `debugger_abort`, `global_limit`, `ir_release`, `suite_judge_test`） | **6/6 (100%) 通過**（`prolog_tests` 745.7 秒完走） |
| 準拠スイート一致確認 | `./build/mosatest --suite tests/conformance --report /tmp/mosa_review_conf.md` と [conformance.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/conformance.md) の `diff -u` | **完全一致（差分 0 バイト）**（ISO 2295/2333 = 98.4%、library 600/605 = 99.2%） |
| 静的規約監査 | ファイル 800 行上限・関数 60 行上限・禁止構文・`STATUS.md` 15 行制限 | ファイル上限違反 **0 件**、禁止構文 **0 件**、`STATUS.md` **15 行**、関数 60 行超過 **1 件**（[emit.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/codegen/emit.cpp#L330-L391) `emit_predicate` 62 行） |

---

## High（1 件）

### `R-H01` `mosatest` 判定器: `(C -> T ; E)` で `C -> T` にランナー目標が無く `E` にある場合、および表明内で if-then-else が破壊される（実機確認済み）
- **箇所:** [lgt_build.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_build.cpp#L172-L186)（特に 179 行目）、[lgt_check.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_check.cpp#L104-L108)
- **関連 ID:** `M-49`, `M-51`
- **原因と影響:**
  1. `build_runner_soft` が `mix_of(heap, arrow, seen) != GoalMix::Runner` と左辺 `->` のみを確認するため、`C -> T` が純 Prolog で `E` にランナー目標がある場合、`Disj(Plain("C -> T"), E)` が生成されます。`C` 成功後に `T` が失敗すると `E` が誤実行され（ISO 7.8.8 違反）、`true` テストの偽合格・`false` テストの偽不合格が起きます。
  2. `lgt_check.cpp` の `check_compound` でも `;` が `->` を認識しないため、`true((C -> T ; E))` 表明で同様に `T` 失敗時に `E` が評価されます。
- **実機再現:**
  - `test(ite_true_fp, true) :- (true -> fail ; assertion(true)).` → **偽合格**
  - `test(ite_false_fn, false) :- (true -> fail ; assertion(true)).` → **偽不合格（actual `true`）**
  - `test(ite_check_fp, true((true -> fail ; variant(X, 1)))) :- X = 1.` → **偽合格**

---

## Medium（21 件）

### コア・メモリ管理（領域 1）

#### `R-M01` `settle_shared` の `passed` が重複除去されずヒープ上限も未計上（コード確認済み）
- **箇所:** [order.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/order.cpp#L67-L70), [order.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/order.cpp#L370-L375)
- **関連 ID:** `H-04`, `H-02`（ADR 0029 / ADR 0010 改訂 4）
- **内容:** `PairSeen::share` が共有複合項セルを重複確認なしに `std::vector<Cell> passed` へ `push_back` し続け、かつヒープ上限に計上しません。高アリティ複合項で同一共有セルを多数参照しつつ多くの異ペアを通過した後に `settle_shared` が発動すると、`PairNumbers` が上限内でも `passed` が上限外で大量メモリを消費します。ユニークなセルのみ格納すれば `heap.size() / 2` 以下に抑えられます。

#### `R-M02` `AtomTable` の `= default` ムーブ演算子が非 `noexcept`・例外時ダングリング・不変条件崩壊（コード確認済み）
- **箇所:** [atom.hpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/include/mosa/atom.hpp#L20-L21)
- **関連 ID:** `N-01`, `M-01`
- **内容:** `ids_` が `names_` 要素への `std::string_view` を保持する一方、ムーブ演算子が `= default` です。libstdc++ / MSVC STL では `std::deque` ムーブが例外送出し得るため、`names_` 移動後に `ids_` 移動が失敗すると `ids_` にダングリング参照が残ります。また自己ムーブ無ガードかつ、ムーブ元の `names_.size()` が 0 になり「ID 0 は欠番」の不変条件が壊れます。`noexcept` な `swap` ベース実装またはムーブ禁止が安全です。

---

### 実行系・デバッガ（領域 2）

#### `R-M03` `indicator_text` が別名インポート・遅延スパイポイントの表示を誤る（実機確認済み）
- **箇所:** [debugger_pred.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/debugger_pred.cpp#L84-L102)
- **関連 ID:** `H-14`
- **内容:**
  1. 90 行目が `key_for(machine, user, key.name, key.arity).module != module` とモジュール名しか見ないため、`use_module(m, [p/1 as q, other/1 as p])` の環境で `spy(q/1), debugging` が `p/1` と表示し、`nospy(p/1)` でも `m:p/1` を外せません（実機確認済み）。
  2. 87〜89 行目で解決前の `key.name` に解決後の `resolved.module` を付けるため、`c` が未定義の `m2:p/1 as q` を取り込んだ状態で `spy(c:q/1), m2:assertz(p(1)), debugging` すると存在しない `m2:q/1` が表示されます（実機確認済み）。

#### `R-M04` 遅延スパイポイントが別名登録された場合、Leap モードで元述語名の呼び出しを取りこぼす（実機確認済み）
- **箇所:** [debugger_pred.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/debugger_pred.cpp#L120-L122), [debugger_pred.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/debugger_pred.cpp#L398-L404)
- **関連 ID:** `H-14`
- **内容:** `use_module` 前に `spy(q/1)` を置くと `{user, q, 1}` が登録され、その後 `use_module(m, [p/1 as q]), spy(m:p/1)` しても `same_spy` が真を返して `{user, q, 1}` が残るため、`debug, m:p(X)` が `spied_name` 偽となり停止せず素通りします（実機確認済み：`done(1)` まで止まらず終了）。

---

### Read / Write / I/O ストリーム（領域 4）

#### `R-M05` `deliver` に `restore_splices` の RAII ガードが無く、`ResourceLimit` 発生時に `U+FFFD` がストリームへ永久残留する（実機確認済み）
- **箇所:** [read_pred.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/read_pred.cpp#L476-L495)
- **関連 ID:** `M-32`
- **内容:** 不正 UTF-8 バイトを一時的に `U+FFFD` に置換した後の `intake_term` / `raise_syntax` が `ResourceLimit("heap_limit")` を投げると `restore_splices` が飛ばされ、後続の `get_char/2` が `representation_error(character)` ではなく `U+FFFD` を返します（`MOSA_HEAP_MAX=1` で実機確認済み）。

#### `R-M06` `portray/1` が出力先ストリームを閉じた後にデバッガ中断 `a` すると、外側 `setup_call_cleanup` の後始末が消失する（実機確認済み）
- **箇所:** [write_pred.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/write_pred.cpp#L455-L463)
- **関連 ID:** `M-31`（ADR 0028 決定 A 違反）
- **内容:** `portray/1` 内で `close(S)` 後にデバッガ中断 `a`（または `halt`）が起きると、`hook.halted == true` で 455 行目を通過して `raise_exists` → `propagate_throw` が走り、外側の `Pick::CallCleanup` 枠が外されて `run_abort_cleanups` が後始末を実行できません（対照実験込みで実機確認済み）。

#### `R-M07` `Lexer::next_mark` がチャンク境界で 1 スカラーしか戻らず、マルチバイト後続文字で分断された終止符を見落とす（実機確認済み）
- **箇所:** [lexer.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/read/lexer.cpp#L295-L311), [read_pred.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/read_pred.cpp#L415-L425)
- **関連 ID:** `H-23`
- **内容:** `.` の直後の `U+3000`（3 バイト）等が 65536 バイトのチャンク境界を跨ぐと、次チャンク読込時に `scalar_start` が `U+3000` 先頭までしか戻らず直前の `.` を飛ばすため、後続 2 MB のコメントまで読み込み続けて `--heap-max 1` で停止します（実機確認済み）。

#### `R-M08` `flush_open_files` が同一ファイル上の他ストリームの `on_disk` をリセットせず、`halt` 時にファイルが破損する（実機確認済み）
- **箇所:** [stream_close.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/stream_close.cpp#L233-L241)
- **関連 ID:** `H-22`
- **内容:** `run_flush`/`run_close` は `settle_same_file` を呼びますが、`halt`/破棄時の `flush_open_files` がこれを呼ばないため、先に開いた `S2` が `"BBBBBB"` を書いた直後に `S1` が古い `on_disk = 4` で上書きし、ファイルが `"BBBBcc"` に破損します（実機確認済み）。

#### `R-M09` `op(0, xfy, ';')` 後に前置演算子＋単独 `;` が読めず `writeq` の往復が壊れる（実機確認済み）
- **箇所:** [reader.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/read/reader.cpp#L167-L175), [reader.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/read/reader.cpp#L241-L243)
- **関連 ID:** `H-17`
- **内容:** `;` の演算子定義を消すと `writeq('\+'(';'))` は `\+;` を出力しますが、`Reader::can_start` が `;` に対して直後 `(` しか許さないため、`read/2` が `syntax_error(unexpected_token)` になります（実機確認済み）。

#### `R-M10` `variable_names/1` に不正 UTF-8 アトムを渡すと `Printer` の空白判定が壊れて演算子と癒着する（実機確認済み）
- **箇所:** [write_pred.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/write_pred.cpp#L312-L342)（340 行目）
- **関連 ID:** `L-12`
- **内容:** `take_pair` が生バイト列のまま `VarName` に保存するため、`first_cp`/`final_cp` が `std::nullopt` になって空白挿入が省かれ、`write_term(X is a, [variable_names([N1 = X])])` が `'Aÿis a'`、`a is Y` が `'a isÃ'` と別トークンへ癒着します（実機確認済み）。

---

### `mosac` コード生成（領域 5）

#### `R-M11` `fill_list` が枝ごとに `clause_vars` 分の配列を確保・ゼロ初期化し、`O(N * V)` 時間になる（実機計測済み）
- **箇所:** [emit_walk.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/codegen/emit_walk.cpp#L287-L296)
- **関連 ID:** `H-30`（ADR 0011 改訂 5）
- **内容:** 変数が多数の節で生きた変数が少ない深い分岐を持つ場合、上限フォールバック前にリスト数 `N` × 変数数 `V` のゼロ初期化が走ります（実機計測：`V=20000, N=10000` で 0.36 s → `V=40000, N=15000` で 1.05 s、`interp=False`）。世代番号方式の配列を `ClauseCtx` に 1 本持てば `O(1)` 償却になります。

---

### `mosatest` 判定器・退行ゲート（領域 6）

#### `R-M12` 3 枝以上・入れ子の選言 `(A ; B ; C), D` で 3 枝目以降にバックトラックしない（実機確認済み）
- **箇所:** [lgt_exec.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_exec.cpp#L346-L393)（364, 375 行目）
- **関連 ID:** `M-49`
- **内容:** `exec_disj_then` が `run_then` を直接呼ぶため右結合の 2 段目 `Disj(B, C)` で `exec_disj_then` に再帰せず、`C` が試されません（実機確認済み：`true` テスト偽不合格、`false` テスト偽合格）。

#### `R-M13` `exec_forall` が `Tri::Abort` で `env.live = true` を残し、`env.bindings` も復元しない（実機確認済み）
- **箇所:** [lgt_exec.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_exec.cpp#L431-L439)
- **関連 ID:** `M-49`
- **内容:** `forall` のアクションが `Tri::Abort` を返すと `env.live = true` と生成側の `env.bindings` が残るため、後続選言枝がスクラッチ実行になって束縛を失う／生成側束縛が漏れます（実機確認済み：`fa1` 偽合格、`fa2` 偽不合格）。

#### `R-M14` `badge_unreadable` 退行ゲートの抜け穴（非 JSON 誤受理・部分文字列判定・リンク切れ・整形 JSON 誤拒否）（実機確認済み）
- **箇所:** [iso_suite.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/iso_suite.cpp#L128-L141), [iso_suite.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/iso_suite.cpp#L258-L268)
- **関連 ID:** `N-09`
- **内容:** `read_baseline` が 1 行目の `(` `/` `)` のみ抽出し、`open_gate` が `exists(path, error)` と `"message":"no tests"` の部分一致で判定するため、`garbage (0/1)`・壊れた `"message":"no tests"`・リンク切れ symlink が退行ゲートを素通りし、逆に複数行整形の正当な JSON が `badge_unreadable` で誤拒否されます（4 パターンすべて実機確認済み）。

#### `R-M15` `tests/pl` の `solutions` 判定でアリティ `== 1` の検査が欠落（実機確認済み）
- **箇所:** [suite.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/suite.cpp#L302)
- **関連 ID:** `M-53`
- **内容:** `test(sol_bad_arity, X = 1, solutions([X = 1], garbage)).` が第 2 引数を無視して `rc=0` で合格します（実機確認済み）。

#### `R-M16` スクラッチ機械への Prolog フラグ複製漏れ（実機確認済み）
- **箇所:** [lgt_judge.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_judge.cpp#L256-L266)
- **関連 ID:** `M-51`
- **内容:** `copy_prolog_flags` が `char_conv`・`message_lang`・`trace_gc` を複製しないため、`set_prolog_flag(char_conversion, on)` 後の `all(current_prolog_flag(char_conversion, off))` が偽合格します（実機確認済み）。

#### `R-M17` `lgt_values_of` / `paste_saved` が未束縛の共有変数を `(_)` に置換して変数共有を切断する（実機確認済み）
- **箇所:** [lgt_exec.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_exec.cpp#L135-L149), [lgt_exec.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_exec.cpp#L617-L624)
- **関連 ID:** `M-50`
- **内容:** 未束縛の単独変数 `S` が `"_"` として保存され、後続の本体・期待・`cleanup` で `(_)` に置換されて別変数化します（`test(sv1, true(S == 1), [setup(var(S))]) :- S = 1.` 等が偽不合格になることを実機確認済み）。

---

### CI（領域 7）

#### `R-M18` `linux-asan` の `-E` 正規表現が Debug+ASan 向けに設計された `stack_deep_meta` を巻き込み除外している（コード確認済み）
- **箇所:** [ci.yml](file:///Users/hiro/Projetct/GitHub/mosa-prolog/.github/workflows/ci.yml#L244)（対照: [deep_meta.cmake](file:///Users/hiro/Projetct/GitHub/mosa-prolog/tests/stack/deep_meta.cmake#L4-L5)）
- **関連 ID:** `H-10`, `M-57`
- **内容:** `stack_deep_meta` は Debug+ASan の CI 向けに作られた深さ 30,000 のテストですが、`ci.yml:244` の `stack_deep_.*` が深さ 100 万の 4 本だけでなく `stack_deep_meta` も除外しています。

---

### ドキュメント・リリース前整理（領域 8）

#### `R-M19` `N-01` と `N-03`/`N-04` の参照コミットハッシュ取り違え（3 文書すべて）（確認済み）
- **箇所:** [review-2026-11-20.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/review-2026-11-20.md#L1353-L1368), [review-2026-11-20.ja.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/review-2026-11-20.ja.md#L1343-L1358), [2026-11-20-review-fixes.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/superpowers/plans/2026-11-20-review-fixes.md#L274-L277)
- **内容:** `git log` 上は `f2f1fd28` が `N-01`、`fe3856eb` が `N-03`/`N-04` ですが、3 文書すべてで逆に記録されています。

#### `R-M20` ADR 0019 改訂 1 の「承認済み」表記と `L-06` 未回答状態の矛盾、および未解決質問一覧・Gate 列の 3 文書間不整合（確認済み）
- **箇所:** [0019-answer-aliases.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/adr/0019-answer-aliases.md#L3), [0019-answer-aliases.ja.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/adr/0019-answer-aliases.ja.md#L3), [open-items.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/open-items.md#L10-L15), [2026-11-20-review-fixes.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/superpowers/plans/2026-11-20-review-fixes.md#L72-L78)
- **内容:**
  1. `eb5129a4` で `L-06` が未回答の問い（既定 A）へ変わった後も、ADR 0019 改訂 1（日英）は `approved by the owner's request to implement L-06` のままです。
  2. `open-items.md:10` の「17 open questions」（実際は `M-59`・`L-06` 別立てで計 19 件、11 行目 123 文字、42–43 行間の空行欠落）、計画書 72–77 行の解決済み `H-09/H-12/H-18` 残存・`M-16/M-17/L-06/N-07` 欠落、および `C-01/M-16/M-17/N-07` の Gate 列不一致があります。

#### `R-M21` 未追跡ファイル `bug_issue.md` の残存およびローカル `HEAD` (`701dff6e`) の未 push（確認済み）
- **箇所:** [bug_issue.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/bug_issue.md)（未追跡）、`701dff6e`（`origin/fix/review-2026-11-20` より 1 コミット先行）
- **内容:** リリース・PR マージ前に未追跡ファイル `bug_issue.md` の整理と `701dff6e` の push が必要です。

---

## Low（25 件）

| ID | 領域 | 箇所 | 関連 | 概要 | 確認 |
| --- | --- | --- | --- | --- | --- |
| `R-L01` | 1 | [pair_memo.hpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/core/pair_memo.hpp#L86-L90) | H-02/H-04 | `PairNumbers::enter` が負荷率 50% で既知ペア再参照時にも `grow`・上限判定を実行 | コード |
| `R-L02` | 1 | [gc.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/gc.cpp#L271-L273) | H-03 | `check_held_swap` の `held() - drop + add` にオーバーフロー/アンダーフロー防御なし | コード |
| `R-L03` | 1 | [order.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/order.cpp#L318-L322) | H-04 | `compare_wide` が `depth == limit` 段でも比較しない `limit+1` 段の子を全展開・挿入 | コード |
| `R-L04` | 1 | [machine.hpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/include/mosa/machine.hpp#L9-L12) | L-08 | 未使用 include（`mosa/unify.hpp`, `<cstdint>`）が残存 | コード |
| `R-L05` | 2 | [import.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/module/import.cpp#L114-L141) | L-24/H-12 | `system:import/1`・`system:use_module` が拒否されず全モジュールから参照可能になる | **実機** |
| `R-L06` | 2 | [load_directive.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/load_directive.cpp#L590-L609) | C-01 | 指令ゴールで `consult` の `initialization` 失敗吸収後に別理由で失敗すると外側ロールバックせず | **実機** |
| `R-L07` | 2 | [query.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/query.cpp#L40-L44) | M-16 | `start_goal` がすべての通常クエリで `compile_goal` を 2 回実行 | コード |
| `R-L08` | 3 | [lists.pl](file:///Users/hiro/Projetct/GitHub/mosa-prolog/lib/lists.pl#L44-L47) | M-36/L-34 | `reverse/2` の第 2 引数のみ束縛時に不要な選択点が 1 つ残る | **実機** |
| `R-L09` | 3 | [term_text.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/term_text.cpp#L95-L97) | M-28 | `term_to_atom/2` の構文エラー種別判定が `char_conversion` 改行変換および CR 単独改行とずれる | **実機** |
| `R-L10` | 3 | [format.pl](file:///Users/hiro/Projetct/GitHub/mosa-prolog/lib/format.pl#L11-L19) | L-29 | `format/1,2` がバイナリ現在出力時に `portray` 先行・`write/1` 文脈漏れ、270 行コメント旧仕様 | **実機** |
| `R-L11` | 4 | [stream_prop.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/stream_prop.cpp#L348-L384) | M-33 | `set_stream_position/2` の `locate` がテキスト位置の単調性・構造制約で早期打ち切りしない | **実機** |
| `R-L12` | 5 | [emit.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/codegen/emit.cpp#L330-L391) | H-31/規約 | `emit_predicate` が 62 行で `AGENTS.md` の 1 関数 60 行上限を超過 | コード |
| `R-L13` | 5 | [cache.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/codegen/cache.cpp#L55-L62) | L-36 | `tree_digest_from` の `is_regular_file`/`is_directory` エラーが `it.increment(error)` で消失 | コード |
| `R-L14` | 5 | [toolchain.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/platform/toolchain.cpp#L388-L396) | M-41 | `vcvars_environment` の早期リターン時一時 `.bat` リークおよび `out.close()` 失敗未検査 | コード |
| `R-L15` | 6 | [lgt_cond.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_cond.cpp#L180-L198) | M-52 | `lgt_condition` に前置演算子 `^^` 未登録で未到達枝の `^^` が `unsupported` になる | **実機** |
| `R-L16` | 6 | [lgt_load.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_load.cpp#L236-L245) | M-50 | `test/3` の `setup`/`cleanup` で `user::`/`^^` 未整形、および `exists` 2 解目以降の束縛漏れ（[lgt_judge.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_judge.cpp#L420-L424)） | **実機** |
| `R-L17` | 6 | [lgt_file.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_file.cpp#L396-L411) | H-40 | 実行可能 case が 0 件の `.lgt` ファイルでロード失敗が黙殺される | コード |
| `R-L18` | 6 | [lgt_judge.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_judge.cpp#L577-L585) | L-43 | 非採用 `:- if` 枝の `:- uses` 演算子を使った `false`/`all` テストが構文エラーで偽合格 | コード |
| `R-L19` | 6 | [lgt_exec.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/lgt_exec.cpp#L178-L196) | M-49 | ランナー目標を挟んだ先の束縛が後続 `exec_check`/live `exec_plain` から欠落 | **実機** |
| `R-L20` | 7 | [.gitignore](file:///Users/hiro/Projetct/GitHub/mosa-prolog/.gitignore#L6) | L-45 | `/.mosac-cache/` が先頭 `/` 付きでサブディレクトリ実行時のキャッシュを無視しない | **実機** |
| `R-L21` | 7 | [ci.yml](file:///Users/hiro/Projetct/GitHub/mosa-prolog/.github/workflows/ci.yml#L179) | M-58 | `linux-gc-stress` 第 1 段の `-E` 末尾アンカー欠如で `bench_report_test` を巻き込み除外 | コード |
| `R-L22` | 7 | [callable_goal_test.cmake](file:///Users/hiro/Projetct/GitHub/mosa-prolog/tests/cpp/callable_goal_test.cmake#L26-L42) | M-16 | 3 ケースとも子プロセス終了コード `code` を未検査 | コード |
| `R-L23` | 7 | [standard_traffic_test.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/tests/cpp/standard_traffic_test.cpp#L88) | H-26 | `path.generic_string()` を無エスケープで Prolog クォート内に埋込み（他テストと不整合） | コード |
| `R-L24` | 8 | [0009-native-code.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/adr/0009-native-code.md#L23) 他 | ADR 規約 | 本ブランチ追記により ADR 0009（5 行）・0014（4 行）・0028（4 行）が 3 行ルールを超過 | コード |
| `R-L25` | 8 | [open-items.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/open-items.md#L344) 他 | 追跡整合 | 旧記述残留（`muser.cpp`, embed key 旧仕様, `load_directive.cpp` split list, ADR 0015 の `database.pl`）、`M-44` 日本語「済み」表記揺れ、`L-08` 後続 `ac4a2634` 未併記 | コード |

---

## Note（9 件）

- **`R-N01`** [choice.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/choice.cpp#L146-L153): `unify_visible` が `ResourceLimit` 例外時に `trail.mark` を RAII 復元しない（現状 `drop_run` でリセットされ実害なし）。
- **`R-N02`** [consult.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/consult.cpp#L203): `consult_one` / `run_consult`（330 行目）が深さ 64 判定前に `read_source` を呼ぶため、深さ 64 の不在ファイルが他経路の `load_too_deep` ではなく `cannot_open_file` になる。
- **`R-N03`** [module_ops.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/module/module_ops.cpp#L65-L69): モジュールが優先度 0 で隠蔽した `user` 演算子に対し、局所後置と同名の中置 `user:op/3` を過剰拒否する。
- **`R-N04`** [solutions.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/builtins/solutions.cpp#L510): C-02 後に未使用となった `Collecting::hidden` が GC ルートとして走査され続けており、129 行目に L-06 前のコメントも残存。
- **`R-N05`** [cache.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/codegen/cache.cpp#L300-L304) / [main_mosac.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/main_mosac.cpp#L217-L223): `publish_dir` の `write_text` 失敗時 `temp` 未削除、`install_exe` の `copy_file` 失敗時無条件 `remove`。
- **`R-N06`** [README.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/platform/README.md#L1-L3) / [project.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/codegen/project.cpp#L346-L351): `CommandLineToArgvW` 旧記述の残留、`TranslationLog` と `Machine` の破棄順の非対称（現状実害なし）。
- **`R-N07`** [gen_unicode_tables.py](file:///Users/hiro/Projetct/GitHub/mosa-prolog/tools/gen_unicode_tables.py#L265-L271): `ensure_upper` に `code_point > MAX_CODE_POINT` チェックがない。
- **`R-N08`** [iso_suite.cpp](file:///Users/hiro/Projetct/GitHub/mosa-prolog/src/machine/iso_suite.cpp#L359-L377): `parse_suite_args` が `-` 始まりディレクトリ引数を弾かない。
- **`R-N09`** [CMakeLists.txt](file:///Users/hiro/Projetct/GitHub/mosa-prolog/CMakeLists.txt#L3) / [STATUS.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/docs/STATUS.md#L4): 現時点のバージョン定義は `0.5.0` で一貫しており、`0.5.1` 切り出し前の状態として矛盾なし。

---

## 0.5.1 リリース前の推奨アクション

1. **優先対応候補（実機確認済みのコア・I/O・デバッガ・判定器不具合）:** `R-H01`（`lgt_build`/`lgt_check`）、`R-M03`〜`R-M10`（デバッガ別名・I/O 6 件）、`R-M12`〜`R-M17`（判定器/退行ゲート）、`R-M18`（`ci.yml` の `stack_deep_meta` 復帰）、`R-L12`（`emit_predicate` の 60 行以下分割）。
2. **マージ・リリース前の必須整理:** `R-M19`（`N-01`/`N-03`/`N-04` ハッシュ修正）、`R-M20`（ADR 0019 改訂 1 と質問一覧の整合）、`R-M21`（未追跡 [bug_issue.md](file:///Users/hiro/Projetct/GitHub/mosa-prolog/bug_issue.md) の整理と `701dff6e` の push）。
