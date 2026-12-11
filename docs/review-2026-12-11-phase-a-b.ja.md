[English](review-2026-12-11-phase-a-b.md) | 日本語

# フェーズA・フェーズB マージ後コードレビュー（2026-12-11）

`main` ブランチへ統合された **フェーズA**（`BuiltinTable` による組み込み振り分けと `embody_leaf` のスタック配列化）および **フェーズB**（単位解決の O(1) 化、16引数レジスタ枠、上限付き自己末尾ループ）の全差分（範囲 `6d3e0116..2aa09cbc`、変更95ファイル）を監査した検証レポートです。判定基準は [ADR 0031](adr/0031-native-registers-and-tail-loop.ja.md)・[ADR 0009](adr/0009-native-code.ja.md)・[ADR 0010](adr/0010-gc-heap-growth.ja.md)・[ADR 0016](adr/0016-call-cleanup.ja.md)・[ADR 0028](adr/0028-debugger-box.ja.md)・[SPEC.ja.md](SPEC.ja.md) 第6節・[AGENTS.md](../AGENTS.md) に置いています。

- **結論と総合判定**:
  - **指摘件数**: Critical 0件、Important 1件（`AB2-I01`）、Minor 5件（`AB2-m01`〜`AB2-m05`）
  - **フェーズA（`mosa` インタプリタ振り分け・`embody_leaf`）**: **承認（`Approve`）** — 組み込み手続き全180種、制御構文、フック、末端ゴール枠確保のすべてで欠陥は見つかりませんでした。
  - **フェーズB（`mosac` レジスタ渡し・自己末尾ループ）**: **要修正1件付き承認（`With fixes`）** — `mosac` が生成する C++ コードの実行経路、レジスタとヒープ退避（Spill）の境界、GC ルート走査、H-05 論理更新ビューはいずれも健全です。一方で、手書き C++ から `rt::call_goal` にアリティ不一致の引数配列を渡したフォールバック経路にメモリ安全性・GC 不変条件を壊す欠陥（`AB2-I01`）が1件残っており、次期リリース前の修正を推奨します。

前回レビューとの関係: マージ前に実施した [review-2026-12-10.ja.md](review-2026-12-10.ja.md)（`PB-I01`〜`PB-I04`、`PB-m01`〜`PB-m04`）と [review-2026-12-10-phase-a-b.ja.md](review-2026-12-10-phase-a-b.ja.md)（`AB-I01`、`AB-m01`〜`AB-m07`）の計16件は、マージコミット `2aa09cbc` までにすべて解消されたことを今回の再監査で確認しました。本レポートでは統合後の `main` をゼロから精査し、生成コード以外の C++ 埋め込み・手書き `NativeUnit` 境界まで踏み込んで洗い出した結果をまとめています。

## 指摘一覧 — 本番コードの要修正は手書き C++ 境界の 1件のみ

| ID | 対象 | 重要度 | 項目 | 箇所 | 状態 |
| --- | --- | --- | --- | --- | --- |
| AB2-I01 | Phase B | Important | `rt::call_goal` が `args.size() != callee.arity` のときに `args.size()` 語だけ確保した枠へ `callee.arity` を刻印し `callee.proc` を直接予約するため、ヒープ範囲外読み出しや GC 枠印の破壊が起きる（既存テストは `run_loop` を呼ばず `drop_run` しており未検知） | `src/machine/native.cpp:475-509`、`tests/cpp/native_tail_test.cpp:129-130`、`162-169` | done (`473d5cce`) |
| AB2-m01 | Phase B | Minor | `rt::arg` と `rt::frame_module` のヒープ分岐に `words[frame] != 0` / アリティ上限の `assert` が無く、`rt::call_goal` / `rt::interpret_clause` に `regs.unit` の非 null・境界 `assert` が無い | `include/mosa/runtime.hpp:182-189`、`215-219`、`src/machine/native.cpp:477`、`551` | done (`2f533306`) |
| AB2-m02 | Phase B | Minor | 既にアタッチ済みの述語へ空ソース単位を上書き `attach` すると `hold_native_scans` が走らず、開いたままの旧単位 `Pick::Native` 選択点が `scan_log` から漏れる | `src/machine/native.cpp:152-168`、`236-251` | done (`da78e445`) |
| AB2-m03 | Phase B | Minor | `native_tail_test` のリンク順により `libmosa.a` が重複指定され、Apple `ld` が `ignoring duplicate libraries: 'libmosa.a'` 警告を出す | `tests/tests.cmake:549`、`CMakeLists.txt:265-266` | done (`fb566465`) |
| AB2-m04 | Phase B | Minor | フェーズBの C++ テスト3本（`777`・`772`・`750` 行）が、`STATUS.md` / `open-items.md` で分割対象としている `lgt_exec.cpp`（749行）を上回り 800行上限に迫っている | `tests/cpp/native_tail_test.cpp`、`tests/cpp/native_reg_test.cpp`、`tests/cpp/native_test.cpp`、`docs/open-items.md:103` | done (`37300b8b`) |
| AB2-m05 | 文書 | Minor | 2026-12-10 修正計画書でバッククォート無しの `operator new[](...)` 等が9箇所あり、Markdown パーサが空ラベルの壊れた相対リンクと解釈する | `docs/superpowers/plans/2026-12-10-phase-a-b-review-fixes.md` | done（本コミット） |

---

## Important — `rt::call_goal` のアリティ不一致経路が破損ゴール枠を作る

### AB2-I01. `args.size() != callee.arity` 時に確保語数と枠ヘッダ・`native_next` が食い違い、既存テストが `drop_run` でそれを隠している

- **状態**: done (`473d5cce`)
- **箇所**: `src/machine/native.cpp:475-509`（特に `480`、`494`、`497`、`505-508` 行）、`tests/cpp/native_tail_test.cpp:114-118`、`129-130`、`162-169`（関連: `src/machine/gc_mark.cpp:123-124`、`137`、`146`、`src/machine/choice.cpp:168`、`src/machine/debug_box.cpp:68`、`include/mosa/runtime.hpp:237`）
- **影響範囲の注記**: `mosac` のコード生成器は呼び出し箇所の引数個数から `NativeCallee::arity` を静的に作るため、翻訳器が出力したコードでは常に `args.size() == callee.arity` が成り立ちます。問題が顕在化するのは、手書き C++ で `NativeUnit` を組んで `rt::call_goal` を呼ぶ埋め込み経路（まさに `check_always_choice_prefers_heap_and_arity_guard` が「安全に動くこと」を保証しようとしている公開ランタイム境界）です。
- **問題と反例トレース**:
  1. `rt::call_goal` の 480行は `args.size() == callee.arity` を条件にレジスタ渡しを弾き、アリティが食い違う手書き呼び出しを 494–508行のヒープ枠確保へ逃がしています。
  2. ところが 494行では `kFrameHead + args.size()` 語（`4 + args.size()` 語）しか確保しないにもかかわらず、497行のヘッダには `args.size()` ではなく `callee.arity` を書き込んでいます（`words[1] = pack_goal_word(callee.arity, callee.module)`）。そのうえ 505行の `direct` 判定も `args.size() == callee.arity` を確かめないまま `machine.native_next = callee.proc` を予約します。
  3. **引数が足りない場合（`args.size() < callee.arity`、例: 既存テストと同じ `det/2` への1引数呼び出し）**: ヒープには `words[at..at+4]` の5語しか無いにもかかわらず、枠ヘッダは2引数（6語: `words[at..at+5]`）を名乗り、2引数前提の `NativeProc` がそのまま起動します。
     - 呼び出された `NativeProc` が第2引数 `rt::arg(r, frame, 1)` を読んだ瞬間（`bind42_proc` `native_tail_test.cpp:173`、インタプリタ節入口 `choice.cpp:168`、`trace` 時の `copy_frame` `debug_box.cpp:68` など）、`heap.size()` の1語先にある `heap[at + 5]` を範囲外読み出しします。`Heap` は未コミット末尾ページを `PROT_NONE` で保護しているため（`src/core/heap.cpp`）、`at + 5 == committed_words_` のページ境界に当たれば即座に `SIGSEGV` で落ち、ページ途中であればゴミデータを生きた `Cell` として参照します。
     - GC 安全点に到達する前に直後の `at + 5` 番地へ別の枠が確保された場合（たとえば `settle_cleanups` が `words[at + 5] == 0` の後始末枠を繋いだ場合）、`Marker::mark_frame(at)`（`gc_mark.cpp:137, 146`）が `count = goal_word_arity(info) == 2` に従って隣の枠の先頭語 `marks_[at + 5]` を `WordKind::Cell` で塗ってしまいます。直後に `Marker::drain()` が `at + 5` の枠を辿ろうとしても、`mark_frame(at + 5)` の先頭にある `marked(at + 5)`（`gc_mark.cpp:124`）が真になって早期リターンするため、後続枠の `ExtrasIndex`・変数・継続鎖がマークされず、スライドコンパクションで生きた継続枠ごと消滅します。
  4. **引数が多すぎる場合（`args.size() > callee.arity`）**: 余剰引数 `args[callee.arity .. args.size() - 1]` を `Marker::mark_frame` が走査しないため GC 後にダングリングポインタとなり、`args.size() > kMaxFunctorArity` に対する `throw ResourceLimit("heap_limit")` ガード（`rt::put_struct` `runtime.hpp:237` と同等の上限検査）も欠けています。
  5. **既存テストが見逃した理由**: `native_tail_test.cpp:162-168` で使われている `guard_proc`（`114-118` 行）が引数を1つも読まない空ハンドラであるうえ、168行が `mosa::run_loop(impl)` も `collect_garbage(impl)` も呼ばずに `mosa::drop_run(impl)` で状態を捨てているため、破損枠が一度も実行・GC 走査されていません。
- **修正案**:
  - `rt::call_goal`（`src/machine/native.cpp:475-509`）で `if (args.size() > kMaxFunctorArity) throw ResourceLimit("heap_limit");` を検査したうえで、確保語数と一致する実引数個数 `const auto arity = static_cast<std::uint16_t>(args.size());` を `words[1] = pack_goal_word(arity, callee.module);` に刻印し、`direct` 判定に `args.size() == callee.arity` を加えてください。
    ```cpp
    const bool direct = callee.proc != nullptr && args.size() == callee.arity &&
                        !(machine.debug_on && machine.debug.console);
    ```
    これにより不一致呼び出しは自己整合した `callee.module:callee.name/arity` のヒープゴール枠となり、`step` → `enter_user` を経て安全に処理されます（`det/1` が未定義なら ISO 通りの `existence_error(procedure, det/1)` になります）。
  - `check_always_choice_prefers_heap_and_arity_guard`（`tests/cpp/native_tail_test.cpp:162-169`）では、`det/2` 側に第1・第2引数の両方を読むハンドラを登録し、1引数呼び出し後に GC を走らせてから `mosa::run_loop(impl)` を実行し、`StopKind::Exception`（`existence_error(procedure, det/1)`）で止まることまで検証してください。

---

## Minor — 境界 `assert`・空ソース再アタッチ・リンク警告・800行上限管理

### AB2-m01. `include/mosa/runtime.hpp` と `src/machine/native.cpp` における防御的 `assert` の非対称性

- **状態**: done (`2f533306`)
- **箇所**: `include/mosa/runtime.hpp:182-189`、`215-219`、`src/machine/native.cpp:477`、`551`
- **問題**: `PB-m02`（`c35345a6`）で `Ctrl::Native` 再開枠専用の `rt::var` と `rt::frame_cut` には `assert(regs.words[frame] == 0)` が入りましたが、対になるゴール枠専用の `rt::arg`（`runtime.hpp:187-188`）と `rt::frame_module`（`runtime.hpp:217-218`）のヒープ分岐には `regs.words[frame] != 0`（および `rt::arg` の `index < goal_word_arity(regs.words[frame + 1])`）がありません。誤って `Ctrl::Native` 枠へ `rt::arg(r, frame, 0)` を呼ぶと、`words[frame + 4]` の関数ポインタ生ビットを `Cell` として黙って読み出します。また `rt::can_tail_loop` と `rt::lookup_dispatch` は `regs.unit != nullptr` と配列境界を検査していますが、`rt::call_goal`（`native.cpp:477`）と `rt::interpret_clause`（`native.cpp:551`）は未登録タグ時に `nullptr` になり得る `regs.unit`（`native.cpp:438`）を無検査で参照しています。
- **修正案**: `rt::arg` に `regs.words[frame] != 0 && index < goal_word_arity(regs.words[frame + 1])`、`rt::frame_module` に `regs.words[frame] != 0`、`rt::call_goal` に `regs.unit != nullptr && number < regs.unit->calls.size()`、`rt::interpret_clause` に `regs.unit != nullptr && entry < regs.unit->entries.size()` の `assert` を追加してください。

### AB2-m02. アタッチ済み述語に対する空ソース単位の上書き `attach` で `hold_native_scans` が抜ける

- **状態**: done (`da78e445`)
- **箇所**: `src/machine/native.cpp:152-168`、`236-251`
- **問題**: 通常の `mosac` 経路は `load_source` → `take_over` → `detach_native` を通ってから `attach_unit` に入るため問題ありません。ただし C++ 埋め込み側が `unit.source == ""` かつ同一指紋の別単位 `U2` を `rt::install_unit` で追加した際、旧単位 `U1` の `Pick::Native` 選択点 `E1` が開いたまま待機中（`cursor == kNoClause`）だと、`attach` が `predicate.native` と `predicate.native_unit` を直接 `U2` で上書きします。その後に `detach_native` が走ると、`clause_alternative`（238行）が `entry.native_unit != predicate.native_unit` で `E1` を弾いて `scan_log` に記録し損ね、`retire_clauses` が `E1` の未読フォールバック節を回収してしまいます。
- **修正案**: `attach`（`src/machine/native.cpp:152`）の冒頭で `if (predicate.native != nullptr) hold_native_scans(machine, predicate);` を呼んでから `predicate.native` / `predicate.native_unit` を更新してください。

### AB2-m03. `native_tail_test` のリンク順により `libmosa.a` 重複警告が出る

- **状態**: done (`fb566465`)
- **箇所**: `tests/tests.cmake:549`、`CMakeLists.txt:265-266`
- **問題**: `mosa_pl_lists` は `PRIVATE mosa_lib`（`CMakeLists.txt:266`）を持つため、CMake が `pl/libmosa_pl_lists.a` の後ろへ推移的に `libmosa.a` を並べます。`tests/tests.cmake:549` が `PRIVATE mosa_lib mosa_pl_lists` の順で指定しているため、最終リンク引数が `libmosa.a pl/libmosa_pl_lists.a libmosa.a` となり、Release / ASan の両ビルドで Apple `ld` が `ld: warning: ignoring duplicate libraries: 'libmosa.a'` を出力します。
- **修正案**: `tests/tests.cmake:549` を `target_link_libraries(native_tail_test PRIVATE mosa_pl_lists mosa_lib)` の順に入れ替えてください（`mosa_lib` の公開インクルード・警告フラグを維持したまま、`libmosa.a` が1回に集約されます）。

### AB2-m04. ネイティブ系テスト3本（`777`・`772`・`750` 行）が 800行上限に迫っている

- **状態**: done (`37300b8b`)
- **箇所**: `tests/cpp/native_tail_test.cpp`（777行）、`tests/cpp/native_reg_test.cpp`（772行）、`tests/cpp/native_test.cpp`（750行）、`docs/STATUS.md:9`、`docs/open-items.md:103`
- **問題**: [AGENTS.md](../AGENTS.md) は1ファイル800行以下（超過前に分割）を義務付けています。現在 [STATUS.md](STATUS.md) と [open-items.md](open-items.md) では 749行の `src/machine/lgt_exec.cpp` のみを「次回編集前に分割」として追跡していますが、`native_tail_test.cpp` は残り23行しか余裕が無く、`AB2-I01` の回帰テストをそのまま足すと 800行を超えます。
- **修正案**: [open-items.md](open-items.md) の分割対象に上記テスト3本を追記し、`AB2-I01` のテスト追加前に `native_tail_test.cpp` を分割してください。

### AB2-m05. `2026-12-10-phase-a-b-review-fixes.md` 内の未エスケープな `operator new[]` 表記

- **状態**: done（本コミット。既にインラインバッククォート内であったが、簡易正規表現リンク検査でも誤検出されないようコードブロックへ整形）
- **箇所**: `docs/superpowers/plans/2026-12-10-phase-a-b-review-fixes.md`
- **問題**: 地の文にバッククォート無しで書かれた `operator new[](std::size_t size)` や `::operator new[](32)` 等が9箇所あり、Markdown パーサやリンク検査スクリプトが `[](...)` を壊れた相対ファイルリンクとして検出します。
- **修正案**: `docs/` 配下にリンクチェッカをかける運用とする場合、該当箇所をインラインコード（バッククォート）で囲んでください。

---

## フェーズ別監査と再現手順 — 生成コード経路と前回16件の修正はすべて健全

### 検証手順と実行ゲート

コミット `2aa09cbc`（macOS `arm64` / Apple Clang）に対し、通常の `macos-clang` Release ビルドと、`tests/tmp/build-asan` に分離した Debug + ASan/UBSan ビルド（`-fsanitize=address,undefined -fno-sanitize-recover=all`）の双方で以下を実行しました。

1. **Release ビルドと単体テスト**: `cmake --build --preset macos-clang`（コンパイラ警告 0件）の後、`builtin_dispatch_test`、`embody_alloc_test`、`native_reg_test`、`native_tail_test`、`native_test`、`codegen_test` の6本すべて通過。
2. **GC ストレステスト**: `MOSA_GC_STRESS=1` を付与して `native_reg_test`、`native_tail_test`、`embody_alloc_test`、`native_test` の4本すべて通過。
3. **ASan + UBSan 単体テスト**: 上記6バイナリをサニタイザ有効で再ビルド・実行し、6本すべてメモリエラー・リーク・未定義動作 0件で通過。
4. **Prolog・デバッガ・マニュアル・適合性・差分テスト**:
   - `ctest --test-dir build -j 4 -R "^(prolog_|suite_super|debugger|assert_shared|goal_shared)"` — `22/22` 件通過。
   - `ctest --test-dir build -R "^manual_"` — `16/16` 件通過（`manual_en_ja` 19.54秒を含む。マニュアル検査は作業ディレクトリを共有するため逐次実行で確認）。
   - `ctest --test-dir build -j 4 -R "^(mosac_debug_trace|diff_tests_pl)$"` — `2/2` 件通過（19.26秒、インタプリタ／`mosac` 一致率 `7,416/7,416` を維持）。
   - `ctest --test-dir build -R "reattach_tail"`（`standalone_reattach_tail`） — 通過（2.41秒）。
   - `./build/mosatest --suite tests/conformance` — 通過（ISO `2317/2334`・ライブラリ `600/605` を維持、作業ツリーへの汚れ無し）。
5. **`AGENTS.md` 規約の機械検査**: `6d3e0116..2aa09cbc` の変更95ファイルすべてをスクリプトで走査し、800行超えファイル 0件（最大 777行）、60行超え関数 0件（最大は `src/machine/choice.cpp:backtrack` の 58行）、禁止構文（生 `new`/`delete`、`reinterpret_cast`、C配列、マクロ、コンパイラ拡張、`src/platform/` 外の `#ifdef _WIN32`）0件、[ADR 0031](adr/0031-native-registers-and-tail-loop.ja.md) 日英の全4節が物理3行以内、[STATUS.md](STATUS.md) が10行（最大99文字/行）であることを確認しました（`embody_alloc_test.cpp` の大域 `operator new`/`delete` 定義は内部で `std::malloc`/`std::free` を呼ぶ標準確保フック置換であり、生ポインタ所有ではありません）。

### 健全性を確認した設計項目

- **フェーズA（`BuiltinTable`・直結ハンドラ61個・`embody_leaf`）**: `valid_builtin_specs()` に非 null ハンドラ・制御構文限定の `kNone`・孤児ハンドラ禁止の `consteval` 検査が揃い（`AB-m03`）、組み込み全180種、`^^/1`（`Skip` フォールスルーと `M:'^^'(X)` のモジュール剥離）、`:-/1,2`（`neck_static`）、内部述語 `$...` 9種（`$once/1`・`$not/1` の `named_as` エラー文脈維持を含む）が従来と完全に一致しています。`Heap` は予約済みの固定仮想アドレス範囲（`AddressRange`）内でページをコミットするだけで、`run_loop` の GC 安全点以外ではセルを再配置しないため、`embody_leaf` が16引数以下を `std::array<Cell, 16>` に置く最適化は GC 安全です。匿名変数の `@<` 順序、`SharedTable` 共有、`ResourceLimit("heap_limit")` 送出時の例外安全性、MSVC `/MTd` 向けの確保回数較正（`AB-m02`）もすべて成立しています。
- **フェーズB（単位解決・レジスタ不変条件・5つの Spill 境界・GC・自己末尾ループ・H-05）**:
  - トランポリン境界の不変条件 `native_reg_active == (ip == rt::kRegFrame)`（`src/machine/engine.cpp:370`）が、5つの退避境界（`push_alternative`、`interpret_clause`、`settle_cleanups`、`park_exec`、`load_once`）および入れ子の `run_loop`（`write_portray.cpp`、`load_directive.cpp`）、`catch`/`throw`、`call_cleanup`、`abort`、`halt` の全経路で保たれています。
  - `call_native` は C++ スタック上で即座に `run_loop` へ戻るため、入れ子クエリや指示実行と `Impl::native_regs` が競合しません。
  - GC の `visit_roots` は有効な `native_args[0..native_arity)` だけを走査して上位スロットの古いセルを保持せず、`Ctrl::Native` の10ビット単位スロットと `slot >= 1023` 時の `WordKind::Raw` 拡張語もスライドコンパクションを跨いで正確に復元されます。
  - `emit_self_tail_call` は C++ 局所変数へ全引数を退避してからレジスタを更新するため `swap(X, Y)` のような引数エイリアシングが起きず、`kTailLoopBudget = 64` による安全点遅延の上限、定義先 `PredKey` 刻印と `can_tail_loop` の関数＋単位二重照合によるリンカ ICF・動的再アタッチ耐性も万全です。
- **前回レビュー16件の解消確認**: `PB-I01`〜`PB-I04`、`PB-m01`〜`PB-m04`、`AB-I01`、`AB-m01`〜`AB-m07` を1件ずつ実コードとテストで照合しました。特に前回 Important だった `tl_len_3`（`tests/cpp/native_tail_test.cpp:630-700`）は、`r.tail_budget = rt::kTailLoopBudget` と `rt::set_reg_cont` を備えたうえで、非トレース時は実際に自己末尾ループで回ること（成功・失敗の両継続で `g_dbg_tail_entries == 1`）と、`trace` 有効時は毎段ループを抜けて Call/Exit 箱を出すこと（`g_dbg_tail_entries == 3`）の双方を実証できています。

## 検証の限界と次の一手

- **検証環境の限界**: 本監査の実機実行は macOS（`arm64` / Apple Clang）上で行いました。Linux（GCC / Clang）、Windows MSVC（`/MTd` Debug STL および `/OPT:ICF`）、ならびにローカル macOS サンドボックスが `ulimit -s 1024` に `EPERM` を返す 1 MiB 小スタック実行（`stack_deep_meta`）についてはコード上の静的検証にとどまるため、次回プッシュ時の GitHub Actions 3-OS マトリクスでの最終確認が必要です。
- **推奨する次の一手**:
  1. まず `tests/cpp/native_tail_test.cpp`（現在 777行、`AB2-m04`）を2ファイルに分割し、800行上限に対して十分な余白を作ります。
  2. `rt::call_goal` のアリティ不一致修正（`AB2-I01`）と、`runtime.hpp` / `native.cpp` の `assert` 4箇所（`AB2-m01`）および `attach` 冒頭の `hold_native_scans` 1行（`AB2-m02`）を入れ、ASan + `MOSA_GC_STRESS=1` 下で `run_loop` まで回す回帰テストを追加します。
  3. `tests/tests.cmake:549` のリンク順を `mosa_pl_lists mosa_lib` に直して Apple `ld` の重複ライブラリ警告（`AB2-m03`）を解消したうえで、`mosa 0.5.4` のリリース判定へ進みます。
