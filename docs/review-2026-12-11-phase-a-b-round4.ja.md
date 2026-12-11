[English](review-2026-12-11-phase-a-b-round4.md) | 日本語

# Phase A・Phase B の第 3 回レビュー後の修正のレビュー、2026-12-11（第 4 回）

[review-2026-12-11-phase-a-b-round3.ja.md](review-2026-12-11-phase-a-b-round3.ja.md) を閉じた後に `main` へ入った 4 コミット（`1e795f00..90c63662`：`60c78671`、`931a08d2`、`86a1bf51`、`90c63662`）のレビュー。

- **判定**：**修正を求める**。Critical 0、Important 3（`AB5-I01`〜`AB5-I03`）、Minor 7（`AB5-m01`〜`AB5-m07`）。
- **確かめたこと**：
  - 別の Debug ビルド（`-DCMAKE_BUILD_TYPE=Debug`、assert 有効）で `ctest` を全部動かし、293 本中 284 本が通った。失敗した 9 本（`stack_deep_write`、`stack_deep_read`、`stack_deep_builtins`、`stack_deep_collect`、`long_literal`、`stack_deep_meta`、`mosac_deep_file`、`mosac_deep_body`、`mosac_deep_collect`）は、どれも `small_stack: code=[operation not permitted]` で落ちた。レビューのサンドボックスがスタックの上限を変えられないためである。`diff_tests_pl` と `diff_conformance` は通った。
  - 変異テスト（ソースは後で元に戻した）：

    | 壊したもの | 結果 |
    | --- | --- |
    | `~GoalStackGuard` の本体を空にした | `choice_exit` が失敗（検出できる） |
    | `reattach_hook_proc` の `RootScope` の訪問を空にした | `native_tail` が失敗（検出できる） |
    | `ov_trigger_proc` の `RootScope` の訪問を空にした | `native_reattach` が**通過（検出できない）** |

  - `GoalStackGuard` は `run_aside` の `catch` 節と同じ順で戻し、`Snap` を根にする `RootScope` より先に破棄される。
  - `alloc_aligned_counted` のパディングの計算とオーバーフローの判定は正しい。

## 一覧

| ID | フェーズ | 重大度 | 項目 | 場所 | 状態 |
| --- | --- | --- | --- | --- | --- |
| AB5-I01 | Phase B | Important | `ov_trigger_proc` に足した `RootScope` と `:- garbage_collect.` を、テストが検出できない | `tests/cpp/native_reattach_test.cpp:419-431` | done (`97e225b0`) |
| AB5-I02 | Phase B | Important | NativeProc の非再入契約が、直接再入に依存するテストと矛盾する | `include/mosa/runtime.hpp:25-26`、`tests/cpp/native_tail_test.cpp:340-360`、`tests/cpp/native_reattach_test.cpp:419-431` | done (`97e225b0`, `79b029cb`) |
| AB5-I03 | Phase B | Important | 新しい防御 assert が生成コードの経路で評価されない | `.github/workflows/ci.yml:245`、`tests/mosac_tests.cmake:317`、`include/mosa/runtime.hpp:218-221` | done (`59ecb2dd`) |
| AB5-m01 | Phase B | Minor | 不変条件が崩れると `~GoalStackGuard` が巻き戻しの途中で例外を投げうる | `src/builtins/write_portray.cpp:125-155` | done (`5a896905`) |
| AB5-m02 | Phase B | Minor | `check_run_goal_unwinds_on_resource_limit` の一部の検査がガードの有無を見分けられない | `tests/cpp/choice_exit_test.cpp:105-142` | done (`5a896905`) |
| AB5-m03 | Phase B | Minor | `finish()` より後の失敗はガードの外で、コメントがそれを書いていない | `src/builtins/write_portray.cpp:136`、`267-275` | done (`5a896905`) |
| AB5-m04 | Phase A/B | Minor | `is_builtin_procedure` のコメントが「ISO 7.5.2」と書くが ISO の外の手続きを含む | `src/machine/internal.hpp:161` | done (`5a896905`, `79b029cb`) |
| AB5-m05 | Phase A/B | Minor | 第 4 回はレビュー文書も、コミットの項目 ID もない | `docs/STATUS.md:7`、コミット `60c78671..90c63662` | done (`8cd5191a`) |
| AB5-m06 | Phase A | Minor | `931a08d2` のコミットメッセージがコードと合わず、断った確保でも `g_news` が増える | `tests/cpp/embody_alloc_test.cpp:44-60` | done (`f7c733a9`) |
| AB5-m07 | Phase B | Minor | テストがゴール枠を手で組み、先頭の語を初期化しない | `tests/cpp/choice_exit_test.cpp:120-123` | done (`5a896905`) |

---

### AB5-I01. `ov_trigger_proc` の保護をテストが確かめていない

- **状態**：done (`97e225b0`)
- **場所**：`tests/cpp/native_reattach_test.cpp:419-431`（`ov_trigger_proc`）
- **問題**：`60c78671` は継続を先に取り出して `RootScope` で根にし、読み直すプログラムに `:- garbage_collect.` を足した。その `RootScope` の訪問を空にしても `native_reattach` は通る。GC が `cont` の枠を動かしていないか、別の根から枠に届いている。この変更をテストで守られていると言うことはできない。
- **修正**：GC が `cont` を本当に動かしたことを確かめる検査（前後の値の比較、または GC の回数と移動の確認）を足し、保護が無いとテストが落ちるようにする。そうした場合が作れなければ、この保護は防御のためだけでテストされていないとコメントに書く。

### AB5-I02. 非再入契約がテストと矛盾する

- **状態**：done (`97e225b0`, `79b029cb`)
- **場所**：`include/mosa/runtime.hpp:25-26`（`NativeProc` のコメント）、`tests/cpp/native_tail_test.cpp:340-360`（`reattach_hook_proc`）、`tests/cpp/native_reattach_test.cpp:419-431`（`ov_trigger_proc`）
- **問題**：`runtime.hpp` は、NativeProc から `install_unit`、`load_program`、`consult`、`query` へ直接再入してはならないと書くようになった。ところが `reattach_hook_proc` と `ov_trigger_proc` はまさにそれをしており、新しい `ReMode::DirectiveGc` のケースで回帰テストはさらにそれに依存した。文書は禁じ、実装は検出せず、テストは依存している。
- **修正**：次のどちらかにする。
  - A：契約を「proc が先に `cont` を退避し、以後 `r` を使わない場合に限り許す（テスト専用の道）」に緩め、条件を `runtime.hpp` に書く。
  - B：Debug ビルド用の再入検出 assert（たとえばトランポリンの 1 歩を示す旗を `install_unit`、`load_program`、`query` で確かめる）を入れ、テストを `call_goal` 経由に書き直す。

### AB5-I03. 防御 assert が生成コードの経路で動かない

- **状態**：done (`59ecb2dd`)
- **場所**：`.github/workflows/ci.yml:245`、`tests/mosac_tests.cmake:317`、`include/mosa/runtime.hpp:218-221`（`set_reg_cont`）
- **問題**：
  1. CI で assert が効くのは `linux-clang-asan`（Debug）のジョブだけで、そのジョブは `diff_tests_pl` と `mosac_run_*` を外している。
  2. 単一構成の生成器では `diff_tests_pl` が `CONFIG=Release` を渡すので、生成コードは `-DNDEBUG` でビルドされる。そのため `set_reg_cont` の `cont != kRegFrame` など `runtime.hpp` のインライン assert は、Debug ビルドでも生成コードの中では一度も評価されない。
  3. Debug の `libmosa` と `NDEBUG` の生成コードの翻訳単位で、同じインライン関数の定義が食い違う。厳密には ODR 違反である。
  4. コミットメッセージの「ASan/UBSan 通過」はこれらの経路を含まない。このレビューでは、インラインでない assert（`call_goal`、`proceed`、`push_catch`、`resume_frame`）を手元の Debug の `diff_tests_pl` で評価し、通った。
- **修正**：テストの木のビルド構成を `diff_tests_pl` に渡す（または Debug の変種を 1 つ足す）か、生成コードを動かす小さな差分テストを asan のジョブに足す。どの assert がどこで評価されるかを、コミットメッセージと `open-items.md` に書く。

### AB5-m01. `~GoalStackGuard` が巻き戻しの途中で例外を投げうる

- **状態**：done (`5a896905`)
- **場所**：`src/builtins/write_portray.cpp:125-155`（`restore_goal_stack`、`~GoalStackGuard`）
- **問題**：`restore_goal_stack` は `assert(stack.size() >= stack_floor)` にだけ頼っている。Release ビルドで不変条件が崩れると、`stack.resize(stack_floor)` が既定の `Entry` でスタックを伸ばし、`count_vectors` が `recount_vectors` を呼ぶ。巻き戻しの途中で例外が出れば `std::terminate` になる。
- **修正**：デストラクタの道では `stack.size() > stack_floor` のときだけ縮め、Debug ビルド向けの `assert` は残す。

### AB5-m02. 巻き戻しのテストの一部の検査がガードの有無を見分けられない

- **状態**：done (`5a896905`)
- **場所**：`tests/cpp/choice_exit_test.cpp:105-142`（`check_run_goal_unwinds_on_resource_limit`）
- **問題**：ガードを無効にしても、`extras` の検査とネイティブの予約の検査は通る。落ちるのはスタックの大きさと `armed` の検査だけである。次の点は確かめていない。
  - ヒープとトレイルの戻し
  - `failed`、`exception`、`ball` の戻し
  - `pending_cleanups` の片付け
  - `close_cleanups` の道で投げられた `ResourceLimit`
- **修正**：ガードが無いと落ちる検査を足すか、残りの検査はスモークの検査だとコメントに書く。

### AB5-m03. `finish()` より後の失敗をガードが守らない

- **状態**：done (`5a896905`)
- **場所**：`src/builtins/write_portray.cpp:136`（コメント）、`267-275`（`run_goal`）
- **問題**：`finish()` の後でも `export_term`、`import_term`、`propagate_throw` はヒープの上限に当たりうるが、そのとき状態は戻らない。外側の `drop_run` が片付けるので害は小さい。しかしコメントは「必ず戻す」と書いている。
- **修正**：ガードが守るのは `run_loop` と `close_cleanups` だけで、その後の手順は呼び手の `drop_run` に任せているとコメントに書く。

### AB5-m04. `is_builtin_procedure` のコメントが不正確

- **状態**：done (`5a896905`, `79b029cb`)
- **場所**：`src/machine/internal.hpp:161`
- **問題**：コメントは「ISO 7.5.2 の組込手続き（制御構造 6 種を含む）」と書く。6 つの `kNone` の行には ISO に無い `*->`/2 が入り、集合には `false`/0 と `:`/2 も入る。
- **修正**：「ISO 7.5.2 の」を消すか、「この実装の組込手続き（ISO の外の `*->`/2 を含む）」と書き直す。

### AB5-m05. 第 4 回を追跡できない

- **状態**：done (`8cd5191a`)
- **場所**：`docs/STATUS.md:7`、コミット `60c78671..90c63662`
- **問題**：第 1〜3 回は、項目 ID と完了ハッシュを日英の `docs/review-*.md` に記録した。第 4 回は文書が無く、コミットにも項目 ID が無い。`STATUS.md` の「6 items」のそれぞれをどのコミットが閉じたのか追えない。
- **修正**：この文書を記録に使い、修正ごとに ID（`AB5-*`）とコミットのハッシュを結び付ける。
- **`60c78671..90c63662`（前 `STATUS.md` の「6 items」）の対応記録**：
  1. `NativeProc` の再入契約コメントと手書きテスト継続の `RootScope` 保護：`60c78671`（追補：`97e225b0`, `79b029cb` の `AB5-I01` / `AB5-I02`）。
  2. `cont != kRegFrame` と `push_catch` の `kNativeBit` 防御 assert：`60c78671`（追補：`59ecb2dd` の `AB5-I03`）。
  3. `embody_alloc_test` のアライン付き `operator new`/`delete` の UB 回避と拒否検証：`931a08d2`（追補：`f7c733a9` の `AB5-m06`）。
  4. `write_portray::run_goal` の `ResourceLimit` 送出時 `GoalStackGuard` RAII 復元：`86a1bf51`（追補：`5a896905` の `AB5-m01` / `AB5-m02` / `AB5-m03` / `AB5-m07`）。
  5. `is_builtin_procedure` のコメントと `write_goal_frame` の assert：`86a1bf51`（追補：`5a896905`, `79b029cb` の `AB5-m04`）。
  6. `README.md` / `README.ja.md` の差分テスト一致件数 `7,420/7,420` 同期と `STATUS.md` 更新：`90c63662`。

### AB5-m06. `embody_alloc_test` のコミットメッセージと計数

- **状態**：done (`f7c733a9`)
- **場所**：`tests/cpp/embody_alloc_test.cpp:44-60`（`alloc_aligned_counted`）
- **問題**：
  1. `931a08d2` のメッセージは `uintptr_t` への変換を除いたと書くが、`base_addr` はまだ `std::bit_cast<std::uintptr_t>` を使う。パディングの計算に使うのは妥当だが、メッセージは誤っている。
  2. `++g_news` がアラインメントの検査より前にあるので、断った要求も確保として数える。
- **修正**：次に記録するときは変更を正しく書く。`g_news` は検査の後でだけ増やすか、試みの回数を数えるとコメントに書く。

### AB5-m07. 巻き戻しのテストがゴール枠を手で組む

- **状態**：done (`5a896905`)
- **場所**：`tests/cpp/choice_exit_test.cpp:120-123`
- **問題**：テストは `allocate_words` の枠に引数の語だけを書き、先頭の語（`at`、`at + 1`）を初期化しない。`run_builtin` がそれを読まないことに依存しており、枠の形が変わると壊れやすい。
- **修正**：枠は `write_goal_frame` で作る。
