[English](0032-slim-choice-and-arg-index.md) | 日本語

状態: 承認済み（2026-12-19。生成コードの節振り分けと `prefers_heap` について ADR 0009・0031 を、選択点の状態語計上について ADR 0010 を改訂）。2026-12-20 改訂（最終レビュー ADR32-08・11、所有者の決定 A）: `key_arg >= 1` は鍵なし節が無い引数に限って選び、0 候補のときだけ即失敗させる。

## 背景

`Entry` が非自明メンバ 5 個（`IdList` と `shared_ptr` 4 個）を含む 320 バイトまで肥大化し、`zebra` など後戻り多用コードで選択点の構築・破棄・`push_frame`・`backtrack`・GC 根走査の負荷が大きくなっていた。
さらに `mosac` の節振り分けと `always_pushes_choice`（`prefers_heap`）が第 1 引数しか見ないため、`mem/2`・`right_of/3`・`next_to/3` 等では `[]` に対しても毎回ヒープ枠確保と選択点積載が発生していた。

## 決定

1. `Entry` と `EntryAux` の分離: `Entry` 本体にはホットな POD 欄（走査鍵 `key_kind`, `key_arity`, `key_value` を含む）と `std::unique_ptr<EntryAux> aux` のみを残してムーブ専用とし（`sizeof(Entry) <= 160`、`rt::push_alternative` や節走査は `aux == nullptr`）、低頻度欄（`candidates`, `else_goal`, `env`, `recovery`, `collect`, `pattern`, `cont`, `soft_id`, `cond_ok`, `armed`, `module`, `gen_kind`, `sink_kind`）は生成・破棄時に `Heap::state()` へ自サイズを計上する `EntryAux`（ADR 0010 改訂 3）へ移す。
2. 選択点高速パス: `rt::push_alternative` は欄名指定の構築で `push_frame` の刻印を共有し、`push_frame` は ADR 0010 改訂 5 の再計上点（組表の上限検査を含む）の間で `stack` または `scan_log` が計上済みピークを超えたときだけ `count_vectors` を呼び、`backtrack` の `switch (pick)` 化と `catch_log` / `extras` のインライン空判定、`redo_native` の `aux == nullptr` 直進、および `GcVisitor::entry` での `aux == nullptr` 時の `EntryAux` 根走査省略を入れる。
3. 判別引数ディスパッチ: `mosac` は `meta_predicate` 修飾対象外のうち、`arg == 0` なら少なくとも 1 節が非変数の頭鍵を持ち、`arg >= 1` なら全節が非変数の頭鍵を持つ（鍵なし節が無い）最初の引数位置 `key_arg`（`0 <= key_arg < arity`）を選んで `<proc>_call` 内で `rt::arg(r, frame, key_arg)` を読む。`key_arg == 0` は従来どおり鍵の合う節と鍵なし節に絞り、`key_arg >= 1` は節を絞らずどの節の鍵にも合わないときだけヒープ確保・選択点なしで即失敗させて、第 1 引数でしか絞らないインタプリタと選択点の有無を揃える。`always_pushes_choice` は条件を満たす `key_arg` が無いか、`key_arg == 0` で鍵なし節が 2 節以上あるときに真とする。

## 捨てた案

`Pick::Native` と `Pick::Clauses` の欄を `union` に重ねて 128 バイト以下に詰める案: `detach_native`（`hold_alternatives`）が生きた `Pick::Native` 枠の span を残したまま `cursor` と `generation` を刻印する不変条件を複雑にする。
複数引数を同時に辿る決定木を常時生成する案: 鍵あり節と鍵なし節が混在するときの原文順保持と生成 C++ の肥大化に見合わない。

## 影響

通常の `Pick::Native` 選択点は補助確保ゼロ・ポインタ null 判定のみの破棄となり選択点スタックの帯域が半減し、`mem/2` 型の述語はレジスタ渡しと自己末尾ループに乗ったまま `[]` で即失敗する。
`libmosa` 全体で `Entry` はムーブ専用となり、`EntryAux` も `--heap-max` の管理下に収まり、観測できる意味論（呼び出しが決定的に終わるか、つまり `setup_call_cleanup/3` の後始末の時点を含む）・デバッガ・後始末・`detach_native` の振る舞いは不変に保たれる（`mosatest --diff` 差分 0）。
