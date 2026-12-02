# Mosa Prolog 全範囲コードレビュー 指摘・Issue 一覧

- **実施日:** 2026-11-20
- **対象バージョン:** `mosa 0.5.0` (`HEAD`: `a78d7290`, `main`)
- **対象範囲:** `include/mosa/`, `src/`, `lib/`, `tests/`, `bench/`, `tools/`, `cmake/`, `.github/`, `CMakeLists.txt`, `CMakePresets.json`, `docs/`
- **切り分け方針:** [docs/open-items.md](docs/open-items.md) に記載済みの既知事項・意図的制限・未解決オーナー判断は重複報告から除外し、**新規かつ検証済みの指摘事項**のみを収録しています。

---

## サマリー

### 深刻度別件数

| 深刻度 | 件数 | ID 範囲 | 概要 |
| --- | ---: | --- | --- |
| **Critical** | 4 | `C-01`〜`C-04` | SIGSEGV クラッシュ（ゴール `consult/1` 循環、`mosatest` `forall/2` 内 `halt`）、`bagof/3`・`setof/3` の変数局所化・グループ化破綻 |
| **High** | 42 | `H-01`〜`H-42` | OOM 時 `std::terminate()`・ヒープ上限迂回/永続破壊、`compare/3` UB、`mosac` ゾンビ実行・別節誤実行・CMake インジェクション、`catch/3` 例外素通り、Read/Write 破壊、ストリーム乗っ取り/破損、テスト偽陽性群 |
| **Medium** | 60 | `M-01`〜`M-60` | 例外安全性、ISO 準拠差、ローダ/モジュール/デバッガ/I/O/標準ライブラリの境界不具合・無限ループ、プラットフォーム/CI/仕様書不整合 |
| **Low** | 48 | `L-01`〜`L-48` | API 防御・`const` 性・ヘッダ衛生、境界条件、メッセージ/コメント文言、CMake・テスト・ドキュメント軽微不整合 |
| **Note** | 11 | `N-01`〜`N-11` | 性能特性、ツール/ランナー設計上の留意事項、`AGENTS.md` ヘッダ規約・転記漏れ |
| **合計** | **165** | | |

### テスト実行・静的監査の要約

- **軽量 CTest サブセット実行**（`ctest --preset macos-clang -E 'stack_deep|diff_|scale|mosac_deep|mosac_long|conformance_output|package_layout'`）: **217/219 通過**。
  - `long_literal`: サンドボックスの `ulimit` 制限（`operation not permitted`）による失敗。
  - `mosac_heap_limit`: ローカル端末の TTY 環境下で `mosa --heap-max 16 -g main` が `-t halt` なしのため REPL に入り 120 秒タイムアウトする実不具合を検出（`H-34`）。
- **静的規約監査**:
  - `src/`・`include/` の全 3,028 関数が 60 行以下（最大 58 行）。
  - 生 `new`/`delete`、`reinterpret_cast`、C 配列、独自マクロ、`src/platform/` 外の OS 依存 `#ifdef`、`__int128`、節番号なし `TODO` は **0 件**。
  - 730 行超ファイル 14 件および `tests/pl/database.pl`（856 行）は `docs/open-items.md` で既知管理中。

---

## Critical

### C-01
- [ ] **`C-01` ゴール形式の `consult/1` が循環読み込み検出 (`opening`) を引き継がず、C++ スタックオーバーフローでクラッシュ (SIGSEGV)**
  - **箇所:** `src/machine/consult.cpp:57-60, 337-341`, `src/machine/load.cpp:621-622`
  - **原因:** `:- [File].` 等は `apply_file_list` から `scan.opening` を `shared_opening` として渡すため `enter_file` が循環を検出できますが、一般指令ゴールや `:- if(G).` から呼ばれるゴール形式の `consult/1`（`run_consult` → `load_consulted` → `load_source`）は `shared_opening = nullptr` を渡すため、再帰先で空の `local_opening` が新規作成され無限 C++ 再帰に陥ります。
  - **再現・影響:** `ulimit -s 1024` 下で自己再帰する一般指令 `:- (true, consult('self.pl')).` や `:- if(consult('self.pl')).` 等を読み込むと SIGSEGV（実機確認済み）。
  - **修正方針:** 外側ロードの `opening` スタックを `Impl` 経由または `load_consulted` 引数で引き継ぎ、ゴール形式の `consult/1`（および `use_module`/`ensure_loaded` の動的経路）でも循環検出が効くようにする。

### C-02
- [ ] **`C-02` `bagof/3`・`setof/3`: Template 変数が局所化されず、呼び出し元変数の漏洩・解間共有・循環項生成・証人グループ分裂が発生 (ISO 8.10.2 / 8.10.3)**
  - **箇所:** `src/builtins/solutions.cpp:110-113` (`as_local`), `305-315` (`Encoder::start`), `448-452` (`copy_var`)
  - **原因:** `as_local()` が「`index >= ids.base` または `hidden`（`^` 量化）」のみを局所変数扱いするため、呼び出し前から存在する Template 変数（`index < base` かつ `witnesses` 外）が外部変数（`ext_raw` で呼び出し元セルそのまま）として返されます。
  - **再現・影響:**
    - `bagof(X, true, X), acyclic_term(X)` → `X = [X]` の無限循環項になり失敗。
    - `bagof(A, (true ; true), [P, Q]), P == Q` → `true`（呼び出し元 `A` と解間が同一セル）。
    - `setof(B, (true ; true), L), length(L, N)` → 重複除去され `N = 1`。
    - `bagof(f(C, D), (C = a ; D = b), L), C = 1, D = 2` → 後の束縛で `L = [f(a, 2), f(1, b)]` に汚染。
    - `findall(Y-L, bagof(T, (Y = f(T) ; Y = f(_)), L), R)` → グループが 2 つに分裂。
    - `bagof(X, Y^(X = Y ; X = Y), L)` と `bagof(X, Y^(Y = X ; Y = X), L)` で結果が異なる。
  - **修正方針:** 外部変数として保持する対象を `witnesses`（`home_cell` またはその別名）のみに限定し、Template の自由変数はすべて局所変数（`Loc` / `$rename`）として複製・新鮮化する。

### C-03
- [ ] **`C-03` `bagof/3`・`setof/3`: 複数証人の単一化方向（`Y = Z` と `Z = Y`）で証人キーが不一致となり、同一グループが分裂・重複出力される (ISO 8.10.2 / 8.10.3)**
  - **箇所:** `src/builtins/solutions.cpp:79-91` (`VarIds::id_of`), `267-277` (`note_alias`), `305-315` (`Encoder::start`)
  - **原因:** `unify_cells` が常に左→右へ束縛するため、`Y = Z` では両方 `Z`（`home[1]`）、`Z = Y` では両方 `Y`（`home[0]`）へ参照されます。`note_alias` は参照先が `home_cell` だとスキップし、`id_of` が `Z` と `Y` に別番号を振るためグループキーが一致しません。
  - **再現・影響:** `findall(Y-Z-L, setof(1, (Y = Z ; Z = Y), L), R)` が `[_G1-_G1-[1]]` ではなく `[_G1-_G1-[1], _G2-_G2-[1]]` の 2 グループに分裂・重複（実機確認済み）。
  - **修正方針:** 証人キー符号化時に、同値になった証人集合を正規代表元（最若 `homes` 添字または解内出現順でのバリアント番号付け）へ写像する。

### C-04
- [ ] **`C-04` `mosatest`: `forall/2` 内の `halt/0,1` でヌルポインタ参照による SIGSEGV クラッシュ**
  - **箇所:** `src/machine/lgt_exec.cpp:598-601, 684-690, 723-728`（参照: `src/core/heap.cpp:111-118`）
  - **原因:** `exec_forall` が `StopKind::Halt` を `Tri::Throw` 扱いする際、`env.stop.exception` がデフォルト値の `Cell{0}`（`Tag::Ref`, アドレス `0`）のまま残ります。`error(...)`/`errors([...])` 期待ケースでは `from_env` → `thrown_error` → `error_ball` で `heap.deref(Cell{0})` が呼ばれ、`nullptr` を逆参照します。
  - **再現・影響:** `test(t, error(instantiation_error)) :- forall(halt(0), true).` で SIGSEGV。
  - **修正方針:** `exec_forall` で `StopKind::Halt` と `StopKind::Exception` を分離し、`Halt` 時は `Tri::Abort` 等として安全に不合格処理する（`H-36` とあわせて整理）。

---

## High

### コア・メモリ安全・算術/順序

- [ ] **`H-01` `IrTerm::release`（`noexcept`）内のヒープ確保により OOM 時に `std::terminate()` で即死**
  - **箇所:** `src/core/ir.cpp:46-56, 67-68, 90-102`, `include/mosa/ir.hpp:59-63, 68-70`
  - **原因:** `~IrTerm()` および `operator=(IrTerm&&) noexcept` が呼ぶ `release_deep` 内で `std::vector<std::vector<IrTerm>> pending` を確保するため、深さ 64 以上の `IrTerm` 構築中の `std::bad_alloc` 巻き戻しで再度 `bad_alloc` が起き `std::terminate()` します（ADR 0010 違反）。
  - **修正方針:** 子ノードの連結に既存の `args` バッファ自体をワークスタック（侵入的キュー／スワップ消費）として再利用し、破棄パスでの新規ヒープ確保を完全にゼロにする。

- [ ] **`H-02` `unify.cpp` の `Attempt::seen` が `--heap-max` を完全に迂回し $O(N^2)$ で OOM キラーを誘発**
  - **箇所:** `src/core/unify.cpp:24, 36-44, 61-86`
  - **原因:** 循環項単一化の `Attempt::seen`（`std::unordered_set`）と `Todo` スタックが C++ ヒープ上に無制限に確保され、`Heap::limit()` / `Heap::hold()` を参照しません。
  - **再現・影響:** `--heap-max 1` で互いに素な周期を持つ 2 本の巡回リスト（計約 625 KiB）を単一化すると、`seen` が約 16 GiB 以上確保して OS OOM キラーを誘発。
  - **修正方針:** `seen` の増分語数を `Heap::limit()` と突き合わせて超過時に `ResourceLimit("heap_limit")` を送出する（または union-find 方式へ移行し計算量・メモリを $O(N)$ に抑える）。

- [ ] **`H-03` `nb_setval/2` の `--heap-max` 超過時に `globals` と `Heap::held_` が巻き戻らず、同一 `Machine` / REPL が永久使用不能**
  - **箇所:** `src/builtins/global_vars.cpp:35-49` (`run_setval`), `src/machine/gc.cpp:255-262` (`hold_answer_words`)
  - **原因:** `run_setval` が新値を `globals` へ格納して旧値を `release` した後に `hold_answer_words` を呼ぶため、上限超過後も `globals` と `heap.held_ > heap.limit_` が残留し、以後の全問い合わせが即 `heap_limit` 停止します（実機確認済み）。
  - **修正方針:** 書き換え前に `heap.held() - old_words + words + heap.size() > heap.limit()` を検査して超過時は状態を変更せず `ResourceLimit("heap_limit")` を送出する。

- [ ] **`H-04` `compare/3`・`@</2` 等で循環項の標準順序が推移律（Strict Weak Ordering）を満たさず `sort/2` で C++ UB**
  - **箇所:** `src/builtins/order.cpp:132, 158-182`, `src/builtins/lists.cpp:73, 163`
  - **原因:** DFS（第 1 引数優先）＋訪問済みペア集合（`PairSeen`）による比較が三すくみ（`CA @< CC @< CB @< CA`）を起こし、`std::stable_sort` の要件（Strict Weak Ordering）に違反して入力順でソート結果が変わります（実機確認済み）。
  - **修正方針:** 有限状態の非決定性比較や DFS＋ペアメモではなく、有向グラフの正規形（最小オートマトン／ホップクロフト分割または反復精緻化による辞書式比較）等の推移的な全順序を導入する。

### 実行エンジン・コンパイラ・ネイティブ・デバッガ・モジュール

- [ ] **`H-05` `rt::interpret_clause` の生添字参照＋`take_over` の `parked` 未検査＋`scans_clauses` の `Pick::Native` 漏れによる別節誤実行**
  - **箇所:** `src/machine/native.cpp:298-307`, `src/machine/load_clauses.cpp:34-47`, `src/machine/load_directive.cpp:545-552`, `src/builtins/database.cpp:200-203`, `src/machine/choice.cpp:155-156`
  - **原因:** (1) `rt::interpret_clause` が `predicate->abolished`・`clause.dead()`・世代を見ず `clauses[clause - 1]` を直接呼ぶ、(2) `take_over` が `machine.parked` を検査しない（`load_directive.cpp:546` のコメントとも矛盾）、(3) `scans_clauses` が `Pick::Native` を含まないため古い節が物理削除される。
  - **再現・影響:** 翻訳実行ファイルで `Pick::Native` 積載中に指令ゴール経由で再 `consult` すると `take_over` をすり抜け、バックトラック時に新定義の別節を誤実行（`mosa` と不一致）。
  - **修正方針:** `take_over` で `machine.parked` も検査し、`scans_clauses` に `Pick::Native` を追加し、`rt::interpret_clause` に論理更新ビュー／生存検査を導入する。

- [ ] **`H-06` `rollback_preds` が述語削除時に `detach_native` を呼ばず、消滅述語が `NativeCall::proc` からゾンビ実行される**
  - **箇所:** `src/machine/load_clauses.cpp:425-428`, `src/machine/native.cpp:87-94, 190-198, 268-281`, `src/machine/load.cpp:254`, `src/machine/engine.cpp:163-168`
  - **原因:** 失敗ロード途中で `attach_bundled_library` された述語を `rollback_preds` が `erase_if` で削除する際、`detach_native` を呼ばないため他単位の `unit.calls` に非 null の関数ポインタが残り、さらに `native == nullptr` で早期 return する `detach_native` の仕様により以後も消去されません。
  - **再現・影響:** `mosac` 実行ファイルでロード失敗・ロールバックされたはずの `lists:append/3` 等がそのまま実行成功する。
  - **修正方針:** `rollback_preds` の述語削除ループ内で各述語に対し `detach_native`（および全 `NativeUnit::calls` の該当エントリ無効化）を必ず実行する。

- [ ] **`H-07` `Pick::CallCleanup` バックトラックおよびデバッガ `undo_box` の `apply_catches` 漏れにより、`catch/3` が `armed == false` のまま後始末例外がすり抜ける**
  - **箇所:** `src/machine/choice.cpp:316-321`, `src/machine/debug_box.cpp:81-87, 115-137`, `src/machine/engine.cpp:610-613`
  - **原因:** `Pick::CallCleanup` バックトラック（`choice.cpp:316-321`）およびデバッガ `Redo` ポートでの `f`/`r` 入力時の `undo_box`（`debug_box.cpp:81-87`）が `apply_catches` を呼ばずに `pending_cleanups` を積むため、`run_loop` の `settle_cleanups` 実行時に外側の `Pick::Catch` が `armed == false` のまま残ります。
  - **再現・影響:** `trace, catch(setup_call_cleanup(true, (true;true), throw(boom)), boom, ...), fail.` で `Redo` ポートにて `f` または `r` を入力すると `catch/3` を素通りし未捕捉例外になる（実機確認済み）。
  - **修正方針:** `choice.cpp:316-321` と `undo_box`（または `trim_stack` / `settle_cleanups` 前段）で、戻る水位または残存選択点に応じた `apply_catches` を確実に実行する。

- [ ] **`H-08` `compile.cpp` の `kDeferAt`（63,488 スロット）超で `blocks`/`defers` が `catch/3`・`call/N`・`once/1`・`\+/1`・`if/3` を透過せず、M13 巡回ゴール検出を完全回避する**
  - **箇所:** `src/machine/compile.cpp:91-97, 101-104, 162-178, 181-216, 285-286, 326`
  - **原因:** `refs.size() >= kDeferAt` 以降、`skeleton_children` が `,`, `;`, `->`, `*->`, `:` のみ辿り `catch/3`/`call/N`/`once/1`/`\+/1`/`if/3` を非ブロックとみなして `late_goal` へ送り、`late_goal` が `note_back` のみ呼ぶため戻り辺・ラップ循環が素通りします。
  - **再現・影響:** 63,488 ゴール連言の末尾に `call(G)` や `catch(G, ...)` を置いた循環ゴールがエラーにならず無限ループや副作用漏洩を起こす。
  - **修正方針:** `skeleton_children`（および `leaf_blocks`）で `catch/3`・`call/N`・`once/1`・`\+/1`・`if/3` の子ゴール・戻り辺検査も正しく伝播させるか、`late_goal` 前段でも `wraps_back` / 経路判定を行う。

- [ ] **`H-09` `compile.cpp` の `runs_late` が `catch/3` の巡回検出をすり抜け、`catch/3` 自身が `resource_error(cyclic_term)` を捕捉して成功してしまう**
  - **箇所:** `src/machine/compile.cpp:128-133, 162-178, 283-284, 325`
  - **原因:** `catch((X, G), _, true)` の第 1・第 3 引数に未束縛変数や非 callable があると `runs_late` が真になり `late_goal` に回され、外側 `catch` ノードへの戻り辺を見落とします。
  - **再現・影響:** `G = catch((X, G), _, true), call(G).` が未捕捉 `resource_error(cyclic_term)` にならず、内側で起きた同エラーを外側 `catch` 自身が捕捉して `true.` で成功する（実機確認済み）。
  - **修正方針:** `runs_late` 経路へ回す前に `Body` / `Recovery` の構文・巡回検査（`goal_path` 上の外側 `catch` への戻り辺チェック）を完了させる。

- [ ] **`H-10` `:- meta_predicate` の `collect_heads` が無制限 C++ 再帰を行い、深い連言でスタックオーバーフロー (SIGSEGV)**
  - **箇所:** `src/machine/load_directive.cpp:458-472`
  - **原因:** `,` とリスト展開が素の C++ 再帰（ADR 0011 対象漏れ）。
  - **再現・影響:** `ulimit -s 1024` 環境で 30,000 段の連言 `:- meta_predicate (((...))).` を読み込むと SIGSEGV（実機確認済み）。
  - **修正方針:** `collect_sequence` 等と同様に明示的作業スタックを用いた反復処理に書き換える。

- [ ] **`H-11` `dcg.cpp` の `Translator::nonterminal` が 0 引数非終端記号 `'.'` を `Tag::Str`（`'.'/2`）として生成しヒープ不変条件を破壊、また `max_arity`（1024）を超過可能**
  - **箇所:** `src/machine/dcg.cpp:220-238`, `src/builtins/dcg_translate.cpp:11-33`
  - **原因:** (1) `args.size() == 2 && name == intern(".")` を検査せず `heap.structure` を呼ぶため、`Tag::Lis` でない不正な `'.'/2` 構造体が生成される（`unify`・`index` の不変条件違反）、(2) 差分リスト 2 引数を足した後のアリティが `1024` を超えても `representation_error(max_arity)` を返さない。
  - **再現・影響:** `expand_term(('.' --> [a]), C), C = ([S0|S] :- S0 = [a|S])` が失敗。`functor(F, f, 1024), expand_term((F --> [a]), C)` でアリティ 1026 が作られる（実機確認済み）。
  - **修正方針:** `nonterminal` でアリティ上限 1024（+2 後）を検証して `representation_error(max_arity)` を送出し、`'.'/2` 生成時は `heap.list(args[0], args[1])` を使用する。

- [ ] **`H-12` `:- module(system, ...)` / `:- module(user, ...)` が拒否されず、`system` への述語注入および `user` の既存 import 全消去が可能**
  - **箇所:** `src/module/qualify.cpp:157-192` (`declare_module`), `src/machine/load_directive.cpp:527-542`
  - **原因:** `declare_module` が予約モジュール `system`・`user` を拒否せず既存 `Module` の `exports`/`imports`/`ops`/`library` 等を全消去・書き換える。
  - **再現・影響:** `:- module(system, [p/0]). p.` で全モジュールから無修飾可視な述語を注入可能。`:- module(user, [p/0]).` で既存の `user` 取り込みが全消去される（実機確認済み）。
  - **修正方針:** `declare_module` で `atom == machine.system_module || atom == machine.user_module`（場合により `user` 許否仕様を確認）を `permission_error(create, module, name)` で拒否する。

- [ ] **`H-13` `meta_predicate` の `^` 指定子 (`MetaArg::Kind::Caret`) が `M:(X^G)` と外側に `:` を付けるため、`bagof/3`・`setof/3` ラッパーが常に `existence_error` で壊れる**
  - **箇所:** `src/module/meta.cpp:123-135`, `src/builtins/solutions.cpp:160-170, 690-695`
  - **原因:** `X^p(X, Y)` を `X^(caller:p(X, Y))` ではなく `caller:(X^p(X, Y))` に修飾するため、`solutions.cpp` の `strip_caret` が `^/2` を認識できず `(^)/2` 呼び出しになる。
  - **再現・影響:** `:- meta_predicate my_bagof(?, ^, -).` で `bagof/3` を呼ぶと `existence_error(procedure, M:(^)/2)` で失敗（実機確認済み）。
  - **修正方針:** `meta_argument` で `Kind::Caret` のときは `^/2` の鎖を辿り、内側の実ゴールに対して `qualify_goal` を適用する（または `strip_caret` 側の文脈引き継ぎ規則と整合させる）。

- [ ] **`H-14` `spy/1`・`nospy/1`・`spied_call` が `as` 別名取り込みの述語名を取り違え、別述語をスパイ／スパイ不発／重複登録を起こす**
  - **箇所:** `src/builtins/debugger_pred.cpp:62-67, 131-146, 368-380`
  - **原因:** `key_for` が定義側の `found->name` ではなく別名 `name` を使って `SpyKey{found->module, name, arity}` を作り、`visible_keys` も `imports` の別名を見ず、`spied_name` も別名を除外する。
  - **再現・影響:** `use_module(m, [p/1 as q])` 後に `spy(q/1)` で無関係な `m:q/1` がスパイされ、`spy(q)` は見つからず、`spy(m:p/1)` でも `q(X)` が素通りする（実機確認済み）。
  - **修正方針:** `key_for` は `found->name` を使用し、`visible_keys` と `spied_call`（`spied_name`）でも明示的 `imports` の別名から元述語解決を行う。

### 読み書き（Read / Write / Unicode）

- [ ] **`H-15` `Reader::absorb_full_stop` が `EndFullStop` 時に `has_pending_` を消さず、`Reader::next()` が無限ループ／`:- if(fail).` 読み飛ばしが破綻する**
  - **箇所:** `src/read/reader.cpp:289-295, 326-332`, `src/machine/load.cpp:495-505`
  - **原因:** `offending.token.kind == TokenKind::EndFullStop` のとき `has_pending_ = false;` の前に早期 return するため、次の `next()` 呼び出しで直前の `EndFullStop` を再読みしオフセットが進まない。
  - **再現・影響:** 同一 `Reader` で `"f(a. ok."` を読むと無限ループ、`:- if(fail). f(a. :- endif.` が `cond_unclosed` で失敗（実機確認済み）。
  - **修正方針:** `EndFullStop`（および `End`）判定直前に `has_pending_ = false;` を実行する。

- [ ] **`H-16` `Writer` が同優先度の `yfx`/`yf` 左被演算子にある `fy`/`xfy` へ括弧を付けず、`writeq`→`read` で項がサイレントに破壊される**
  - **箇所:** `src/write/writer.cpp:389-392, 537-545, 562-580`
  - **原因:** `push_op` が `Yf`/`Yfx` の左被演算子に `allow_equal = true` を渡すため、同優先度で右に貪欲結合する `fy`/`xfy` に括弧が付かず結合が逆転する（例: `'+'(fy(a), b)` → `fy a+b` → `fy(+(a, b))`、`yfx(xfy(1, 2), 3)` → `1 xfy 2 yfx 3` → `xfy(1, yfx(2, 3))`）。
  - **修正方針:** 左被演算子の結合時に同優先度右結合（`fy`/`xfy`）の演算子には括弧を付与する（ISO 6.3.4 / 7.10.5 準拠）。

- [ ] **`H-17` `Reader::can_start` が単独トークン `;` を拒否するため、標準演算子のみで正当な ISO 項や `writeq` 出力が誤解析・破壊される**
  - **箇所:** `src/read/reader.cpp:159-175, 238-241`
  - **原因:** `TokenKind::Solo` に対する `can_start` に `;`（6.4.2 の name token）が含まれておらず、`\+ ;(a, b).` 等で `\+` が裸アトムとして確定し `;(\+, ','(a, b))` に化ける（`writeq('\+'(';'(a, b, c)))` の往復も破壊、実機確認済み）。
  - **修正方針:** `can_start` で `;`（演算子以外の位置・単独アトム先頭および関数表記先頭）を受理する。

- [ ] **`H-18` `Reader` が裸の演算子アトムを優先度 0 として扱い、ISO 6.3.4.2 違反の式および `|(a, b)`（6.3.3 違反）を受理する**
  - **箇所:** `src/read/reader.cpp:114-118, 217-242, 259-263`
  - **原因:** 演算子でもあるアトムが演算子の被演算子として現れた際、優先度 `1201` ではなく `0` を返すため `= = = .` や `a + + .` が通り、また単独 `|` に `parse_name` を許すため `op(1105, xfy, '|')` 下で `|(a, b)` が通る（実機確認済み）。
  - **修正方針:** 演算子テーブルに登録のある裸アトムの優先度を ISO 6.3.1.3 / 6.3.4.2 通り `1201` にし、単独トークン `|` の後ろに `(` が続く関数表記を拒否する。

- [ ] **`H-19` `Writer::spell_operator` が前置・後置演算子 `.` を引用せず、`writeq` 出力が読み戻し不能・サイレント切り詰めになる**
  - **箇所:** `src/write/writer.cpp:401-405`
  - **原因:** `name == "."` を常に未引用の `"."` で書くため、前置 `.` 後の空白や後置 `.` 後の空白で `EndFullStop` として解釈され `'.'(a) = b` の読み戻しが `a.` で打ち切られる（実機確認済み）。
  - **修正方針:** 演算子 `.`（特に後続が空白やレイアウト・入力末になりうる前置／後置・空白必須状況）に対して適切に引用 `'.'` する（2 項ドットやコンマ等への影響がないよう判定を分ける）。

- [ ] **`H-20` `Lexer::scout` が `char_conversion` 下で引用・ブロック注釈の内部状態を `Inside::None` に誤リセットし、`user_input` の `read/1` がハングする**
  - **箇所:** `src/read/lexer.cpp:292-315`, `src/read/lexer_literal.cpp:392-403`
  - **原因:** 引用符等が `char_conversion` で空白等に写像された入力で引用途中末尾に単一 `'` が来ると、`quoted_body` が次の `''` を先読みできず閉じたと誤認して `End` を返し、引用内部位置のまま `state.inside = Inside::None` にリセットされる（実機ハング確認済み）。
  - **修正方針:** `scout` の `quoted_body` 継続判定でソース末尾の単一引用符による終了時に本当に閉じたか（あるいは変換前後の状態）を正しく維持し、未確定末尾では引用内部状態を保持する。

### I/O・ストリーム・組み込み Part 2

- [ ] **`H-21` 空アトム `''` が「別名なしストリーム」と衝突し、無関係なストリームを乗っ取り・閉鎖し、`alias('')` が壊れる**
  - **箇所:** `src/machine/stream_state.hpp:41`, `src/builtins/streams.cpp:265-270, 294-299, 366-370, 442-450`, `src/builtins/stream_prop.cpp:54-62, 120`, `src/builtins/chars.cpp:152-160`, `src/builtins/bytes.cpp:60-68`, `src/builtins/read_pred.cpp:97-105`, `src/builtins/write_pred.cpp:110-118`
  - **原因:** 「別名なし」を `Stream::alias == ""` で表現しているため、`open_string('secret', S), get_char('', C), close('')` で無関係なストリームが操作・閉鎖でき、逆に `alias('')` が `stream_property` や衝突判定で破綻する（実機確認済み）。
  - **修正方針:** `Stream::alias` を `std::optional<std::string>` に変更し、全 6 箇所の別名検索関数を共通ヘルパー化する。

- [ ] **`H-22` `streams.cpp` (`settle_same_file`): 同一ファイルを開く 2 つの出力ストリームでファイル内容が破損する**
  - **箇所:** `src/builtins/streams.cpp:490-541`, `src/machine/stream_state.hpp:46-49`
  - **原因:** `settle_same_file` が `!stream.unsaved` の他ストリームをスキップするため、他ストリーム `S2` による上書き後も `S1.on_disk` が古い位置のまま残り、後の `S1` 追記保存で先頭が `S2`・末尾が `S1` の破損ファイルになる（実機確認済み）。
  - **修正方針:** `settle_same_file` で `!stream.unsaved` によるスキップをやめ、同一ファイルを指す他の開いた出力ストリームすべての `on_disk` を 0（および `unsaved = false`）にリセットする。

- [ ] **`H-23` `read_pred.cpp` (`intake_term` / `pull_to_mark`): ファイルストリームでの `read/1,2`・`read_term/2,3` がチャンク遅延読みを壊し、ファイル全体をメモリへ読み込む**
  - **箇所:** `src/builtins/read_pred.cpp:411-452`, `src/builtins/streams.cpp:655-672`
  - **原因:** `pull_to_mark` が 1 バイトずつ読む `user_input` 前提でチャンク末尾 2 文字（`may_end_before_last`）のみを検査するため、64 KiB〜8 MiB 単位で読むファイルストリームではチャンク先頭に `a.\n` があっても認識せずファイル末尾または `heap_limit` まで読み込み続ける（実機確認済み）。
  - **修正方針:** `pull_to_mark` ではなく、読み取ったチャンク全体を `Lexer::scout`（または直接 `Reader` 再試行）で検査し、チャンク内のどこかに完全な項の終端が見つかれば追加入力要求を止める。

- [ ] **`H-24` `write_pred.cpp` (`portray_ready`): 別モジュールが `portray/1` を定義していると `print/1,2` や `format('~p', ...)` が `existence_error` で落ちる**
  - **箇所:** `src/builtins/write_pred.cpp:468-476, 519-520`
  - **原因:** `portray_ready` がモジュールを問わず `portray/1` の存在を確認する一方、`apply_portray` は常に `machine.user_module` で呼ぶため、`user:portray/1` 未定義時に `existence_error` となる（実機確認済み）。
  - **修正方針:** `portray_ready` で `predicate.module == machine.user_module`（または標準可視性ルール）を条件にする。

- [ ] **`H-25` `write_pred.cpp` (`apply_portray`) / `writer.cpp`: `print/1,2` が未束縛変数に対しても `portray/1` を呼び、呼び出し元の変数を破壊的に束縛する**
  - **箇所:** `src/builtins/write_pred.cpp:502-520`, `src/write/writer.cpp:499-518`
  - **原因:** `Printer::render` が `heap_.unbound(term)` 判定より前に `portray` フックを呼ぶため、`portray(date(Y,M,D))` 等が定義されていると項中の未束縛変数にマッチして破壊的に束縛する（実機確認済み）。
  - **修正方針:** `Printer::render` で `heap_.unbound(term)` の場合は `portray` フックを呼ばない。

- [ ] **`H-26` `Standard` ストリーム（`user_output` / `user_error` / `user_input`）が全入出力バイト列を `Stream::bytes` に永久保持し、メモリリークおよび `stream_byte_budget` 枯渇を起こす**
  - **箇所:** `src/builtins/write_pred.cpp:233-247`, `src/builtins/chars.cpp:341-349, 405-413`, `src/builtins/streams.cpp:89-97, 644-650`
  - **原因:** `reposition(false)` の標準ストリームで過去バイト列を一切参照しないにもかかわらず `stream.bytes` へ永久蓄積し、`stream_bytes_used` が `--heap-max` 予算から差し引くため、stdout 出力や stdin 読込の継続で後続処理が `heap_limit` 停止する（実機確認済み）。
  - **修正方針:** 標準出力・標準エラーへの書き込み時は `stream.bytes` に溜めず即時出力・破棄し、標準入力も `cursor` より前の消費済みバイトを適宜先頭から解放する。

### コード生成（`mosac`）・プラットフォーム

- [ ] **`H-27` モジュール名マングリングによる C++ 予約語衝突・`main.cpp` 上書き・大文字小文字区別なし FS 衝突**
  - **箇所:** `src/codegen/emit.cpp:379-382`, `src/codegen/project_main.cpp:171`, `src/codegen/mangle.cpp:15-38`, `src/codegen/project.cpp:225-234`, `src/codegen/units.cpp:87`
  - **原因:** `unit_space` が `mosa_gen::m` + `mangle(module)`、`unit_stem` が `m` + `mangle(module)` を生成するため、`utable` → `mutable`（予約語衝突）、`ain` → `main.cpp` 上書き、APFS/NTFS での `'Ain'` や `foo`/`'Foo'` 衝突が起きる。
  - **修正方針:** 名前空間接頭辞に C++ 予約語と絶対に衝突しない形（例: `mod_<mangled>` 等、ADR 確認のうえ決定）を用い、出力ファイル名もエントリ `main.cpp` や大文字小文字差で衝突しない一意接尾辞／エスケープを付与する。

- [ ] **`H-28` `translate_program` の `load_catalogs(*machine)` がユーザープログラムと同一の `Machine` を汚染する**
  - **箇所:** `src/codegen/project.cpp:59-71, 153-166, 257-262, 290-305`
  - **原因:** ユーザープログラムが `lists`・`format`・`messages_ja`・`messages_en` のいずれかをモジュール定義していると、同一 `Machine` への `load_catalogs` がユーザー側のモジュール `exports`/`file` を上書きして翻訳単位脱落や `mosac_catalog_missing` を引き起こす。
  - **修正方針:** `units.cpp` や ADR 0007 amendment 3 と同様に、メッセージレンダリング用とカタログ収集をユーザープログラム用 `Machine` から分離する。

- [ ] **`H-29` `cmake_path` の固定角括弧デリミタによる CMake インジェクション**
  - **箇所:** `src/codegen/project_main.cpp:101-103, 109-110, 120`
  - **原因:** パス内に `]==]` が含まれているかを検査せず固定で `[==[...]==]` で囲うため、細工されたディレクトリ名で生成 `CMakeLists.txt` の引数終端が破られ任意 CMake コマンドが実行され得る。
  - **修正方針:** 入力パス内に現れない長さの `=` 群を動的に選択する（例: `]=+]` が出なくなるまで `=` を増やす）。

- [ ] **`H-30` `emit_body.cpp` の深い制御構造・長い連言における C++ 再帰スタックオーバーフロー**
  - **箇所:** `src/codegen/emit_body.cpp:163-228, 309-378, 457-486`
  - **原因:** `translatable_body`・`goal_view`・`flatten`・`count_body`・`emit_seq` 等が素の C++ 再帰（1 ゴールにつき 6 段の相互再帰）であり、16-bit 状態数上限よりはるかに少ない約 500〜1,000 ゴール（Windows 1 MiB スタック）で `mosac` 自身がクラッシュする。
  - **修正方針:** インタプリタ側 `compile.cpp` と同様に明示的スタックを用いた反復処理へ書き換える（`plain_states` の $O(N^2)$ キー複製も併せて改善）。

- [ ] **`H-31` `string_literal` に文字列長分割がなく、長いアトムで生成 C++ がコンパイル失敗する**
  - **箇所:** `src/codegen/emit.cpp:351-353, 363-367, 396, 458-477`
  - **原因:** UTF-8 1 バイトが `\ooo` で 4 文字に膨らむにもかかわらず単一リテラルで出力するため、日本語約 1,400 文字超で MSVC C2026（16,380 バイト制限）や GCC/Clang `-Werror=overlength-strings`（64 KiB 超）によりビルド失敗する。
  - **修正方針:** `trace_text` と同様に文字／配列初期化子分割などにより単一文字列リテラルの長さを一定上限以下に抑える。

- [ ] **`H-32` `find_toolchain` で `probe_version` および `cmake --version` に `vcvarsall` 環境（`env`）が渡されていない**
  - **箇所:** `src/platform/toolchain.cpp:244-259, 276-285, 422-439`
  - **原因:** Windows で `vcvarsall.bat` から得た `env` で `cl.exe`/`cmake.exe` を見つけたにもかかわらず、バージョン確認の `capture(argv)` に `env` を渡さず親環境のまま起動している。
  - **修正方針:** `capture` に `const Environment*` を渡せるようにし、MSVC 検出後の `probe_version` と `cmake --version` 呼び出しに `&env` を渡す。

### テスト基盤・CI・テストランナー (`mosatest`)

- [ ] **`H-33` POSIX の終了コード mod 256 折り返しによる C++ テストの偽陽性（特に `writer_golden_test` は全件が 256 の正確な倍数）**
  - **箇所:** `tests/cpp/harness.hpp:21`, `tests/cpp/writer_golden_test.cpp:38, 195, 210`, 他 `tests/cpp/*.cpp` 内計 82 箇所の `return mosa_test::failures();`
  - **原因:** 生の失敗件数を `main` の戻り値に直結させているため、POSIX 環境で失敗件数が 256 の倍数（`writer_golden.txt` は厳密に 4,864 行 = 19×256、`kOperatorAtoms` も 256 検証）になると終了コード `0` で合格と誤判定される。
  - **修正方針:** `mosa_test::exit_code()` 等を導入するか、全 82 箇所の戻りを `mosa_test::failures() == 0 ? 0 : 1` に統一する。

- [ ] **`H-34` `mosac_heap_limit` が TTY 環境下の `ctest` で REPL に入り 120 秒タイムアウト失敗する**
  - **箇所:** `tests/mosac/heap_limit_test.cmake:34-38`, `src/machine/session.cpp:507-519`
  - **原因:** `mosa --heap-max 16 -g main heap_grow.pl` に `-t halt` も `INPUT_FILE` も渡さないため、ローカル端末から `ctest` を実行すると `tty == true` で `interactive = true` となり、ヒープ上限停止後に `?- ` プロンプトで入力待ちハングする（本レビューで再現確認）。
  - **修正方針:** `heap_limit_test.cmake` の非 REPL チェックで `-t halt`（または `INPUT_FILE` による非 TTY 化）を指定する（同様の `-g` テスト全体も併せて点検）。

- [ ] **`H-35` `.gitignore` 対象の `tests/tmp/` への configure 時固定フィクスチャ生成と、`message_ops_gc` のフォールバックによる黙殺パス**
  - **箇所:** `tests/tests.cmake:259-287, 355-358`, `tests/cpp/message_ops_test.cpp:52-54`, `lib/messages_en.pl:6`
  - **原因:** (1) 3 テストの入力ファイルが CMake configure 時のみ `tests/tmp/` へ書き出されるため、`tests/tmp/` 掃除後の `ctest` で失敗する。(2) `message_ops_gc` は文面が本番 `lib/messages_en.pl` と同一なため、ファイル消失時もフォールバックで合格してしまう。(3) `library_ops` の `badops.pl` パス埋め込みが単一引用エスケープされていない。
  - **修正方針:** フィクスチャを `CMAKE_BINARY_DIR` 配下またはテスト実行時生成に移し、`message_ops_gc` には本番と識別できる固有文面を使ってフォールバック誤合格を防ぐ。

- [ ] **`H-36` `lgt_exec.cpp` で `StopKind::Halt` や `scratch_ok` 内の例外・ヒープ上限が `Tri::No`（失敗）に潰れ、`false` / `all(...)` テストが偽合格する**
  - **箇所:** `src/machine/lgt_exec.cpp:458-480, 548-552, 717-735`, `src/machine/lgt_judge.cpp:416-431`, `src/machine/lgt_copy.cpp:92`
  - **原因:** `exec_plain` と `retry_right` が `StopKind::Halt` を `Tri::No` に潰し、また選択点生存中の `exec_plain` が `bool` 返しの `lgt_scratch_ok` を使うため、後続ゴールの例外・`halt`・`ResourceLimit` がすべて失敗扱いになり `false`/`all` テストを偽合格させる。
  - **修正方針:** `StopKind::Halt` と `scratch_ok` の停止理由（例外・`Halt`・`ResourceLimit`）を正確に伝播させ、独立 `Tri` 状態として扱う。

- [ ] **`H-37` `from_env` が `error`/`errors`/`ball` 期待時の本体成功を拒否せず `lgt_finish` に流し任意ゴール実行・偽合格を招く（かつ `ball/1` の正常送出が常に失敗）**
  - **箇所:** `src/machine/lgt_exec.cpp:710-746`, `src/machine/lgt_judge.cpp:433-440, 519-541`
  - **原因:** (1) `env.tri == Tri::Throw` 分岐に `LgtKind::Ball` がなく `ball(...)` テストが常に落ちる。(2) 例外期待なのに本体が `Tri::Ok` で成功した場合に `lgt_finish` → `scratch_ok(want.detail)` に流れ、エラー項やエラーリストを Prolog ゴールとして実行してしまい `ball(true)` 等が偽合格する。
  - **修正方針:** `from_env` で `LgtKind::Ball` を処理し、`Error`/`Errors`/`Ball` 期待で `env.tri != Tri::Throw` のときは即座に実際の結果（`"true"` / `"fail"`）を設定して不合格にする。

- [ ] **`H-38` `goal_text` の括弧不足により、トップレベル `;` を持つ `true(Assertion)` テストが表明失敗時にバックトラックして偽合格する**
  - **箇所:** `src/machine/lgt_file.cpp:40-45`, `src/machine/diff.cpp:119`
  - **原因:** `goal = "(" + item.body + ", !), (" + want.detail + ")"` では `item.body` 内の `;`（優先度 1100）が `, !`（1000）より弱いため `(A ; (B, !))` と解釈され、第 1 解 `A` がカットされず表明失敗時に `B` へバックトラックして偽合格する。
  - **修正方針:** `"((" + item.body + "), !), (" + want.detail + ")"` のように `item.body` を明示的に括弧で囲む。

- [ ] **`H-39` 本体束縛変数を参照する `error(...)` 期待の犯人（culprit）検証が未束縛変数に退化し偽合格を許す**
  - **箇所:** `src/machine/lgt_file.cpp:29-38`, `src/machine/lgt_exec.cpp:384-413, 695-708`
  - **原因:** `thrown_matches` が巻き戻し後に `want.detail` を単体再パースし、また `build_conj` が連続平ゴールを 1 クエリへ統合するため、直前の束縛（`Stream` や `Float` 等）が保存されず未束縛変数となり、誤った犯人でも `lgt_subsumes` が通ってしまう（`lgt_integer_division_2_09/10`, `sics_put_byte_2_09/10`, `lgt_nl_0_02` 等の実スイートが該当）。
  - **修正方針:** 例外期待の本体と期待項の共有変数をあらかじめ組で保持して評価、または各ステップの変数束縛を `env.saved` に保存する境界を設ける。

- [ ] **`H-40` `test/1` 形式の無音ドロップ（ISO 欄実テスト 7 件）・0 件ファイルのロード失敗黙殺・分母縮小を見逃す後退ゲート**
  - **箇所:** `src/machine/lgt_load.cpp:1, 267-277`, `src/machine/lgt_file.cpp:354-358`, `src/machine/iso_suite.cpp:144-149, 303-307`
  - **原因:** `test_arity` が `test/1` を無視するため ISO 範囲の実テスト 7 件（`dynamic_1` 3 件、`multifile_1` 3 件、`iso_operators_15` 1 件）が未計上で黙殺され、また読み込み失敗時に分母が縮んで合格率が上がる現象を `regressed` が検知できない。
  - **修正方針:** `test/1` の解釈を実装し、読み込み失敗時は既知／ファイル全体の失敗を正確に計上し、`regressed` ゲートで分母減少や絶対合格数減少も拒否する。

- [ ] **`H-41` `tests/pl` ランナー（`suite.cpp`）のエラー照合が双方向単一化（`unify`）を使用しており、未束縛エラー項を偽合格させる**
  - **箇所:** `src/machine/suite.cpp:189-196, 283-292`
  - **原因:** `unify_formal` が `lgt_subsumes` ではなく双方向 `unify` を行うため、実装が未束縛エラー項を返しても偽合格する。また `error/2` で包まれない生の例外も許容してしまう。
  - **修正方針:** 期待 `Formal` が実際 `Formal` を単方向包摂（`subsumes`）することを確認し、標準エラーは `error(Formal, _)` 形式を厳格に検証する。

- [ ] **`H-42` 差分テスト（`mosatest --diff`）でインタプリタ／翻訳間の重要乖離が未検出のまま 100% 一致となる**
  - **箇所:** `src/machine/diff.cpp:94, 174-219, 253-263`, `src/machine/lgt_file.cpp:280`
  - **原因:** (1) `stop.more`（決定性／余分選択点）を比較せず通常ゴールも 1 解しか取らない。(2) `.lgt` の合格行が `"<name> pass"` のみで実際の結果・例外・束縛・`Context` を比較しない。(3) 末尾 `:- module(...)` ファイルへ `'$mosa_diff_goal'` を直結し両側同一エラーで誤一致する。
  - **修正方針:** `stop.more` と全解（または代表結果＋決定性フラグ）を比較し、`.lgt` でも観測結果テキストを出力・比較し、差分ラッパーは明示的に `user:` コンテキストへ切り替えて定義する。

---

## Medium

### コア・メモリ管理

- [ ] **`M-01` `AtomTable::intern` の例外安全性欠如による永続的データ不整合および範囲外読み出し** (`src/core/atom.cpp:60-62, 72, 74`)
  - `names_.push_back` 後に `ascii_.push_back` や `ids_.emplace` が `std::bad_alloc` を投げるとサイズ不整合が永続化し、`ascii(id)` がヒープ範囲外読み出し（UB）となる。
- [ ] **`M-02` 7 引数版 `unify(..., std::vector<Cell>& bound)` の例外安全性破綻** (`src/core/unify.cpp:132-150, 166-173`)
  - `unify_attempt` 成功確定後に無保護の `bound.emplace_back` が `bad_alloc` を投げると束縛とトレイルが残留する。
- [ ] **`M-03` `unify` の公開 API で `trail_mark != trail.slots.size()` の場合にトレイル破壊または NULL 埋めが発生** (`src/core/unify.cpp:140, 147`, `include/mosa/unify.hpp:31, 34`)
  - `trail.slots.resize(trail_mark)` を無条件に実行するため、`trail_mark` が現在サイズと異なると既存記録消去や `nullptr` 埋めが起きる。
- [ ] **`M-04` `Heap::drop_state` の Release ビルド時符号なしアンダーフローと `Heap::release` のコメント・実装矛盾** (`include/mosa/heap.hpp:70-74`, `src/core/heap.cpp:69-74`)
  - `drop_state` が Release で `assert` 消失により `words > state_` で `~2^64` へアンダーフローして機械が永久停止する。一方 `release` はコメントに反して `std::min` クランプしている。

### 読み書き・Unicode・演算子

- [ ] **`M-05` `Lexer` の `0'c`・`0b`/`0o`/`0x` 走査が 1 バイト幅をハードコードしており、マルチバイト `char_conversion` で UTF-8 境界を破壊** (`src/read/lexer_literal.cpp:138, 151, 192-193, 206-207`)
  - 3 バイト文字が `'` や `0` に写像されたとき継続バイトに着地し、`representation_error(character)` や文字化けを起こす（実機確認済み）。
- [ ] **`M-06` 引用された `'-'` の直後の数値を負の数定数として畳んでしまう (ISO 6.3.1.1 / 6.3.4.1 違反)** (`src/read/reader.cpp:227-237`, `include/mosa/lexer.hpp:17-30`, `src/read/lexer_literal.cpp:401`)
  - `'-' 1.` が `-(1)` でなく `-1`、 `'-' 1^2.` が `^(-1, 2)` になる（実機確認済み）。
- [ ] **`M-07` `Lexer::escape_octal` が 8 進エスケープを 3 桁上限に制限 (ISO 6.4.2.1 違反) し、3 桁直後の不正 UTF-8 を `BadEscape` と誤分類** (`src/read/lexer_literal.cpp:505-523`)
  - `'\0101\'` や日本語の 8 進表記が `bad_escape` になる（実機確認済み）。
- [ ] **`M-08` `Lexer::append_escape` が任意の Graphic/Solo 文字のエスケープを受理している (ISO 6.4.2.1 違反)** (`src/read/lexer_literal.cpp:442-447`)
  - ISO の 4 種（`\\`, `\'`, `\"`, `` \` ``）以外の `\+`, `\(`, `\。` 等も受理されてしまう（実機確認済み）。
- [ ] **`M-09` モジュール固有演算子表の `define_local` / `OperatorView::hidden` が優先度 0 で指定子単位ではなく類全体を削除・隠蔽** (`src/read/operator_table.cpp:168-175`)
  - 名前付きモジュールで `op(0, xfx, myop)` とすると同類の `yfx` まで削除・隠蔽する（実機確認済み）。

### ローダ・モジュール・セッション・デバッガ・実行時

- [ ] **`M-10` ローダ (`read_terms`) が一般指令ゴールや `include/1` による `double_quotes`・`japanese_punctuation` の変更を次項へ反映しない** (`src/machine/load.cpp:489-496`, `src/machine/load_directive.cpp:702-708`)
  - `:- (true, set_prolog_flag(double_quotes, atom)). p("abc").` で文字列がアトムにならない（実機確認済み）。
- [ ] **`M-11` 失敗した読み込みのロールバック (`SavedFlags`) が `message_language` と `trace_gc` を復元しない** (`src/machine/load_internal.hpp:225-241`, `src/machine/load_flags.cpp:8-45`)
  - `:- set_prolog_flag(trace_gc, true). :- fail.` 後に変更が残留する（実機確認済み）。
- [ ] **`M-12` REPL (`prompt_loop`) が宣言指令・構文エラー・複数行入力の途中でヒープを切り詰めずリークする** (`src/machine/session.cpp:362-416`)
  - 宣言のみの入力や複数行入力を続けると GC されず `--heap-max 1` で停止する（実機確認済み）。
- [ ] **`M-13` デバッガの `goal_text` がヒープ上の一時構造体を切り詰めないため、ポートでの `w`/`g` 連打や深い `Redo` で `heap_limit` に達する** (`src/machine/debug_port.cpp:50-77, 107-117, 161-183`)
  - 500 引数ゴールのトレース中に `w` 連打でヒープ上限停止する（実機確認済み）。
- [ ] **`M-14` `:- dynamic/1` と `:- meta_predicate/1` が `(:-)/1`・`(:-)/2` を拒否しない** (`src/machine/load_directive.cpp:175, 491`)
  - `:- dynamic((:-)/1).` が成功する一方、`assertz((:- foo))` は静的述語拒否になる（実機確認済み）。
- [ ] **`M-15` `user` とモジュール局所層の `op/3` の組み合わせで、ISO 8.14.3.3 禁止の「同一演算子の中置・後置併存」が成立** (`src/module/module_ops.cpp:23-35, 51-69`, `src/read/operator_table.cpp:177-206`)
  - モジュール内 `xfx` 定義後に `user` へ `xf` 定義すると両方が `current_op` で見える（実機確認済み）。
- [ ] **`M-16` `start_goal` および `run_aside` が実行前に `body_callable`（および `run_aside` の `compiled.cyclic`）を検査せず、前半の副作用が漏洩する** (`src/machine/query.cpp:27-39`, `src/machine/load_directive.cpp:562-581`)
  - `?- (write(x), 1).` や `:- initialization((assertz(x), 1)).` で型エラー前に副作用が確定・出力される（実機確認済み）。
- [ ] **`M-17` `add_import` が `system` 組み込み述語名への別名取り込み (`as`) を拒否しない** (`src/module/import.cpp:114-134, 189-205`)
  - `use_module(library(lists), [reverse/2 as (=)]).` が通って到達不能な別名取り込みが残る（実機確認済み）。
- [ ] **`M-18` `dcg.cpp` の `Translator::rule` がモジュール修飾付き DCG 頭部 `m:p --> [a]` を `':'/4` に変換し、`[a] --> [b]` 等の不正頭部も拒否しない** (`src/machine/dcg.cpp:241-264`, `src/machine/load.cpp:395-399`, `src/builtins/dcg_translate.cpp:11-33`)
  - 頭部の `M:` や非呼出/リスト頭部を検査せずに `+2` 引数の複合項化してしまう（実機確認済み）。
- [ ] **`M-19` DCG の `{!}` が `call(!), S0 = S` へ展開され、外側の節・選言をカットできない (ADR 0024 と ISO 13211-3 の乖離)** (`src/machine/dcg.cpp:208`, `src/builtins/phrase.cpp:38-67`, `lib/dcg.pl:6-7`)
  - `phrase(([a], {!}, [b] ; [a], [c]), [a, c]).` が `true` になりカットが効かない（ADR 0024 改訂検討対象）。

### 組み込み述語 Part 1

- [ ] **`M-20` `is/2`・算術比較: リスト式 (`Tag::Lis`) の `type_error(evaluable, ...)` の culprit が `'.'/2` でなくリスト本体になる (ISO 7.9.1 / 8.6.1.3)** (`src/builtins/arith.cpp:247-250`)
  - `_ is [1]` が `type_error(evaluable, [1])` になる（実機確認済み）。
- [ ] **`M-21` `(**)/2`・`(^)/2`（浮動小数点）: 負の底に対する 2 つの算術バグ (ISO 9.3.1 / IEEE 754)** (`src/builtins/arith.cpp:86-122`)
  - `|fval| >= 2^63` の整数指数誤判定（`(-1.0) ** 9223372036854775808.0` が `undefined`）と、`1.0 / std::pow(fabs(base), mag)` による負指数での早期アンダーフロー（`(-2.0) ** (-1024)` が `0.0`）。
- [ ] **`M-22` `float_fractional_part/1`: `inf` / `-inf` で `float_undefined = error` を無視して `1.5NaN` を返す** (`src/builtins/arith_float.cpp:139-142`)
  - `in[0] - std::trunc(in[0])` の結果に対し `checked()` / `bad_float()` を呼んでいない（実機確認済み）。
- [ ] **`M-23` `call/2..8`: 追加引数後のアリティが `max_arity`（1024）を超えても `representation_error(max_arity)` を出さない (ISO Cor.2 8.15.4.3)** (`src/builtins/control.cpp:59-76, 118`)
  - `functor(T, foo, 1024), call(T, a)` が `existence_error(procedure, foo/1025)` になる（実機確認済み）。
- [ ] **`M-24` `functor/3`: 第 1 引数が非変数のとき、第 3 引数が非整数だと失敗ではなく `type_error(integer, ...)` を送出 (ISO 8.5.1.3)** (`src/builtins/terms.cpp:130-138`)
  - `functor(foo(a), foo, bar)` が `fail` ではなくエラーになる（実機確認済み）。
- [ ] **`M-25` `=../2`: 第 1 引数が非変数のとき、第 2 引数が非リストでも `type_error(list, ...)` を送出しない (ISO 8.5.3.3 b)** (`src/builtins/terms.cpp:248-251`)
  - `foo(a) =.. 4` や `foo(a) =.. [foo|bar]` が `fail` で終わる（実機確認済み）。
- [ ] **`M-26` `retract/1`: 節本体が非 callable のとき `type_error(callable, Body)` を送出する (ISO 8.9.3.3)** (`src/builtins/database.cpp:187-191, 478`)
  - `retract((no_such_pred(_) :- 5))` が `fail` でなくエラーになる（実機確認済み）。
- [ ] **`M-27` `setof/3`・`bagof/3`: ソートと証人グループ検索が $O(N^2)$ / $O(G^2)$** (`src/builtins/solutions_answer.cpp:18-28, 39-49`, `src/builtins/solutions.cpp:560-564`)
  - 挿入ソートと全グループ線形比較により 5,000 要素の逆順 `setof` で約 2.5 秒かかる（実機計測済み）。

### 組み込み述語 Part 2・標準ライブラリ

- [ ] **`M-28` `term_text.cpp` (`read_text`): `term_to_atom/2` が付与する `"\n. "` に `char_conversion` が適用され、項が化ける・構文エラーになる** (`src/builtins/term_text.cpp:85-90`)
  - `char_conversion('\n', b)` 下で `term_to_atom(T, a)` が `T = ab` に、`'.'` 変換時は `syntax_error` になる（実機確認済み）。
- [ ] **`M-29` `stream_prop.cpp`: `stream_property/2` のバックトラック中にストリームを閉じると、閉じたストリームの性質（偽の `end_of_stream(at)` 等）を返し続ける** (`src/builtins/stream_prop.cpp:227-236, 251-266, 507-514`)
  - 再試行時に `closed` 検査をしていない（実機確認済み）。
- [ ] **`M-30` `chars.cpp` / `bytes.cpp`: `past_end` かつ `eof_action(reset)` のストリームで `peek_*` が位置と `past_end` を書き換える** (`src/builtins/chars.cpp:253`, `src/builtins/bytes.cpp:147`)
  - `peek_char`/`peek_code`/`peek_byte` が先読みであるにもかかわらず `reset_at_end(stream)` を呼んでしまう（実機確認済み）。
- [ ] **`M-31` `write_pred.cpp` (`apply_portray` / `emit_written`): `portray/1` が内部スクラッチまたは出力先ストリームを閉じた場合の不整合** (`src/builtins/write_pred.cpp:506-529, 548-558`)
  - スクラッチ閉鎖で後続 `print` が `existence_error`、出力先 `S` 閉鎖で閉じた `S->bytes` へサイレント書き込み（実機確認済み）。
- [ ] **`M-32` `read_pred.cpp` (`deliver`): `invalid_utf8 = replace` の `read/1,2` が再配置可能ストリームの `stream.bytes` を破壊的に書き換える** (`src/builtins/read_pred.cpp:261-279, 461-480`)
  - `replace` モード時に `restore_splices` しないため、後で `invalid_utf8 = error` にして巻き戻し再読してもエラーが出ない（実機確認済み）。
- [ ] **`M-33` `stream_prop.cpp` (`locate`): 到達不能な位置で早期終了せず、ストリーム末尾または `heap_limit` まで全読み込みする** (`src/builtins/stream_prop.cpp:343-374`)
  - 通り過ぎた行・文字位置やバイナリ不正位置の早期打ち切りがない（実機確認済み）。
- [ ] **`M-34` `atoms.cpp` (`atom_concat/3`): 束縛済み引数に対する不要な選択点・$O(N^2)$ 時間・非 GC アトム表の大量汚染** (`src/builtins/atoms.cpp:100-130, 227-261`)
  - 3 引数既定時にも全分割位置を走査し、失敗分割ごとに一時アトムを永続インターン・不要選択点を残す（実機確認済み）。
- [ ] **`M-35` `lib/ordsets.pl`: 非リストや不正末尾を無言で空集合 `[]` とみなし、未束縛引数で無限ループする** (`lib/ordsets.pl:39-48, 62-74, 122-129, 143-226`)
  - `Set == []` 検査・`nonvar` ガード漏れ（実機確認済み）。
- [ ] **`M-36` `lib/lists.pl` (`reverse/2`): 逆方向 `reverse(-L, +R)` がバックトラックまたは非リスト `R` で無限ループする** (`lib/lists.pl:42-45`)
  - `R` の長さ・リスト形状を参照せず無限に長い候補を生成する（実機確認済み）。
- [ ] **`M-37` `lib/assoc.pl`: `ord_list_to_assoc/2` が未束縛・部分リストを無言で `[]` へ束縛し、未束縛 `Assoc` で主要述語が無限ループ、`map_assoc(Pred, A0, t)` が失敗** (`lib/assoc.pl:31-45, 58-108, 159-166, 214-263, 296-302, 352-369`)
  - `nonvar` ガード漏れおよび `A0 == t` 判定の不備（実機確認済み）。

### コード生成・プラットフォーム

- [ ] **`M-38` `target_name` が先頭 `-` や CMake コマンドキーワードを通過させ、CMake configure が失敗する** (`src/codegen/project.cpp:265-279`, `src/codegen/project_main.cpp:141, 150-159`)
  - `-foo.pl`, `WIN32.pl`, `PRIVATE.pl`, `ALIAS.pl` 等で生成 `CMakeLists.txt` が構文エラーになる。
- [ ] **`M-39` `..pl`（stem `"."`）や `...pl`（stem `".."`）に対する `mosac dist` / `mosac build` のパス検証欠落** (`src/main_mosac.cpp:193-195, 258-259`, `src/codegen/dist.cpp:45-53, 144-159`)
  - 書庫エントリに `..` が混入する、あるいは `-o` 省略時に親ディレクトリ `..` 上書きを試みる。
- [ ] **`M-40` `process.cpp` (Windows) の `CreateProcessW` 環境ブロック未ソート・NUL 文字切断および `argv[0]` クォート規則不一致** (`src/platform/process.cpp:51-70, 81-107, 188-200`)
  - `CreateProcessW` が要求する大文字小文字無視の Unicode 昇順ソートが行われておらず、`argv[0]` にも `argv[1..]` 向けバックスラッシュエスケープが適用されている。
- [ ] **`M-41` `toolchain.cpp` の共有 `/tmp` 一時ファイル作成の安全性不足および `cmd /c` デリミタ検証漏れ** (`src/platform/toolchain.cpp:232-259, 364-386`, `src/platform/process.cpp:223-226`)
  - `O_EXCL`/`O_NOFOLLOW`/`0600` 欠如によるシンボリックリンク・競合リスクと、`cmd /c` 危険文字集合からの `;`, `,`, `=` 漏れ。
- [ ] **`M-42` `terminal.cpp:15` (Windows) で標準入力なしプロセス時に `_isatty(_fileno(stdin))` が CRT クラッシュする** (`src/platform/terminal.cpp:13-19`)
  - GUI 等で `_fileno(stdin)` が `-1`/`-2` のとき MSVC invalid parameter handler が発動し即終了する（`GetConsoleMode` を使えば `NUL` 問題も同時解消可能）。
- [ ] **`M-43` `console.cpp` (Windows) のコードページ復元が `Ctrl+C` で実行されず、コンソールなし環境で `std::atexit` が重複登録される** (`src/platform/console.cpp:41-44, 92-108`)
  - `SetConsoleCtrlHandler` 未登録と `saved_input_cp == 0` 時の再入ガード漏れ。
- [ ] **`M-44` `.mosac-cache` への並列ビルド競合および `mosac build` 出力時の非アトミックな直接上書き** (`src/codegen/build.cpp:216-244, 304-311`, `src/codegen/runtime_layout.cpp:121-127, 172`, `src/main_mosac.cpp:204`)
  - 並列ビルドで `stage()`/`prepare_dir()` が互いにディレクトリを消し合い、`run_build` の `copy_file` 直接上書きが `ETXTBSY`/署名キャッシュ破損を招き得る。
- [ ] **`M-45` `toolchain.cpp:existing` (POSIX) が実行権限 (`X_OK`) を確認せず、`PATH` 上の非実行ファイルで探索が打ち切られる** (`src/platform/toolchain.cpp:43-58`)
  - `0644` の同名ファイルが `PATH` 前方にあるとツールチェイン検出に失敗する。
- [ ] **`M-46` `check.cpp:collect_goals` が `M:G` の `G` に `goal_view` を適用しておらず、複合ゴールの未定義警告が漏れる** (`src/codegen/check.cpp:54-62`)
  - `m:(undef, true)` 等で `undef` の未定義警告が出ない。
- [ ] **`M-47` `dist.cpp` の一時ファイル TOCTOU・`errno` 欠落・読み込みエラー未検査、および `mosac emit` のシンボリックリンク上書き** (`src/codegen/dist.cpp:112-136, 167-174`, `src/main_mosac.cpp:62-75`)
  - 固定 `.tmp` の競合・I/O エラー診断欠落・`in.bad()` 見落とし、および `write_files` のシンボリックリンク検査漏れ。
- [ ] **`M-48` `embed_keys` の `../` 相対鍵が浅い作業ディレクトリでの実行時に衝突する** (`src/codegen/project.cpp:93-106`, `src/machine/native_main.cpp:48-51`)
  - `/` や `/tmp` 等から起動した実行ファイルで `../a.pl` と `../../a.pl` が同一正規化鍵になり衝突する。

### テストランナー (`mosatest`)・CI・仕様書

- [ ] **`M-49` `lgt_exec.cpp` の `forall/2`・`Disj`・`retry_right` における制御・バックトラックバグ** (`src/machine/lgt_exec.cpp:260-268, 509-516, 540-556, 572-613`)
  - `forall((X=1;X=2), ...)` が `NodeKind::Disj` により即失敗、`exec_disj` が左枝成功時に右枝破棄、`retry_right` で `saved`/`live` 未更新、`exec_forall` の `Tri::Abort` 時 `env.live` 残留。
- [ ] **`M-50` `test/3` の `[setup(Goal)]` / `[cleanup(Goal)]` オプションが完全に無視される（実スイート 48 件該当）** (`src/machine/lgt_load.cpp:252-265, 338`)
  - `clause_2`, `clause_references`, `stream_property_2` の 48 件で前後フックが実行されていない。
- [ ] **`M-51` 判定器 (`lgt_judge.cpp` / `lgt_shape.cpp` / `lgt_approx.cpp` / `lgt_copy.cpp`) の比較・隔離バグ** (`src/machine/lgt_judge.cpp:190-234, 261-265, 416-438`, `src/machine/lgt_shape.cpp:109-126`, `src/machine/lgt_approx.cpp:62-75`, `src/machine/lgt_copy.cpp:143-168`)
  - `terms_variant` の `'$n'(k)` 番兵衝突、`lgt_subsumes` の共有変数 occurs check 欠如・`+(1)` 等の符号畳み込み偽合格、`approx` の非真リスト偽合格・巡回リストハング、整数×浮動小数比較精度落ち、`scratch_ok` のモジュール/ストリーム/フラグ未複製・混在表明失敗。
- [ ] **`M-52` `lgt_cond.cpp` の `eval_or` が `(Cond -> Then ; Else)` の `Then` 失敗時に誤って `Else` を実行する** (`src/machine/lgt_cond.cpp:107-131, 147`)
  - `calls_special == true` 経路で `Then` 失敗時に `Else` へフォールバックし、また `eval_and` で変数束縛が右へ伝わらない。
- [ ] **`M-53` `suite.cpp` の `solutions(...)` 検証漏れ・読み込みフラグ不一致・ヒープ上限例外の未捕捉** (`src/machine/suite.cpp:42-51, 199-218, 272-306, 311-342`)
  - `solutions(typo)` や `solutions([X=1|bad])` や `Y == 2` を黙認・偽合格させ、`ResourceLimit` で全テスト中断し得る。
- [ ] **`M-54` `^^` 補助述語の節内呼び出し・リスト期待・既束縛引数での不具合** (`src/machine/lgt_io.cpp:406-413, 643-648`, `src/machine/lgt_output.cpp:45-50`)
  - 節内呼び出しで出力変数が `_` になり返り値も捨てられる、`assert_bytes` がリスト非対応、`bind_slot` が既束縛引数を単一化しない。
- [ ] **`M-55` マニュアル検査器の `$MOSA_LIB` 混入・HTML コメント内フェンス誤認・表内 `\|` 破損** (`src/machine/manual_check.cpp:14, 553-570`, `src/machine/manual_parse.cpp:271-290`, `src/machine/manual_markdown.cpp:295-313`)
  - 親 `$MOSA_LIB` や `MOSA_HEAP_MAX` 汚染、コメント内フェンス誤検出、エスケープ `\|` 分割失敗。
- [ ] **`M-56` `ci.yml` に `permissions:` 宣言が無く最小権限になっていない点、および全ワークフローで Action がミュータブルタグ (`@v4`) 指定である点** (`.github/workflows/ci.yml`, `.github/workflows/release.yml`)
  - `ci.yml` 全 11 ジョブの最小権限未設定および全 Action の SHA ピン留め未実施。
- [ ] **`M-57` `linux-asan` ジョブの CTest 除外正規表現 (`-E`) が広すぎ、純 C++ 単体テスト等 13 件超が ASan/UBSan 対象から脱落している** (`.github/workflows/ci.yml:215-219, 233`, `tests/manual_tests.cmake:5-112`, `tests/tests.cmake:449, 513-521`)
  - `manual` 部分一致で `manual_parse`/`manual_lists`/`manual_html` 等が、`mosac` 部分一致で `mosac_cli` 等が除外されている。
- [ ] **`M-58` `linux-gc-stress` ジョブの除外一覧から時間比テスト `stdin_scale` が漏れている** (`.github/workflows/ci.yml:143-149, 172`, `tests/tests.cmake:376-381`, `tests/cpp/stdin_scale_test.cpp:60-86`)
  - 壁時計時間比を測るシリアルテストが `MOSA_GC_STRESS=1` 下で走っており負荷時フレーク要因となる。
- [ ] **`M-59` フォーク環境で `readme-linux` / `readme-windows` CI ジョブと `release_notes.sh` が動作しない（上流リポジトリ URL のハードコード）** (`.github/workflows/ci.yml:387, 413`, `.github/scripts/readme_steps.sh:59, 77`, `.github/scripts/release_notes.sh:40`)
  - 上流 `SilentMalachite/mosa-prolog` が固定埋め込みされており `${GITHUB_REPOSITORY}` を参照していない。
- [ ] **`M-60` 仕様書 (`docs/SPEC.md`・`docs/SPEC.ja.md`) と実装および確定済みオーナー決定との複数箇所の矛盾** (`docs/SPEC.md:27, 109, 397, 405, 410, 417, 432` および `docs/SPEC.ja.md` 対応行)
  - 非 ISO 述語（`forall/2`・`nb_getval/2` 等）の配置記述（`library(*)` vs `system`）、浮動小数点例外フラグ（`error` のみ受理）、`src/platform/` ファイル数（1 ファイル vs 8 ファイル）、テスト層数・`mosac run` 方式・ベンチ比較基準の記述が古いまま。

---

## Low

### コア・公開ヘッダ
- [ ] **`L-01`** `BigInt` 公開 API の前提条件未検査（`to_text` の `radix<=1`/`radix>36`、`divide_truncate`/`divide_floor` のゼロ除算、`from_integral_double` の非有限値）（`src/core/bigint_text.cpp:25-33, 52-66, 112-121`, `src/core/bigint_div.cpp:78, 94-102, 117-131`）
- [ ] **`L-02`** `BigInt::to_double` が `bit_length() > 1024` でも全 limb を $O(N)$ 走査・確保してから破棄（`src/core/bigint_text.cpp:90-109`）
- [ ] **`L-03`** 公開ヘッダの `const` 正当性違反（`Heap::atoms() const`, `AddressRange::words() const`）と `Machine::atoms() const` 欠如（`include/mosa/heap.hpp:56`, `include/mosa/address_range.hpp:25`, `include/mosa/machine.hpp:51-55`）
- [ ] **`L-04`** `Heap` / `cell.hpp` / `runtime.hpp` のタグ・引数境界チェック不統一（`pack_functor` オーバーフロー、0 引数 `structure`/`put_struct` 許容、`bind`/`arg` 等の `assert` 欠如）（`include/mosa/cell.hpp:37-39`, `src/core/heap.cpp:89-91, 120-124, 190-214`, `include/mosa/runtime.hpp:104-110, 121-125`）
- [ ] **`L-05`** `AtomTable::intern_char` の非スカラ値（`> 0x10FFFF` やサロゲート）未検証（`src/core/atom.cpp:13-36, 66-70`）
- [ ] **`L-06`** `unify_cells` の変数同士束縛方向（常に左→右）による不要トレイルと $O(N)$ 参照鎖生成（`src/core/unify.cpp:110-117`）
- [ ] **`L-07`** 同一ポインタ短絡による `f(NaN) = f(NaN)` の非一貫性（同一アドレスのみ `true`、別コピーは `false`）（`src/core/unify.cpp:108-109`）
- [ ] **`L-08`** 公開ヘッダのインクルード衛生（`<cstddef>`/`<memory>`/`heap.hpp` の推移依存漏れ、不要 include）と全 37 ヘッダの無選別インストール（`include/mosa/{machine,unify,runtime,char_conv,toolchain,mosa}.hpp`, `CMakeLists.txt:266`）

### 読み書き・Unicode
- [ ] **`L-09`** `Lexer::scan_char_code` が生タブ `0'<TAB>` を受理する（`quoted_body`・ISO 6.4.4・`number_codes/2` と不整合）（`src/read/lexer_literal.cpp:216-217`）
- [ ] **`L-10`** `Lexer::advance` が `\r` 後の生 `\n` を `char_conversion` を通さず消費する（`src/read/lexer.cpp:142-144`）
- [ ] **`L-11`** `Lexer::next()` が `skip_ignorable()` 前に `attempt_` を記録し、空白直後の 0 バイト失敗で `release_failure()` が 1 字進まない（`src/read/lexer.cpp:88-95, 116, 387, 403-409`）
- [ ] **`L-12`** `spelling::quote_atom` が不正 UTF-8 バイトを含むアトム（POSIX `argv` 由来等）を途中でサイレント切り詰め（`src/write/spelling.cpp:151-153`）
- [ ] **`L-13`** `Lexer::skip_bom` が入力スライス先頭の U+FEFF を無条件スキップし、`read/1,2` でストリーム途中の BOM を見逃す（`src/read/lexer.cpp:181-187`, `src/builtins/read_pred.cpp:432`）

### 実行エンジン・モジュール・セッション・メッセージ
- [ ] **`L-14`** `has_more` が `Pick::Clauses` の `cursor == kNoClause` を検査せず、`Pick::Barrier` より下まで走査する（`src/machine/engine.cpp:20-39`）
- [ ] **`L-15`** `:- meta_predicate foo.`（0 引数）を受理する一方 `meta_head` が常に `nullopt` を返し、`head_of` の空分岐がデッドコード（`src/module/meta.cpp:61-62, 103-106, 154-157`）
- [ ] **`L-16`** `:- meta_predicate` に `[]` や部分リスト `[p(0)|X]` を渡した際の誤解釈（`[]/0` 宣言や `domain_error`）（`src/machine/load_directive.cpp:458-472`）
- [ ] **`L-17`** `reserved_directive` に `"reexport"` が登録漏れ（`:- reexport.` 等が `existence_error` になる）（`src/machine/load_directive.cpp:642-647`）
- [ ] **`L-18`** `render_message` の文字列往復により、循環する未捕捉例外が `_` ではなく `_G1` と表示される（`src/machine/messages.cpp:59-78, 152-162`）
- [ ] **`L-19`** REPL (`prompt_loop`) の 1 行複数項の非対称動作と、複数行コメント／引用アトムの 1 行目エラー（`src/machine/session.cpp:362-415`）
- [ ] **`L-20`** `mosa --version` の後ろに不正オプションを付けても終了コード 0 で成功する（`src/machine/session.cpp:89-92, 559-569`）
- [ ] **`L-21`** `user` モジュールでの `:- export(p/1).` が `user->exports` に登録される不整合（`src/module/qualify.cpp:194-200`）
- [ ] **`L-22`** `library(...)` 読み込みが `load_kept == true` で途中終了した際、`CoreOperatorScope` が `user:op/3` の変更のみ巻き戻す（`src/machine/load.cpp:249-252`, `src/module/module_ops.cpp:73-92`）
- [ ] **`L-23`** コメントと実装の食い違い（`src/machine/clause_index.hpp:22` の `-0.0` コメント、`src/machine/load_directive.cpp:546` の `parked` コメント）

### 組み込み述語・標準ライブラリ
- [ ] **`L-24`** `asserta/1`・`assertz/1` で `system` モジュールへ利用者述語を追加できてしまう（`src/builtins/database.cpp:423-472`, `src/module/target.cpp:51-68`）
- [ ] **`L-25`** `set_prolog_flag/2` の `max_arity` 値域判定誤り（`unbounded` が `domain_error`、`-1` が `permission_error`）とデッドコード（`src/builtins/flags.cpp:126-140, 168-172`）
- [ ] **`L-26`** `arith_big.cpp` の `quotient_magnitude` が巨大なビット長差を早期判定せず不要な `shift_left` と除算を行う（`src/builtins/arith_big.cpp:29-34`）
- [ ] **`L-27`** `current_predicate/1` の厳密な ISO 8.8.2.3 エラー形式（`type_error(predicate_indicator, PI)`）との差異が `docs/iso-notes.md` 未記載（`src/builtins/database_scan.cpp:175-188`）
- [ ] **`L-28`** `numbervars/3` で `End` と `Term` が変数を共有する失敗ケースで途中束縛してから失敗する（`AGENTS.md` ルール違反）（`src/builtins/terms.cpp:361-398`）
- [ ] **`L-29`** `lib/format.pl` (`format/3`, `column_stop`) のストリーム検査前 `~p` 副作用・エラー文脈不一致、および `~t`＋生改行後の `~+` 桁ずれ（`lib/format.pl:21-29, 284-286, 385-425`）
- [ ] **`L-30`** `read_pred.cpp` (`at_token`) が CR のみ（`\r`）改行を含む入力で構文エラー位置を誤報告する（`src/builtins/read_pred.cpp:175-183, 208-223`）
- [ ] **`L-31`** `atoms_number.cpp` で `0'　`（全角空白）と `%...\r` コメントの扱いが `read/1` と不一致（`src/builtins/atoms_number.cpp:114-129, 143-147`）
- [ ] **`L-32`** `write_pred.cpp` (`run_goal`) 終了時の `machine.catch_log` 未刈り込み（ループ内メモリリーク）と、`Snap` スタック丸ごと復元による `abolish`/`retract` 済み `entry.cursor = kNoClause` の巻き戻し（`src/builtins/write_pred.cpp:586, 636-642`）
- [ ] **`L-33`** `write_capture.cpp` (`prepare_capture`) で `with_output_to(codes([97|T]), Goal)` が `instantiation_error` になる（`src/builtins/write_capture.cpp:53-63`）
- [ ] **`L-34`** `lib/pairs.pl` (`pairs_values/2`, `pairs_keys_values/3`)・`lib/apply.pl` (`maplist/3..5`, `foldl/5..6`) で第 1 引数未束縛・第 2 引数束縛時に末尾に不要な選択点が残る（`lib/pairs.pl:11-29`, `lib/apply.pl:23-56`）
- [ ] **`L-35`** `lib/lists.pl` (`max_list/2`) の 1 要素リストで数値検査・算術評価が行われない（`lib/lists.pl:91-94`）

### コード生成・プラットフォーム
- [ ] **`L-36`** `cache.cpp:tree_digest_from` の隠しディレクトリ未スキップ・壊れたシンボリックリンクでの失敗・区切りなしハッシュ境界衝突（`src/codegen/cache.cpp:41-58, 86-97`）
- [ ] **`L-37`** `mosac build` / `mosac dist` で `-o ""` がエラーにならず既定出力先へ黙ってフォールバック（`src/main_mosac.cpp:193-195, 262`）
- [ ] **`L-38`** `platform/` および `runtime_layout.cpp` の移植性・境界問題 6 件:
  - `src/platform/address_range.cpp:26`: `sysconf(_SC_PAGESIZE) == -1` 時に桁あふれで `round_up_pages` が `0` を返す。
  - `src/platform/toolchain.cpp:310-311, 395`: Windows ARM64 で `vcvars_script` と `vswhere` コンポーネントが x64 固定。
  - `src/platform/toolchain.cpp:280-284`: MSVC `cl` の `probe_version` が非 0 終了コードを無視する。
  - `src/codegen/runtime_layout.cpp:36-42, 56`・`src/platform/toolchain.cpp:289`: Windows `--cxx clang-cl` が GCC/Clang 扱いされ失敗する。
  - `src/platform/command_line.cpp:39`: `CommandLineToArgvW` と CRT の引用符解釈差時に ANSI フォールバックし日本語引数が文字化け（`argc < 0` 防御なし）。
  - `src/platform/exe_path.cpp:35-43`: Windows `executable_path()` のリサイズ上限なし。

### テスト・ビルド・CI・ドキュメント
- [ ] **`L-39`** JSON / Markdown レポートの制御文字エスケープ漏れ・`close()` 未確認・同名出力衝突（`src/machine/diff_report.cpp:61-70, 141-148, 228-245, 278-286`, `src/machine/bench_report.cpp:18-25, 60-70`, `src/machine/iso_suite.cpp:375-386`）
- [ ] **`L-40`** Windows での `.generic_string()` 非 UTF-8 化・相対化パス未正規化・ディレクトリ走査エラー黙殺（`src/machine/diff_main.cpp:221`, `src/machine/diff.cpp:253`, `src/machine/iso_suite.cpp:66, 79-93, 171-180`）
- [ ] **`L-41`** `diff_tool.cpp:54-56`・`bench.cpp:97-99` の `remove_all` 失敗握りつぶしによる古い生成物残存リスク
- [ ] **`L-42`** `mosatest` CLI 引数検証・エラーメッセージ・終了コードの不整合（`--suite --version`, `--suite`/`--help` 単体指定, `--roundtrip` へのディレクトリ入力で成功等）（`src/main_mosatest.cpp:34-48, 72`, `src/machine/iso_suite.cpp:341`, `src/machine/manual_check.cpp:462-480, 635-638`）
- [ ] **`L-43`** `lgt_load.cpp:116-122, 347` の `line_minus` 誤判定および不成立 `:- if` 枝内の `:- uses` 演算子漏洩
- [ ] **`L-44`** CMake の依存漏れ・増分ビルド残留・`${CMAKE_SOURCE_DIR}` 直参照・Linux プリセット衝突（`version.hpp` の `CMAKE_CONFIGURE_DEPENDS` 未登録、`copy_directory` 残留、`linux-gcc`/`linux-clang` の同一 `binaryDir`）（`CMakeLists.txt:6-15, 51-53, 241, 247, 279`, `CMakePresets.json:23, 38`）
- [ ] **`L-45`** `.gitignore` に `.mosac-cache/` が未登録（`.gitignore:1-5`）
- [ ] **`L-46`** CTest `PASS_REGULAR_EXPRESSION` による終了コード未検証と版番号 `0.5.0` の直書き（`tests/tests.cmake:447-452, 599-601`, `tests/cpp/mosa_stdin_test.cmake:25`, `tests/mosac/dist_test.cmake:74`）
- [ ] **`L-47`** 9 個の C++ テストファイルでの非 RAII `rdbuf()` 差し替え（例外時ダングリング `streambuf*` リスク）（`stdin_scale_test.cpp`, `stdin_read_test.cpp`, `stream_test.cpp`, `debugger_test.cpp`, `session_test.cpp`, `conformance_badge_test.cpp`, `suite_halt_test.cpp`, `answer_prompt_test.cpp`, `full_stop_test.cpp`）
- [ ] **`L-48`** ドキュメント・文面の細かな不整合と ADR 形式逸脱:
  - `README.ja.md:99`: 日本語版 `docs/bench.ja.md#デバッガの費用` ではなく英語版 `docs/bench.md` にリンク。
  - `README.md:155-170`, `README.ja.md:157-172`: `mosac dist` の記載が抜落。
  - `AGENTS.md:53, 88-142`（および `AGENTS.ja.md`）: `include/mosa/` の記述・`docs/bench.json` 除外漏れ・構成図の乖離。
  - `docs/adr/0010-gc-heap-growth.md`・`docs/adr/0021-wide-ir-slots.md`: 各節 3 行以内ルール超過。
  - `tests/mosac/interactive_test.cmake:51`: 決定済みの `initialization(main, main)` を未決と記す古いコメント残存。
  - `lib/messages_ja.pl:83`: 古い `'この指示はフェーズ2では使えない: ~w'` 文言残存（英語側は `'directive not supported: ~w'`）。
  - `lib/apply.pl:3`: カンマ区切り `meta_predicate` に関する古いコメント残存。

---

## Note（設計・保守・性能・規約上の留意事項）

- [ ] **`N-01`** `AtomTable::intern` のキャッシュヒット時を含む毎回 `std::string` 構築と文字列二重保持（`names_` の安定アドレスを `string_view` キーで参照すれば削減可能）（`src/core/atom.cpp:54-62`, `include/mosa/atom.hpp:25-27`）
- [ ] **`N-02`** `Heap::grow_for` 56 行目の `else reset_ceiling();` は事前不変条件から到達不能なデッドコード（`src/core/heap.cpp:52-57`）
- [ ] **`N-03`** `big_key` の上位 0 語なし・正規形前提が公開ヘッダ `include/mosa/bigint.hpp:77` に未記載
- [ ] **`N-04`** `src/builtins/terms.cpp:1-10` および `src/builtins/types.cpp:1-4` のヘッダコメントで、個々の述語の引数モード・送出エラー一覧が省略されている（`AGENTS.md` 規約）
- [ ] **`N-05`** `predicate_property/2`（`src/builtins/module_prop.cpp:134-138`）が `machine.declared` を参照せず、節のない `multifile` 宣言のみの述語で性質が引けない
- [ ] **`N-06`** `with_output_to/2` が `predicate_property` で `meta_predicate(with_output_to(?, 0))` を報告しない（高階述語経由時のモジュール解決に影響）
- [ ] **`N-07`** `src/codegen/emit.cpp:199-236` (`dispatch_text`) が第 1 引数の異なる鍵数 $K$ に対しコンパイル時 $O(K^2)$・実行時 $O(K)$ 線形分岐と無鍵節 $M$ 個の $O(K \cdot M)$ 複製を行う（大規模事実表でインタプリタのハッシュ索引より劣る）
- [ ] **`N-08`** `tools/gen_unicode_tables.py:268` の `ensure_upper` が `upper < 0` 未検査、`src/read/roundtrip.cpp:101` の 64bit 整数→`int` 切り詰め、`src/write/term_equal.cpp` の循環非対応
- [ ] **`N-09`** `mosatest` の `iso_suite.cpp:126-139` (`read_baseline` の JSON 破損時無音無効化)、`lgt_file.cpp:139, 154, 277` (`cleanup/0` とストリーム復元順序)、`bench.cpp:63-79`（ウォームアップ無し）
- [ ] **`N-10`** `ci.yml:49` の `git diff --exit-code` で `docs/conformance.md` が対象外（同率入れ替わり未検出）および `release.yml:92-98, 231, 310` の bare-container/依存検査が `mosa` のみで `mosac`/`mosatest` 未対象
- [ ] **`N-11`** `docs/review-2026-10-31.md`（L11 敵対的レビュー A9 / A7）の既知保留事項（`static_to_dynamic` 再 consult・モジュール再定義後の残存 `imports`）の `docs/open-items.md` 未転記

---

## 推奨する対応順序

1. **フェーズ A — クラッシュ・メモリ破損・セキュリティ・TTY テスト停止（即時対応）**
   - `C-01`, `C-04`, `H-01`, `H-02`, `H-03`, `H-10`, `H-11`, `H-21`, `H-22`, `H-26`, `H-29`, `H-30`, `H-34`
2. **フェーズ B — コア意味論・ISO 準拠・インタプリタ/`mosac` 一致性の修復**
   - `C-02`, `C-03`, `H-04`, `H-05`, `H-06`, `H-07`, `H-08`, `H-09`, `H-12`, `H-13`, `H-14`, `H-15`〜`H-20`, `H-23`〜`H-25`, `H-27`, `H-28`, `H-31`, `H-32`
3. **フェーズ C — テスト基盤の偽陽性解消・CI 強化**
   - `H-33`, `H-35`, `H-36`〜`H-42`, `M-49`〜`M-59`, `L-44`〜`L-47`
4. **フェーズ D — 残余 Medium / Low の順次解消・ドキュメント同期**
   - `M-01`〜`M-48`, `M-60`, `L-01`〜`L-43`, `L-48`, `N-01`〜`N-11`
