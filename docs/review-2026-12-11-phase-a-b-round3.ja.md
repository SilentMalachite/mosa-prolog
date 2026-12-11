[English](review-2026-12-11-phase-a-b-round3.md) | 日本語

# フェーズA・フェーズB 第2回レビュー修正のレビュー（2026-12-11・第3回）

[review-2026-12-11-phase-a-b-round2.ja.md](review-2026-12-11-phase-a-b-round2.ja.md) の指摘（`AB3-I01`、`AB3-m01`〜`AB3-m04`）を解消した `main` の 5 コミット（`cff846f3..df859bd0`）をレビューしました。

- **判定**: **承認**。Critical 0 件、Important 0 件、Minor 5 件（`AB4-m01`〜`AB4-m05`）。どれもリリースを止めるものではありません。
- **確認したこと**:
  - `AB3-I01` は直っています。`cff846f3` を別にビルドすると再現コードの `mosac run` は `[first-replaced]` でしたが、`df859bd0` ではインタプリタと同じ `[first-replaced,second-second_ok]` になります。`print/1` → `portray/1` の道も同じく直っています。
  - 入れ子の実行は `Barrier` より下を縮めません。失敗、例外（`propagate_throw` が `Barrier` で止まる）、abort（`run_abort_cleanups` が `Barrier` の上までしか切らない）、halt のどれでも `assert(size >= floor)` は成り立ちます。古い写しが戻していた欄のうち戻す必要があったのは `disarm` が外した `armed` だけで、ほかの書き換え（`hold_native_scans`、abolish の exhaust、GC の再配置）は残すのが正しい動きです。
  - スタックの写しを戻す入れ子の実行は `run_goal` だけで、`run_parked` は swap で脇に置きます。`prune_scan_log` は `erase_if` で消すので、`scan_log` の位置の昇順は保たれます。
  - 新しく足した assert（`AB3-m01`、`AB3-m02`、`frame_native_unit`）の呼び出し元は、どれも `Ctrl::Native` 枠しか渡していません。
  - `ctest --preset macos-clang` は `long_literal`、`stack_deep_meta`、`mosac_deep_file`、`mosac_deep_body`、`mosac_deep_collect` 以外が通りました。この 5 件は、レビューのサンドボックスがスタック上限を変えられず `operation not permitted` で落ちたものです。今回の変更とは関係ありませんが、サンドボックスの外で流し直す必要があります。

## 指摘一覧

| ID | 対象 | 重要度 | 項目 | 箇所 | 状態 |
| --- | --- | --- | --- | --- | --- |
| AB4-m01 | Phase B | Minor | `write_portray.cpp` の頭のコメントが古く、新しいテストファイルが載っていない | `src/builtins/write_portray.cpp:1-6` | done (`6c06508b`) |
| AB4-m02 | Phase B | Minor | `restore_armed` が外した `Catch` 枠を添字だけで見分けている | `src/builtins/write_portray.cpp:25-27`、`97-112` | done (`6c06508b`) |
| AB4-m03 | Phase B | Minor | `native_ab3_with_output_to_abolish` は修正前のコードでも通る | `tests/pl/native.pl:590-591`、`624-630` | done (`5db587ff`) |
| AB4-m04 | Phase B | Minor | `check_null_proc_entry_ignored` が名前の違う 2 つの単位で 1 つの `UnitTag` を使い回している | `tests/cpp/native_reattach_test.cpp:384-420` | done (`3d6ec54e`) |
| AB4-m05 | Phase A/B | Minor | 第2回レビュー文書で `AB3-m04` の状態が「本コミット」のままで、`frame_native_unit` の assert に触れていない | `docs/review-2026-12-11-phase-a-b-round2.md:22`、`88` と `.ja.md` | done (`eafd0ba0`) |

---

### AB4-m01. `write_portray.cpp` の頭のコメントが古い

- **状態**: done (`6c06508b`)
- **箇所**: `src/builtins/write_portray.cpp:1-6`
- **問題**:
  1. 5 行目に「移しただけで、振る舞いは変えない」とあります。`AB3-I01` で `run_goal` の振る舞いが変わったので、この文はもう正しくありません。
  2. テストの行に、`AB3-I01` の回帰テストを置いた `tests/pl/native.pl` がありません。`AGENTS.md` は頭のコメントにテストファイル名を書くよう求めています。
- **修正**: 「移しただけ」の文を消すか書き直し、テストの行に `tests/pl/native.pl` を足します。

### AB4-m02. `restore_armed` が添字だけを頼りにしている

- **状態**: done (`6c06508b`)
- **箇所**: `src/builtins/write_portray.cpp:25-27`（`Snap::disarmed_catches`）、`97-112`（`disarm`、`restore_armed`）
- **問題**: `disarm` は添字だけを記録し、`restore_armed` は `pick == Pick::Catch` を `assert` でしか確かめていません。Release ビルドで万一前提が崩れると、`Catch` でない枠の `armed` を立ててしまいます。`Pick::DebugBox` では `armed` の意味が違うので、壊れても気づけません。同じ種類の参照を、`CatchRecord` と `ScanRecord` は添字と `effect_id` の組で守っています。
- **修正**: `disarm` で `{index, effect_id}` を記録し、`restore_armed` は `index < stack.size()`、`pick == Pick::Catch`、`effect_id` の一致がそろったときだけ `armed` を立てます。Debug ビルド用の `assert` は残します。

### AB4-m03. `native_ab3_with_output_to_abolish` は回帰を捕まえない

- **状態**: done (`5db587ff`)
- **箇所**: `tests/pl/native.pl:590-591`（コメント）、`624-630`（テスト）
- **問題**: 同じゴールを `cff846f3` のビルドで動かしても `[1,2]-[10,20]` になります。abolish した述語は開いた走査がまだ届く節のために残り、走査の世代が新しい節を隠すので、古い写しで戻しても見える違いが出ません。`retract/1` の選択点で試した変種も、修正の前後で同じ結果でした。このテストは壊れないことを見る確認用ですが、コメントは `AB3-I01` の abolish の道を守っているように読めます。
- **修正**: 入れ子の abolish で何も壊れないことを見るだけのテストで、`AB3-I01` の再現ではないとコメントに書きます。または、修正前のコードで結果が変わる例に差し替えます。そうした例が無いなら、そのこともコメントに書きます。

### AB4-m04. `check_null_proc_entry_ignored` が 1 つの `UnitTag` を 2 つの単位で使っている

- **状態**: done (`3d6ec54e`)
- **箇所**: `tests/cpp/native_reattach_test.cpp:384-420`
- **問題**: `null_while_attached` と `null_while_detached` を同じ `kNullProcBadTag` で入れています。2 度目は同じタグの入れ直し（`PB-I02`）の道を通るので、テストがその動きに黙って頼る形になり、意図が読み取りにくくなっています。
- **修正**: 単位ごとに別の `UnitTag` を使います。同じタグの入れ直しを狙っているなら、その旨をコメントに書きます。

### AB4-m05. 第2回レビュー文書の抜け

- **状態**: done (`eafd0ba0`)
- **箇所**: `docs/review-2026-12-11-phase-a-b-round2.md:22`、`88` と、`docs/review-2026-12-11-phase-a-b-round2.ja.md` の同じ行
- **問題**:
  1. `AB3-m04` の状態が「done（本コミット）」のままで、ほかの行はコミットのハッシュを書いています。
  2. コミット `30c10ad7` は `frame_native_unit`（`src/machine/native_redo.cpp:26-28`）にも `kNativeBit` の assert を足しましたが、`AB3-m02` の節に書かれていません。
- **修正**: 日英両方で「本コミット」を `df859bd0` に置き換え、`AB3-m02` の節に `frame_native_unit` の assert について 1 行足します。
