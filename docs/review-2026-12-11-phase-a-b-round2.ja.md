[English](review-2026-12-11-phase-a-b-round2.md) | 日本語

# フェーズA・フェーズB 修正後厳格コードレビュー（2026-12-11・第2回）

[review-2026-12-11-phase-a-b.ja.md](review-2026-12-11-phase-a-b.ja.md) の指摘6件（`AB2-I01`、`AB2-m01`〜`AB2-m05`）解消後の `main` ブランチ（範囲 `6d3e0116..cff846f3`、変更98ファイル）を対象に、**フェーズA**（インタプリタの `BuiltinTable` O(1) 振り分け・`embody_leaf` スタック配列化）および **フェーズB**（[ADR 0031](adr/0031-native-registers-and-tail-loop.ja.md): O(1) 単位解決・16引数固定レジスタ・有界自己末尾再帰ループ）を厳格に監査したレポートです。判定基準は [ADR 0031](adr/0031-native-registers-and-tail-loop.ja.md)・[ADR 0009](adr/0009-native-code.ja.md)・[ADR 0010](adr/0010-gc-heap-growth.ja.md)・[ADR 0016](adr/0016-call-cleanup.ja.md)・[ADR 0028](adr/0028-debugger-box.ja.md)・[SPEC.ja.md](SPEC.ja.md) 第6節・[AGENTS.md](../AGENTS.md) に置いています。

- **結論と総合判定**:
  - **指摘件数**: Critical 0件、Important 1件（`AB3-I01`）、Minor 4件（`AB3-m01`〜`AB3-m04`）
  - **フェーズA（`mosa` インタプリタ高速化）**: **承認（`Approve`）** — 組み込み手続き全180種、`^^/1`、`:-/1,2`、内部 `$...` 述語、末端ゴール引数スタック配列化に機能欠陥はありません（テスト堅牢性・コメントの Minor 2件のみ）。
  - **フェーズB（`mosac` レジスタ渡し・自己末尾ループ）**: **要修正1件付き承認（`With fixes`）** — 過去3回のレビュー指摘計22件（`PB-*`、`AB-*`、`AB2-*`）の修正はすべて健全ですが、入れ子ゴール実行（`with_output_to/2`・`print/1,2`）と開いた `Pick::Native` 選択点の相互作用で ISO 7.5.4 論理更新ビュー（H-05）が壊れる差分バグ（`AB3-I01`）を実機確認したため、リリース前の修正を推奨します。

過去レビューとの関係: [review-2026-12-10.ja.md](review-2026-12-10.ja.md)（`PB-*` 8件）、[review-2026-12-10-phase-a-b.ja.md](review-2026-12-10-phase-a-b.ja.md)（`AB-*` 8件）、[review-2026-12-11-phase-a-b.ja.md](review-2026-12-11-phase-a-b.ja.md)（`AB2-*` 6件）の計22件は `cff846f3` 時点で全件解消済みであることを再確認しました。本監査ではサブシステム間の深い相互作用、公開ランタイム境界の防衛性、テスト・仕様整合性を重点的に精査しています。

## 指摘一覧

| ID | 対象 | 重要度 | 項目 | 箇所 | 状態 |
| --- | --- | --- | --- | --- | --- |
| AB3-I01 | Phase B | Important | `with_output_to/2`・`print/1,2`（`portray/1`）が `machine.stack` を古い `Snap::stack` で丸ごと上書きするため、入れ子読み込み時に `hold_native_scans` が下層 `Pick::Native` 選択点へ刻印した `cursor` が `kNoClause` へ先祖返りし、H-05 の第2解以降が黙って消失する（`mosa` / `mosac` 解不一致） | `src/builtins/write_portray.cpp:82-93`、`183`、`202`、`src/machine/native.cpp:260-297`、`src/builtins/database_sweep.cpp:42-46` | done (`da957efe`) |
| AB3-m01 | Phase B | Minor | `attach_unit` が `NativeEntry::proc == nullptr` を弾かず、手書き単位で指紋一致時に `predicate.native_ids` が消去され `native == nullptr` なのに `native_unit != nullptr` となる不変条件違反が起き得る | `src/machine/native.cpp:148-190`、`302-310` | done (`7f7b7448`) |
| AB3-m02 | Phase B | Minor | `Ctrl::Native` 専用の `rt::var`・`rt::frame_cut` の `assert` が `kNativeBit` と `vars.size()` 上限を検査しておらず、`AB2-m01` の `rt::arg` と非対称 | `include/mosa/runtime.hpp:182-202` | done (`30c10ad7`) |
| AB3-m03 | Phase A | Minor | `measure_vector_allocs` が定数 `0` の要素値だけを読み `probe.data()` をエスケープさせていないため C++20 の allocation elision に弱く、`embody_alloc_test` に C++17 `std::align_val_t` 版オーバーロードが無い | `tests/cpp/embody_alloc_test.cpp:23-60`、`87-94` | done (`628435c8`) |
| AB3-m04 | Phase A | Minor | `run_format_support` に旧線形探索前提のコメントが残存し、非 `const` な公開 API `Machine::atoms()` に `BuiltinTable` が前提とする追記専用不変条件の明記が無い | `src/builtins/format_support.cpp:105-118`、`include/mosa/machine.hpp:50`、`src/codegen/emit.cpp:97` | done (`df859bd0`) |

---

## Important — 入れ子ゴールのスナップショット復元が昇格済み `Pick::Native` 選択点を破壊する

### AB3-I01. `write_portray.cpp` の `machine.stack = saved.stack` が `hold_native_scans` の刻印を消し、H-05 論理更新ビューが崩壊する

- **状態**: done (`da957efe`)
- **箇所**: `src/builtins/write_portray.cpp:82-93`、`183`、`202`（相互作用先: `src/machine/native.cpp:260-297`、`src/machine/load_directive.cpp:317-375`、`src/builtins/database_sweep.cpp:42-46`）
- **原因と反例トレース**:
  1. インタプリタの `Pick::Clauses` 選択点は生成時から `entry.cursor = id_2` と `entry.generation` を保持し `machine.scan_log` に登録されます。一方、`mosac` の `Pick::Native` 選択点 `E1`（`rt::push_alternative`）はアタッチ中は `entry.cursor == kNoClause` のまま積まれ、述語が再定義された瞬間に `detach_native` → `hold_native_scans`（`src/machine/native.cpp:260-297`）が `machine.stack` および `machine.parked` 上の `E1` を in-place で `entry.cursor = predicate.native_ids[number - 1]`・`entry.generation = db_generation`・`pred_*` に書き換えて `scan_log` へ登録する設計です。
  2. `E1` が開いた状態で `with_output_to/2`（または `print/1,2` の `portray/1` フック）に入ると、`write_portray.cpp:183` の `Snap saved = take_snap(machine);` が `E1.cursor == kNoClause` 時点の `machine.stack` を丸ごと値コピーします。
  3. その入れ子ゴール内で一般指示 `:- (consult('rep.pl'), true).` を含むファイルを読み込むと、`run_parked`（`load_directive.cpp:317-375`）下で `take_over` → `detach_native` → `hold_native_scans` が退避中の `E1` を正しく昇格して `scan_log` に記録し、`unpark_exec` が更新済みの `stack` と `scan_log` を `machine` に戻します。
  4. ところが `with_output_to/2` 終了時の `write_portray.cpp:202` で `machine.stack = saved.stack;` が実行され、`Barrier` より下にある `E1` が `cursor == kNoClause`（`generation == 0`）の古いコピーで上書き破壊されます（`Snap` は `scan_log` を管理していないため `scan_log` にだけ記録が残り不整合となります。同様に、下層選択点に対して入れ子ゴール中に行われた `abolish/1` 等の `exhaust` 更新も巻き戻されます）。
  5. 直後に同述語を呼んで `enter_user` → `purge_static` → `scan_reaches`（`database_sweep.cpp:42-46`）が走ると、`E1.cursor != kNoClause` が偽と判定されて旧第2節 `id_2` が到達不能な dead clause として消去されます。その後バックトラックで `E1` が再開して `rt::interpret_clause` → `native_position` に入ると、`id_2` が消滅しているため第2解が黙って失敗します。
- **実機での最小再現**:
  ```prolog
  % main.pl
  p(first).
  p(X) :- (false -> halt ; X = second).
  :- initialization(main, main).
  main :-
      findall(X-After,
              (p(X),
               (X == first -> with_output_to(atom(_), consult('dir.pl')), p(After)
                            ; After = second_ok)),
              L),
      write(L), nl.
  ```
  `dir.pl` に `:- (consult('rep.pl'), true).`、`rep.pl` に `p(replaced).` を置いて実行した実機結果:
  - `./build/mosa main.pl` → `[first-replaced,second-second_ok]`（ISO 7.5.4 準拠）
  - `./build/mosac run main.pl` → `[first-replaced]`（第2解が消失）
- **修正案**:
  - `src/builtins/write_portray.cpp:202` で `machine.stack = saved.stack;` と丸ごと上書きせず、`machine.stack.resize(saved.stack.size());` で `Barrier` 以上を切り詰めたうえで、`0 .. saved.stack.size() - 1` については `disarm`（`write_portray.cpp:95-99`）が変更した `armed` フラグのみを `saved.stack[i].armed` から復元し、さらに `prune_scan_log(machine);` を呼んで `Barrier` より上の走査記録を掃除してください（`Barrier` より下の `machine.stack` 要素自体は入れ子実行中の GC でも `visit_roots` が毎回最新位置へ更新しているため、`resize` 方式のほうが GC 整合性も保たれます）。
  - `tests/pl/native.pl`（`mosatest --diff` 対象）に、`with_output_to/2` 内の入れ子指示による再定義と開いた `Pick::Native` 選択点の回帰テストを追加してください。

---

## Minor — ランタイム境界の対称性・確保テスト耐性・旧コメント整理

### AB3-m01. `attach_unit` が `NativeEntry::proc == nullptr` を弾かず、`native_ids` 消失と `native_unit` 不変条件違反が起き得る

- **状態**: done (`7f7b7448`)
- **箇所**: `src/machine/native.cpp:148-190`、`302-310`
- **問題**: `mosac` 生成単位では `NativeEntry::proc` は常に非 null であり、`attach`（`native.cpp:158`）には `proc != nullptr && always_pushes_choice(predicate)` のガードがあります。しかし `attach_unit`（`native.cpp:179`）が `unit.entries[index].proc != nullptr` を検査しないため、公開 `include/mosa/runtime.hpp` 経由の手書き単位で指紋一致かつ `proc == nullptr` のエントリが渡されると、157行 `if (predicate.native != nullptr)` を素通りしたうえで 163行 `predicate.native_ids.clear()` がデタッチ済み述語の節 ID 表を消去し（開いた選択点の `native_position` 308–309行で第2解以降が黙って失敗）、さらに `predicate.native == nullptr` なのに `predicate.native_unit == &state` が残って以降の `detach_native` でも掃除されない半端な状態になります。
- **修正案**: `attach_unit`（`native.cpp:179`）の条件を `if (unit.entries[index].proc != nullptr && attachable(machine, predicate, unit.entries[index].fingerprint))` とし、`attach` 冒頭に `assert(proc != nullptr);` を置いて不変条件を統一してください（158行の `proc != nullptr` 判定も不要になります）。

### AB3-m02. `rt::var` と `rt::frame_cut` のデバッグ `assert` が `kNativeBit` と `vars.size()` 上限を見ていない

- **状態**: done (`30c10ad7`)
- **箇所**: `include/mosa/runtime.hpp:182-202`、`src/machine/native_redo.cpp:26-28`
- **問題**: `AB2-m01` で `rt::arg`（`runtime.hpp:187`）には `regs.words[frame] != 0 && index < goal_word_arity(...)` が入りましたが、`Ctrl::Native` 専用の `rt::var`（195行）と `rt::frame_cut`（200行）は `regs.words[frame] == 0` しか検査していません。`Extra` 枠（`src/machine/state_count.cpp:147`）も `words[frame] == 0`（かつ `kNativeBit` は 0）であるため、`Extra` 枠との取り違えや `rt::var` の `index` 範囲外を検出できません。
- **修正案**: 両方の `assert` に `(regs.words[frame + 1] & kNativeBit) != 0` を加え、`rt::var` には `index < static_cast<std::size_t>((regs.words[frame + 1] >> 32) & kNativeCountMask)` を追加してください。
- **補足**: コミット `30c10ad7` では `frame_native_unit`（`src/machine/native_redo.cpp:26-28`）にも同様の `kNativeBit` アサートを追加しました。

### AB3-m03. `embody_alloc_test.cpp` の allocation elision 耐性と `std::align_val_t` 版オーバーロード未置換

- **状態**: done (`628435c8`)
- **箇所**: `tests/cpp/embody_alloc_test.cpp:23-60`、`87-94`
- **問題**:
  1. `measure_vector_allocs`（87–94行）はゼロ初期化された要素値 `probe[0].raw()` のみを `volatile` に読み出しており、`probe.data()` のポインタをエスケープさせていません。C++20 の new-expression elision（`[expr.new]/13`）により、将来のコンパイラ最適化や LTO が `probe[0].raw() == 0` を畳み込んでヒープ確保自体を除去（`expected_news == 0`）する余地があります。
  2. グローバルな確保フック置換（23–60行）で C++17 以降の `std::align_val_t` 版 `operator new` / `operator delete` 10個が未置換です。現状の `Cell`（8バイト境界）では実害はありませんが、標準ライブラリ内部が over-aligned 確保を行う環境では `g_news` / `g_live` カウンタから漏れます。
- **修正案**: `measure_vector_allocs` で `check_harness_self_test` と同様に `const void* volatile keep_ptr = probe.data();` でアドレスをエスケープさせてください。また必要に応じて `std::align_val_t` オーバーロードの扱いも注記または補完してください。

### AB3-m04. `format_support.cpp` の旧線形探索コメント残存と `Machine::atoms()` の追記専用契約

- **状態**: done (`df859bd0`)
- **箇所**: `src/builtins/format_support.cpp:105-118`、`include/mosa/machine.hpp:50`、`src/codegen/emit.cpp:97`
- **問題**:
  1. `run_format_support`（`format_support.cpp:106`）に旧線形ディスパッチ時代のコメント `// どのゴールもここを通るので、名前を引く前に引数の数で外す。` が残っていますが、`BuiltinTable` 化により現在は `$stream_column/2` と `$format_radix/4` しかここへ到達しません。
  2. 公開 API `Machine::atoms()`（`machine.hpp:50`）は非 `const` の `AtomTable&` を返します。`BuiltinTable` は `Impl` 構築時の事前 intern ID に依存しており（`emit.cpp:97` の `ClauseText` も同じ初期化順を前提としています）、埋め込み側が `machine.atoms()` に別テーブルを再代入すると `BuiltinTable` の ID 対応が黙って崩れます。
- **修正案**: `format_support.cpp:106` のコメントを現行設計に合わせて更新し、`Machine::atoms()` が追記専用である旨を明記するか `AtomTable` のコピー／ムーブ代入を内部限定にしてください。

---

## 検証サマリ

コミット `cff846f3`（macOS `arm64` / Apple Clang）上で作業ツリーを一切変更せず以下を実機検証しました。

1. **Release ビルドと主要テスト**: `cmake --build --preset macos-clang`（警告 0件）、`builtin_dispatch`・`embody_alloc`・`native_reg`・`native_tail`・`native_reattach`・`codegen`・`debugger`・`mosac_debug_trace`・`standalone_reattach_tail`・`diff_tests_pl`（`10/10` 通過）。
2. **GC ストレス実行**: `MOSA_GC_STRESS=1` 下で `native_reg_test`・`native_tail_test`・`native_reattach_test`・`embody_alloc_test`・`native_test`（`5/5` 通過）。
3. **Debug + ASan/UBSan 検証**（一時ビルドディレクトリで実施後削除）: `-DCMAKE_BUILD_TYPE=Debug -fsanitize=address,undefined -fno-sanitize-recover=all` でフェーズA・B単体テスト7本およびネイティブ系3本の `MOSA_GC_STRESS=1` を実行し、メモリエラー・リーク・未定義動作 0件で全通過。
4. **マニュアル・`AGENTS.md` 機械監査**: `./build/mosatest --manual docs/manual --all-tables`（`268 checked, 40 skipped, 0 failed`）。`6d3e0116..cff846f3` 全98変更ファイルで 800行超え 0件（最大 `tests/cpp/native_reg_test.cpp` 772行、`tests/cpp/native_test.cpp` 750行）、60行超え関数 0件（最大 `src/machine/choice.cpp:backtrack` 58行）、禁止構文 0件、ADR 0031 各節3行以内、`docs/STATUS.md` 10行（最大98文字/行）を確認しました。

## 推奨される次の一手

1. `AB3-I01`（`src/builtins/write_portray.cpp` の `resize`＋`armed` のみ復元＋`prune_scan_log`）を修正し、`tests/pl/native.pl`（`mosatest --diff`）へ `with_output_to/2`＋入れ子指示再定義の回帰テストを追加します。
2. あわせて `AB3-m01`〜`AB3-m04` のガード・コメント整理を反映します（`tests/cpp/native_reg_test.cpp` や `tests/cpp/native_test.cpp` へテストを追加する場合は、`docs/STATUS.md` の記載どおり先に分割してください）。
