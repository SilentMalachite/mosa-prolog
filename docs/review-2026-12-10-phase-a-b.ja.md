[English](review-2026-12-10-phase-a-b.md) | 日本語

# フェーズA・フェーズB コードレビュー（2026-12-10）

**フェーズA**（`main` ブランチ、範囲 `6d3e0116..88fef6ce`、8コミット・変更40ファイル）と **フェーズB**（`phase-b-native-registers` ブランチ、範囲 `31ff0b7a..eb1425fc`、20コミット・変更64ファイル、前回レビュー修正 `fe957f69..eb1425fc` の `PB-I01`〜`PB-I04`・`PB-m01`〜`PB-m04` 再監査を含む）、および両ブランチ間の 3-way マージ互換性について、[ADR 0031](adr/0031-native-registers-and-tail-loop.ja.md)・[SPEC.ja.md](SPEC.ja.md) 第6節・[AGENTS.md](../AGENTS.md) に照らして実施したコードレビューの検証記録です。

- **集計**: Critical 0件、Important 1件（`AB-I01`）、Minor 7件（`AB-m01`〜`AB-m07`）
- **総合判定**:
  - **フェーズA（`main` `6d3e0116..88fef6ce`）**: **承認（`Approve`）** — 実行モデル・意味論上の欠陥は 0件です。テスト移植性とコンパイル時検査の補強に関する Minor 3件（`AB-m02`〜`AB-m04`）のみ記録しています。
  - **フェーズB（`phase-b-native-registers` `31ff0b7a..eb1425fc`）**: **軽微な修正付きマージ可（`With fixes`）** — 本番コード（ランタイム・コード生成・GC・H-05）の Critical / Important 欠陥は 0件です。偽陽性になっている回帰テスト `AB-I01` の修正と `CHANGELOG` へのフェーズA追記（`AB-m01`）を行ってからの `main` マージを推奨します。
- **実施した検証ゲート**:
  - フェーズA（`main` Release ビルド）: `builtin_dispatch_test`、`embody_alloc_test`、`mosatest --manual docs/manual --all-tables`（検査 268件・スキップ 40件・失敗 0件）すべて通過。
  - フェーズB（Release ビルド）: コア CTest スイート `271/271` 件すべて通過（81.6秒）、`mosatest --manual docs/manual --all-tables`（検査 268件・失敗 0件）通過、`MOSA_GC_STRESS=1` 下の `native_reg_test`・`native_tail_test`・`embody_alloc_test` すべて通過。
  - フェーズB（Debug + ASan/UBSan ビルド）: 実行可能な CTest `181/181` 件すべて通過（332.0秒、メモリエラー・未定義動作 0件。`stack_deep_meta` 1件のみ macOS サンドボックスの `ulimit -s 1024` に対する `EPERM` により除外）。
  - 静的監査・マージ検証: フェーズA 全40ファイル・フェーズB 全64ファイルの行数・関数行数・禁止構文の機械検査、および `git merge-tree 31ff0b7a main phase-b-native-registers` による 3-way マージ競合 0件を確認。

## 指摘一覧

| ID | 対象 | 重要度 | 項目 | 箇所 | 状態 |
| --- | --- | --- | --- | --- | --- |
| AB-I01 | Phase B | Important | `PB-I01` 回帰テスト `tl_len_3` に `r.tail_budget` 設定と `rt::set_reg_cont` が無く、`can_tail_loop` のデバッガ脱出条件を通らずに抜けるうえ、末尾ループ時に継続枠を失う | `tests/cpp/native_tail_test.cpp:630-651`、`655-679` | done (`1c3ceacd`) |
| AB-m01 | 横断 | Minor | `CHANGELOG.md` / `CHANGELOG.ja.md` の `Unreleased`（`未リリース`）節にフェーズBのみ記載され、フェーズAのインタプリタ高速化が抜けている | `CHANGELOG.md:8-14`、`CHANGELOG.ja.md:9-15` | done（本コミット） |
| AB-m02 | Phase A | Minor | `embody_alloc_test.cpp` の大域 `operator new`/`delete` 置換が `nothrow` 版・配列版 `new[]` を欠き、MSVC Debug STL（`/MTd`）で `news == 1` が失敗する | `tests/cpp/embody_alloc_test.cpp:25-39`、`161` | done (`d166a6a1`) |
| AB-m03 | Phase A | Minor | `consteval valid_builtin_specs()` が非ゼロスロットの `nullptr`、制御構文以外への `kNone` 指定、未参照ハンドラを検査していない | `src/machine/builtin_dispatch.cpp:446-458` | done (`b6354211`) |
| AB-m04 | Phase A | Minor | 事前 intern 済み組み込み名に対する高アリティ境界（`16`, `32`, `UINT16_MAX`）テストが無く、直結ハンドラ61個中6個に到達不能なアリティ分岐が残っている | `tests/cpp/builtin_dispatch_test.cpp:61-88`、`src/builtins/{case,char_width,format_float,term_text,write_capture}.cpp`、`src/module/qualify.cpp:105` | done (`f055b9f5`) |
| AB-m05 | Phase B | Minor | `prepare_native_unit` で `native_unit_ptrs.push_back` が `std::bad_alloc` を投げると `native_units` と添字が恒久的にズレる | `src/machine/native.cpp:391-403` | done (`4edf1c94`) |
| AB-m06 | Phase B | Minor | `DebugConsole` を接続したネイティブ実行では、翻訳済み非ライブラリ述語内の `Lib:G` が `Lib` モジュール枠に平坦化され ADR 0028 の境界 `DebugBox` が開かない（CLI `mosac build` では非露出） | `src/codegen/emit_walk.cpp:134-138`、`178-181`、`src/machine/debug_box.cpp:208`、`docs/open-items.md` | done (`8b03e741`) |
| AB-m07 | Phase B | Minor | テストコメント3箇所に `ADR 0031 Decision 4` の旧番号が残り、フェーズBワークツリーに未追跡の `docs/review-2026-12-10.html` が残っている | `tests/cpp/native_reg_test.cpp:2-3`、`623`、`tests/cpp/codegen_test.cpp:579` | done (`3d884643`) |

---

## Important（マージ前に修正すべき欠陥）

### AB-I01. `PB-I01` 回帰テスト `tl_len_3` が `can_tail_loop` のデバッガ判定に到達しておらず、末尾ループ時の継続契約にも違反している
- **状態**: done (`1c3ceacd`)
- **箇所**: `tests/cpp/native_tail_test.cpp:630-651`、`655-679`（関連: `src/machine/native.cpp:509-514`、`src/machine/internal.hpp:533-541`、`src/codegen/emit.cpp:168-178`）
- **問題と反例トレース**:
  1. `call_native` は `prepare_native_regs`（`internal.hpp:539-540`）で `r.tail_budget = 0; r.tail_loop = false;` に初期化してから `NativeProc` を呼びます。`mosac` の生成コードは外側ラッパ関数の先頭（`emit.cpp:169`）で `r.tail_budget = rt::kTailLoopBudget;` を設定しますが、`fe957f69` で追加された手書きの `tl_len_3`（`native_tail_test.cpp:630`）にはこの設定がありません。
  2. そのため 642行の `rt::can_tail_loop(m, r, &tl_len_3, 0)` は、デバッガの有効・無効に関わらず常に先頭行 `if (regs.tail_budget == 0) return false;`（`native.cpp:510`）で `false` を返します。検証対象である `if (machine.debug_on && machine.debug.console) return false;`（`native.cpp:513`）には一度も到達しておらず、513行を削除してもテストがそのまま通過します（`rt::call_goal` 側の `direct` 修正は検証できていますが、`can_tail_loop` からのデバッガ脱出が未検証の偽陽性です）。
  3. さらに 642–648行で、レジスタ上書き前の `const std::uint64_t cont = rt::frame_cont(r, frame);` の退避・`rt::set_reg_cont(r, cont);`・`r.tail_loop = false;` が抜けています。`r.tail_budget` だけ設定してデバッガ無効かつ後続ゴール付きのクエリ（例: `(tl_len([a, b], [], N), N == [x, x]).`）を実行すると、1周目（ヒープゴール枠入口）から 2周目（`frame = rt::kRegFrame`）へ移った際に `m.native_cont` が更新されず、基底節の `rt::proceed(m, rt::frame_cont(r, frame))` が古い `m.native_cont`（`kNoFrame`）を読んで後続ゴールを消失させます。
- **修正案**: `tl_len_3` を生成コード（`emit.cpp:167-178`）と同じ契約に揃えてください（関数先頭で `r.tail_budget = rt::kTailLoopBudget;` を設定し、ループ分岐では `cont` を先に退避して `rt::set_reg_cont(r, cont);` と `r.tail_loop = false;` を行う）。そのうえで、まず `trace` 無しの後続ゴール付きクエリ `(tl_len([a, b], [], N), N == [x, x]).` が `g_dbg_tail_entries == 1` で成功すること（通常時は実際に末尾ループで回ること）を確認し、続けて `trace` 有効時に `g_dbg_tail_entries == 3` かつ各再帰段の Call/Exit 箱が出力されることを検証してください。

---

## Minor（改善推奨）

### AB-m01. `CHANGELOG.md` / `CHANGELOG.ja.md` の `Unreleased`（`未リリース`）節にフェーズAの記載が無い
- **状態**: done（本コミット）
- **箇所**: `CHANGELOG.md:8-14`、`CHANGELOG.ja.md:9-15`（対比: `docs/bench.md:100`、`docs/bench.ja.md:102`、`README.md:77-86`）
- **問題**: `0.5.3` 以降に `main` へ入ったフェーズA（`1ade48fb..88fef6ce`: 事前 intern 表 `BuiltinTable` による `run_builtin` / `is_builtin_procedure` の O(1) 振り分け、ホット組み込み61個の直結ハンドラ化、`embody_leaf` の16引数以下スタック配列化による `mosa` の `nrev` 27.4% 短縮）は、`docs/bench.{md,ja.md}` と `README.{md,ja.md}` には反映済みですが、フェーズBブランチの `CHANGELOG.{md,ja.md}` の `Unreleased` / `未リリース` にはフェーズBの2項目しか記載されていません。
- **修正案**: フェーズBを `main` にマージする際、`CHANGELOG.md` と `CHANGELOG.ja.md` の `Unreleased` / `未リリース` にフェーズAの変更項目を日英対訳で追記してください。

### AB-m02. `embody_alloc_test.cpp` における大域 `operator new`/`delete` の部分置換と MSVC `/MTd` での固定回数検査
- **状態**: done (`d166a6a1`)
- **箇所**: `tests/cpp/embody_alloc_test.cpp:25-39`、`161`（関連: `CMakeLists.txt:24`）
- **問題**:
  - 25–39行は例外送出版の単体 `operator new(std::size_t)` と単体 `operator delete` のみを置換しており、`std::nothrow_t` 版および配列版 `operator new[]` / `operator delete[]` を置換していません。後半のテストは `Machine::query` 全体を実行するため、標準ライブラリ内部（`std::stable_sort` の一時バッファ等）が未置換の `nothrow new` で確保して置換済みの `operator delete`（`std::free`）で解放すると、Linux Clang ASan で `alloc-dealloc-mismatch` や `g_live` アンダーフローを起こし得ます。また `embody_leaf` 側に誤って `new[]` が入った場合も検知できません。
  - `CMakeLists.txt:24` は MSVC Debug 構成で `/MTd`（`_ITERATOR_DEBUG_LEVEL == 2`）を指定しています。MSVC Debug STL では `std::vector<Cell> overflow(count)` が `_Container_proxy` と要素配列で計 2回確保するため、161行の `check(news == 1, ...)` が `got 2` で失敗します。
- **修正案**: `nothrow` 単体版と `new[]` / `delete[]`（通常・サイズ付き・`nothrow`）も同じ `malloc` / `free` カウンタへ転送し、161行の期待確保回数は単独の `std::vector<mosa::Cell>(arity)` 1個を構築した実測値 `expected_news`（`expected_news >= 1 && news == expected_news`）で照合してください。

### AB-m03. `builtin_dispatch.cpp` の `consteval valid_builtin_specs()` におけるコンパイル時検査の補強
- **状態**: done (`b6354211`)
- **箇所**: `src/machine/builtin_dispatch.cpp:446-458`
- **問題**: `valid_builtin_specs()` はアリティ上限・ハンドラ添字上限・`(name, arity)` 重複のみを検査しており、① `kBuiltinHandlers[0] == nullptr` かつ `slot >= 1` がすべて非 `nullptr` であること（`nullptr` が混入すると `run_builtin` 507行で未定義動作）、② `handler == kNone` が制御構文6種（すべて `is_proc == true`）のみに使われていること、③ `slot >= 1` の全ハンドラが `kBuiltinSpecs` から1回以上参照されていること（孤児ハンドラ防止）を検査していません。
- **修正案**: 上記3条件を `valid_builtin_specs()` に追加してください。

### AB-m04. 事前 intern 済み組み込み名に対する高アリティ境界テストの不足と直結ハンドラ6個の到達不能分岐
- **状態**: done (`f055b9f5`)
- **箇所**: `tests/cpp/builtin_dispatch_test.cpp:61-88`、`src/builtins/case.cpp:38`、`src/builtins/char_width.cpp:33`、`src/builtins/format_float.cpp:123`、`src/builtins/term_text.cpp:120`、`src/builtins/write_capture.cpp:130`、`src/module/qualify.cpp:105`
- **問題**:
  - `check_non_builtins_and_neck` のアリティ境界ループは未登録アトム `user_fast_pred`（`name >= table.rows.size()`）のみを対象としているため、左辺で短絡し、`name < table.rows.size()` を通過した後に右辺 `arity >= kBuiltinArityCap` が `uint16_t proc_mask` 幅超過や `1u << arity`（32ビットシフト UB 境界）を防ぐ経路が `arity = 16, 32, kMaxFunctorArity, UINT16_MAX` でテストされていません。
  - 直結化した `builtin_*` 61個のうち上記6箇所のみに到達不能な `if (goal.arity != N) return false;` が残っており、`src/machine/builtin_api.hpp:5-6` の契約に従う残り55個と不統一です。
- **修正案**: `builtin_dispatch_test.cpp` で事前 intern 済み組み込みアトム（`"call"` 等）に対して `{0, 9, 15, 16, 31, 32, kMaxFunctorArity, UINT16_MAX}` を検査し、上記6箇所の到達不能分岐を除去（または `assert` 化）してください。

### AB-m05. `prepare_native_unit` における `native_units` と `native_unit_ptrs` の例外安全性
- **状態**: done (`4edf1c94`)
- **箇所**: `src/machine/native.cpp:391-403`
- **問題**: 400行で `machine.native_units.push_back(std::move(state));` を実行した後、401行で `machine.native_unit_ptrs.push_back(&machine.native_units.back());` を呼んでいます。`is_heap_exhaustion()`（`src/machine/heap_option.cpp:52`）は `std::bad_alloc` も捕捉して `Machine` セッションを継続させるため、401行の `std::vector` 再確保で `bad_alloc` が送出されると `native_units` と `native_unit_ptrs` の要素数が1つズレ、以降に登録される全単位で `state.slot` と `native_unit_ptrs[slot]` が不一致になります。
- **修正案**: 400行の `native_units.push_back` より前に `machine.native_unit_ptrs.reserve(slot + 1);` を追加してください。

### AB-m06. `DebugConsole` を接続したネイティブ実行で、翻訳済み非ライブラリ述語内の `Lib:G` が ADR 0028 の境界 `DebugBox` を開かない
- **状態**: done (`8b03e741`)
- **箇所**: `src/codegen/emit_walk.cpp:134-138`、`178-181`、`src/machine/native.cpp:492-506`、`src/machine/debug_box.cpp:208`、`216-223`、`docs/open-items.md:77-78`
- **問題**: 公開 CLI の `mosac build` 生成バイナリ（`--interactive` の `run_prepared_session` `src/machine/session.cpp:613-624` を含む）は `DebugConsole` を接続しないため、現行 CLI ユーザーへの影響はありません。一方、C++ 埋め込み側や単体テストでネイティブ単位を持つ `Machine` に `impl.debug.console` を接続した場合（`PB-I01` の対象構成）、`flatten_into`（`emit_walk.cpp:178-181`）が起動時読み込み済みライブラリに対する `lists:member(X, [1])` の `:` を翻訳時に剥がし、`module = lists` の直接 `GoalRef` に平坦化します。その結果、`trace` 下で `rt::call_goal` が作るヒープゴール枠のモジュールが `lists`（`Module::library == true`）となり、`debug_wants_box`（`debug_box.cpp:208`）の `in_library` 判定で箱が抑止され、インタプリタの `run_qualify` → `debug_box_qualified`（ADR 0028: ライブラリ外で明示した `Lib:G` は境界で1つだけ箱を作る）とポート出力が一致しません。
- **修正案**: `docs/open-items.md` の Debugger 既知制限に明記してください（将来 `mosac build --interactive` 等に `DebugConsole` を接続する際は、`NativeCall` にライブラリ越境修飾フラグを残し、`debug_on && debug.console` 時のみ `':'(Lib, G)` 枠を `ip` に積んで `step` → `run_qualify` を通す設計を推奨します）。

### AB-m07. テストコメントの `ADR 0031 Decision 4` 番号ずれと未追跡 HTML ファイルの残留
- **状態**: done (`3d884643`)
- **箇所**: `tests/cpp/native_reg_test.cpp:2-3`、`623`、`tests/cpp/codegen_test.cpp:579`、および `.worktrees/phase-b-native-registers/docs/review-2026-12-10.html`
- **問題**: [ADR 0031](adr/0031-native-registers-and-tail-loop.ja.md)（日英）の「決定（`Decision`）」節は3行制限に合わせて `1.`〜`3.` の3項目に統合されていますが、上記テストコメント3箇所に計画書段階の `Decisions 1–4` / `Decision 4` 表記が残っています。またフェーズBワークツリーに未追跡の `docs/review-2026-12-10.html` が残っています。
- **修正案**: コメントを `Decisions 1–3` / `Decision 3` に更新し、マージ前に未追跡の `.html` ファイルを削除してください。

---

## 前回フェーズB指摘（`PB-I01`〜`PB-I04`・`PB-m01`〜`PB-m04`）の再監査結果

- **`PB-I01`（`fe957f69`）**: `src/machine/native.cpp:503-506` の本体修正（`debug_on && debug.console` 時に `native_next` を抑止する `direct` 判定）は正しく機能しており、`native_reg_test.cpp:742-770` の `check_debugger_traces_native_to_native_calls` も非末尾ネイティブ間呼び出しの Call/Exit/Redo 箱を正しく検証しています。自己末尾ループ側の回帰テスト `tl_len_3` のみ上記 `AB-I01` の修正が必要です。
- **`PB-I02`（`002c0c01`）**: `prepare_native_unit` の末尾追記専用化（`std::deque<rt::UnitState>` と `native_unit_ptrs`）および `rt::regs` の逆順走査により、同一 `UnitTag*` 再登録時の `UnitState` 上書き破壊 UB は解消されています（ASan で通過確認済み。`reserve` 1行の例外安全性補強のみ `AB-m05` に記載）。
- **`PB-I03`（`11260ec5`）**: `BundledLibrary` が `NativeUnit` の文字列および `entries`・`atoms`・`calls`・`dispatches` をすべて `std::deque` 上に所有コピーする構造（`native_library.cpp:27-79`）に改められ、呼び出し元の配列寿命に依存しない設計になっています。
- **`PB-I04`（`66747ea4`）**: `rt::frame_cut` が `Ctrl::Native` 継続枠専用（`words[frame] == 0` の `assert` 付き）に統一され、多段再開枠の専用テスト（`native_tail_test.cpp` の `cut_outer` / `cut_mid` / `cut_choice`）で検証されています。
- **`PB-m01`〜`PB-m04`（`4fc1b75e`、`c35345a6`、`2059fd6d`）**: `close_cleanups` / `run_abort_cleanups` の `clear_native_call` 追加と `drop_run` の `native_pred` リセット、`runtime.hpp` の Debug `assert` 追加、`Pick::Native` コメント更新、`load_use.cpp` における `apply_imports` 成功後の `attach_bundled_library` 呼び出しの4件すべてが妥当であることを確認しました。

## 確認済みの強み・`AGENTS.md` 規約監査・マージ互換性

- **フェーズAの設計と GC 安全性**: 組み込み手続き全180種、`^^/1` 非組み込みフック（`Skip` フォールスルーおよび `M:'^^'(X)` 修飾透過）、`:-/1,2`（`neck_static`）、制御構文6種（`slot == 0`）、内部述語 `$...` 9種（`$once/1` と `$not/1` における `named_as` エラー `Context` 保全を含む）が旧実装と完全一致しています。また `Heap` は固定仮想アドレス範囲（`AddressRange`）を予約して確保時はページコミットのみを行い、GC による再配置は `run_loop` 安全点でのみ走るため、`embody_leaf` で16引数以下の `Cell` を `std::array<Cell, 16>` に置く設計は GC 安全であり、匿名変数の `@<` 順序・`SharedTable` の構造共有・`ResourceLimit("heap_limit")` 送出時の無リーク・1 MiB 小スタック耐性のすべてを満たしています。
- **フェーズBのレジスタ枠不変条件・Spill 閉包・GC**: トランポリン境界の不変条件 `native_reg_active == (ip == rt::kRegFrame)`（`engine.cpp:370`）が全消費・解除・例外経路で成立し、5つの Spill 境界（`push_alternative`、`interpret_clause`、`settle_cleanups`、`park_exec`、`load_once`）が閉じていることを確認しました。`Impl::native_regs` の再利用も C++ スタック上で非再入であり、`visit_roots` が `native_args[0..native_arity)` のみを走査して上位の死んだレジスタを保持しないこと、`Ctrl::Native` の10ビット梱包スロットと `slot >= 1023` 時の `WordKind::Raw` 拡張スロット語がスライド GC コンパクション前後で整合することを確認しました。
- **フェーズBのコード生成・リンカ ICF 耐性・H-05**: `always_pushes_choice` と `_call` での選択点生成条件の一致（`native.cpp:357-365`、`emit_dispatch.cpp:148-169`）、`emit_self_tail_call` の局所退避による引数エイリアシング防止（`emit_body.cpp:93-109`）、定義先 `PredKey` 刻印と `can_tail_loop` の関数＋単位二重照合によるリンカ ICF 耐性、多段 `reexport` / `as` 別名連鎖を含む H-05 論理更新ビューの成立を確認しました。
- **`AGENTS.md` 規約・3-way マージ監査**: フェーズA 全40ファイル・フェーズB 全64ファイルにおいて、800行超えファイル 0件（最大は `tests/cpp/native_reg_test.cpp` の 772行）、60行超え関数 0件（最大は `src/machine/choice.cpp:backtrack` の 58行）、禁止構文 0件、[ADR 0031](adr/0031-native-registers-and-tail-loop.ja.md) 日英の全4節が物理3行以内、両ブランチの `docs/STATUS.md` が10行、インタプリタ／`mosac` 一致率が `7,416/7,416`（`100.0%`）、`main`（`88fef6ce`）と `phase-b-native-registers`（`eb1425fc`）の 3-way マージが競合 0件（共通変更ファイル `src/codegen/emit.cpp` と `src/machine/internal.hpp` は50行以上離れたコメント行のみ）であることを確認しました。
