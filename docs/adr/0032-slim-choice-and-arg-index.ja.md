[English](0032-slim-choice-and-arg-index.md) | 日本語

状態: 承認済み（2026-12-19。生成コードの節振り分けと `prefers_heap` について ADR 0009・0031 を、選択点の状態語計上について ADR 0010 を改訂）

## 背景

`Entry` が非自明メンバ 5 個（`IdList` と `shared_ptr` 4 個）を含む 320 バイトまで肥大化し、`zebra` など後戻り多用コードで選択点の構築・破棄・`push_frame`・`backtrack`・GC 根走査の負荷が大きくなっていた。
さらに `mosac` の節振り分けと `always_pushes_choice`（`prefers_heap`）が第 1 引数しか見ないため、`mem/2`・`right_of/3`・`next_to/3` 等では `[]` に対しても毎回ヒープ枠確保と選択点積載が発生していた。

## 決定

1. `Entry` と `EntryAux` の分離: `Entry` 本体にはホットな POD 欄と `std::unique_ptr<EntryAux> aux` のみを残してムーブ専用とし（`sizeof(Entry) <= 160`、`rt::push_alternative` や鍵なし走査は `aux == nullptr`）、低頻度欄（`candidates`, `key`, `else_goal`, `env`, `recovery`, `collect`, `pattern`, `cont`, `soft_id`, `cond_ok`, `armed`, `module`, `gen_kind`, `sink_kind`）は生成・破棄時に `Heap::state()` へ自サイズを計上する `EntryAux`（ADR 0010 改訂 3）へ移す。
2. 選択点高速パス: `rt::push_alternative` の直接構築、容量またはピーク深さ増加時のみの `count_vectors`、`backtrack` の `switch (pick)` 化と `catch_log` / `extras` のインライン空判定、`redo_native` の `aux == nullptr` 直進、および GC で `redo_goal` と各水位を保ちつつ `aux == nullptr` 時に `EntryAux` 根走査を省く高速パスを入れる。
3. 判別引数ディスパッチ: `mosac` は `meta_predicate` 修飾対象外のうち少なくとも 1 節が非変数の頭鍵を持つ最初の引数位置 `key_arg`（`0 <= key_arg < arity`）を選んで `rt::DispatchSpec::key_arg` に記録し、`always_pushes_choice` も同じ `key_arg` の鍵なし節数で判定することで、`[]` 等の不一致時にヒープ確保・レジスタ Spill・選択点積載ゼロのタグ判定 1 回で即失敗させる。

## 捨てた案

`Pick::Native` と `Pick::Clauses` の欄を `union` に重ねて 128 バイト以下に詰める案: `detach_native`（`hold_alternatives`）が生きた `Pick::Native` 枠の span を残したまま `cursor` と `generation` を刻印する不変条件を複雑にする。
複数引数を同時に辿る決定木を常時生成する案: 鍵あり節と鍵なし節が混在するときの原文順保持と生成 C++ の肥大化に見合わない。

## 影響

通常の `Pick::Native` 選択点は補助確保ゼロ・ポインタ null 判定のみの破棄となり選択点スタックの帯域が半減し、`mem/2` 型の述語はレジスタ渡しと自己末尾ループに乗ったまま `[]` で即失敗する。
`libmosa` 全体で `Entry` はムーブ専用となり、`EntryAux` も `--heap-max` の管理下に収まり、ISO 意味論・デバッガ・後始末・`detach_native` の振る舞いは不変に保たれる（`mosatest --diff` 差分 0）。
