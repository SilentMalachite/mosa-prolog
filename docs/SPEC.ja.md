[English](SPEC.md) | 日本語

# Mosa Prolog 仕様書（SPEC）

この文書は [英語版](SPEC.md) の日本語訳です。食い違うときは英語版に従います。

C++20 で実装する ISO/IEC 13211-1 準拠 Prolog 処理系 **Mosa Prolog**（リポジトリ名 `mosa-prolog`）の技術仕様です。エージェントの作業ルールとディレクトリ構成は [AGENTS.ja.md](../AGENTS.ja.md) にあります。

## 1. 目的と非目標

**命名規則**: コマンドは `mosa`（インタプリタ）、`mosac`（コンパイラ）、`mosatest`（テストランナー）。ランタイムは `libmosa`、公開ヘッダは `include/mosa/`、C++ 名前空間は `mosa`、環境変数接頭辞は `MOSA_` です。

**目的（優先順）**

1. ISO/IEC 13211-1（コアおよび Cor.1〜3）に準拠し、公開準拠テストスイートで高い合格率を達成する。
2. アトム・識別子・入出力・ファイルパスのすべてで UTF-8 と日本語を自然に扱う（Unicode コードポイント単位）。
3. 実用的な述語ベースのモジュールシステムを提供する（13211-2 構文、SWI-Prolog 互換の意味論）。
4. Prolog プログラムをポータブルな C++20 経由で単独の実行ファイルへ `mosac` 1 コマンドでビルドできるようにする。
5. 対話型インタプリタ（`mosa`）とコンパイル済み実行ファイル（`mosac`）で同一ランタイムを共有し、実行結果を常に一致させる。

**非目標**

- 制約論理プログラミング（CLP(FD) 等）、テーブリング、マルチスレッド・並列実行
- C++20 標準ライブラリと CMake 以外の外部ライブラリ依存（ICU・Boost・GMP は不使用）
- GUI・IDE 連携・クロスコンパイル
- `src/platform/` 外への OS 依存コードの記述

## 2. 成果物とビルド環境

すべての成果物を単一の CMake プロジェクトからビルドします。

| 成果物 | 役割 | 形式 |
| --- | --- | --- |
| `libmosa` | 項表現・ヒープ・GC・単一化・実行エンジン・組込述語・ストリーム・モジュール管理 | 静的ライブラリ |
| `mosa` | 対話型インタプリタ（REPL、`consult/1`、`-g`、`-t halt`、スクリプト実行、デバッガ） | 実行ファイル |
| `mosac` | Prolog → C++20 コンパイラ（`build` / `run` / `emit` / `dist` / `toolchain`） | 実行ファイル |
| `mosatest` | テストランナー（Prolog テスト、準拠スイート、差分テスト、マニュアル検証、ベンチマーク） | 実行ファイル |
| `mosa-mcp` | stdio JSON-RPC 2.0 対応 MCP サーバ（`check_kb` / `reason` / `diagnose` / `what_if`、ADR 0033） | 実行ファイル |

**対応ビルド環境（3 OS すべてで CI 通過）**

| OS | コンパイラ | 備考 |
| --- | --- | --- |
| macOS 26 以降（Apple Silicon） | Xcode 26 以降 / Command Line Tools（Apple Clang 17） | 主開発環境 |
| Linux（Ubuntu 24.04） | GCC 13 以上、または Clang 17 以上 | CI 基準環境 |
| Windows 11（x64） | MSVC 2022（v17.8 以上） | `/utf-8 /permissive- /Zc:__cplusplus` 必須 |

- 言語規格は C++20（`-std=c++20` / `/std:c++20`）固定で、コンパイラ拡張（`__int128`、GNU 拡張など）は使用しません。
- 必須ツールは CMake 3.25 以上と上記コンパイラのみです（macOS・Linux は Ninja 推奨）。
- 警告は `-Wall -Wextra -Wpedantic`（MSVC は `/W4`）とし、CI ではエラー扱いにします。
- 生成される C++ コードも同じ制約に従い、include するのは `<mosa/runtime.hpp>` のみです。
- すべてのテキストファイルは UTF-8（BOM なし）です。

## 3. 言語仕様の範囲

コア仕様は **ISO/IEC 13211-1:1995** に Cor.1（2007）・Cor.2（2012）・Cor.3（2017）を加えたものとし、矛盾時は Corrigenda を優先します。規格解釈の詳細は [iso-notes.ja.md](iso-notes.ja.md) に記録します。

### ISO コアの対応範囲

- **構文（第 6 章）**: トークン化、演算子優先順位（`op/3`）、クォート付きアトム、エスケープ列（`\x...\`、`\uXXXX`、`\UXXXXXXXX`）、`0'c`、`{}`/`[]`、`end_of_file`。
- **項と単一化（7.3）**: 出現検査なしの標準単一化、`unify_with_occurs_check/2`、`subsumes_term/2`、`acyclic_term/1`。
- **実行モデル（7.7）**: SLD 導出、カット（`!`）、`catch/3`・`throw/1`、`call/1..8` 内のローカルカット。
- **エラー体系（7.12）**: `error(Formal, Context)` とすべての ISO 標準 Formal 項。
- **算術（第 9 章）**: 任意精度整数（`bounded = false`、ADR 0025）、IEEE 754 倍精度浮動小数点数、すべての ISO・Cor.2 算術関数。
- **組込述語（第 8 章）**: ISO 標準の組込述語一式（第 7 節）。
- **フラグ（7.11）**: ISO 標準フラグ（`bounded`, `max_integer`, `min_integer`, `integer_rounding_function`, `char_conversion`, `debug`, `max_arity`, `unknown`, `double_quotes`）に加え、`encoding`（`'UTF-8'`）、`version`、`version_data`、`dialect`（`mosa`）、`iso`（`true`）、`japanese_punctuation`、`message_language`、`invalid_utf8`、`trace_gc`、`argv`。
- **ディレクティブ（7.4.2）**: `dynamic/1`、`discontiguous/1`、`multifile/1`、`op/3`、`char_conversion/2`、`initialization/1`、`set_prolog_flag/2`、`include/1`、`ensure_loaded/1`。

### 文法規則（DCG）

- `Head --> Body` 形式の節は読み込み時に通常の節へ変換します（ADR 0024、ISO/IEC 13211-3 準拠）。
- `phrase/2,3` は `system` に組込、`expand_term/2` は `library(dcg)` に配置します（`term_expansion/2`・`goal_expansion/2` は対象外）。
- エクスポート・インポート一覧や `dynamic`/`discontiguous`/`multifile` で `Name//Arity` 記法を使えます。文法規則本体ではソフトカット `*->` にも対応します。

### 条件付きコンパイル

SWI-Prolog 互換の条件付きコンパイル（ADR 0027）を、`mosa`・`mosac` のすべての読み込み経路で提供します。

| ディレクティブ | 動作 |
| --- | --- |
| `:- if(Goal)` | 外側がスキップ中でなければ現在のモジュールで `Goal` を 1 回評価し、成功すれば後続を読み込み、失敗すれば対応する `elif`/`else`/`endif` までスキップする。 |
| `:- elif(Goal)` | 同一ブロックでまだ採用された分岐がない場合のみ `Goal` を評価する。 |
| `:- else` | 先行分岐がいずれも不成立だった場合に後続を読み込む。 |
| `:- endif` | 条件ブロックを閉じる。 |

- 条件の失敗は偽として扱います。条件での例外送出や `halt/0,1` は読み込みの失敗・停止になります。
- スキップ区間ではディレクティブ実行や節の追加を行いません。スキップ区間内の構文エラーは、ブロックの対応が崩れない限り次の `.` まで読み飛ばします。
- `if` と `endif` は同一ファイル内で対応させる必要があります。`:- module/2` は引き続きモジュールファイルの先頭項でなければなりません。

### 処理系定義事項の決定

| 項目 | 決定 |
| --- | --- |
| `max_arity` | `1024` |
| `double_quotes` 既定値 | `codes`（ファイル・モジュール単位で保存・復元） |
| `unknown` 既定値 | `error`（`error` と `fail` に対応） |
| 文字範囲 | Unicode スカラー値 U+0000〜U+10FFFF（サロゲート不可） |
| 文字列型 | なし。`"..."` は `double_quotes` フラグに従う |
| 浮動小数点書式 | 最短往復表現（`std::to_chars`）。`1.5NaN`、`1.0Inf`、`-1.0Inf` も読み書き可能 |
| 整数リテラル | `0b`, `0o`, `0x`, `0'c`, `_` 桁区切りに対応 |
| 整数精度 | 任意精度（`bounded = false`）。`max_integer`/`min_integer` は 64 ビット符号付き整数の上下限を保持。大きさは `--heap-max` のみで制限され、`double` 範囲外の整数を浮動小数点数へ変換すると `evaluation_error(float_overflow)` になる |

### ISO からの意図的な拡張・差異

- **モジュール**: 13211-2 の構文に SWI-Prolog の述語ベース意味論を採用（第 5 節）。
- **全角記号モード**: `japanese_punctuation` フラグによる任意機能（既定 `false`、第 4 節）。
- **非 ISO 述語**: `library(...)` に配置し、`use_module` による明示的インポートでのみ公開。
- 読み取り専用フラグ `iso`（`true`）はコア意味論が ISO 準拠であることを表します（厳密モード切替はありません）。

## 4. 日本語と Unicode 対応

すべての処理で「1 文字 = 1 Unicode スカラー値」として扱います（バイト単位や UTF-16 符号単位ではありません）。

### 内部表現と文字分類

- アトムは UTF-8 バイト列のまま保持し、NFC/NFD 正規化は行いません。ASCII 専用フラグにより `sub_atom/5` などの文字位置計算を高速化しています。
- Unicode 文字分類表（`src/unicode_tables.inc`）は開発時に `tools/gen_unicode_tables.py` で `UnicodeData.txt` から事前生成してコミットするため（バージョンは [unicode-version.md](unicode-version.md)）、ビルド時に Python や ICU は不要です。

| ISO 分類 | Unicode カテゴリ | 例 |
| --- | --- | --- |
| 小文字（アトム先頭可） | `Ll`, `Lo`, `Lm`, `Nl` および `Mn`/`Mc`（先頭不可） | `親`, `たろう`, `カタカナ`, `ß` |
| 大文字（変数先頭） | `Lu`, `Lt` | `X`, `Ä`, `Σ` |
| 数字 | ASCII `0`〜`9` のみ | `123` |
| 記号文字 | ISO 12 記号 + 非 ASCII の `Sm`, `So`, `Pd`, `Po` | `+`, `→`, `≠`, `∧` |
| 空白（レイアウト） | `Zs`, `Zl`, `Zp` + ASCII 空白制御文字 | 全角スペース U+3000 を含む |

- 日本語には大小文字がないため `太郎` は**アトム**になります。日本語名の変数は `_太郎` のようにアンダースコアで始めます。
- `char_conversion/2` の既定値は恒等写像です。

### 全角記号モード（`japanese_punctuation`、既定 `false`）

`true` のとき、字句解析器は次の全角記号を半角と同等に扱います（`writeq/1` は常に半角で出力します）。

| 全角 | 半角 |
| --- | --- |
| `（` `）` | `(` `)` |
| `［` `］` | `[` `]` |
| `，` `、` | `,` |
| `。` | `.`（節末ピリオドのみ。小数点には不可） |
| `：` | `:` |
| `「` `」` | `'` `'`（クォート付きアトム、入れ子不可） |

### 入出力と表示幅

- テキストストリームの既定は `encoding('UTF-8')`（入力では `'UTF-8'`・`utf8`・`'utf-8'` を受理）であり、ファイルのテキストストリームは `open/4` の `bom(true/false)` に対応します（既定は read が `true`、write が `false`、append と binary は読み書きしません）。不正な UTF-8 バイト列は `representation_error(character)` を送出します（`invalid_utf8` が `replace` なら U+FFFD に置換）。
- Windows では `src/platform/console.cpp` が UTF-8 コンソール入出力（`SetConsoleCP(65001)`、`ReadConsoleW`）と標準ストリームのバイナリモードを設定し、改行や `0x1A` の扱いを POSIX と揃えます。ファイルパスは `std::filesystem::path` で Unicode パスに対応します。
- `syntax_error` は行番号とコードポイント単位の列番号を報告します。`format/2,3` の桁揃え（`~t~|`, `~+`）は東アジア文字幅（`W`/`F` を幅 2）を考慮します。

## 5. モジュールシステムと標準ライブラリ

1 ファイルが 1 モジュールに対応し、意味論は SWI-Prolog の述語ベースモジュールに従います。

### 宣言例

```prolog
:- module(家系, [親/2, 祖父/2, op(700, xfx, は)]).
:- use_module(library(lists)).
:- use_module(人名, [姓名分解/3 as 分解]).
:- use_module(人名, except([読み/2])).
:- reexport(library(pairs)).
:- meta_predicate 全員(1, ?).
:- export(新述語/1).
```

### 解決順とスコープ

1. `system`（すべての組込述語と制御構造。再定義不可）
2. 呼び出し元モジュール自身の定義およびインポート済み述語（同名衝突は読み込み時に `permission_error`）
3. デフォルトのインポート元モジュール（通常は `user`、`user` の既定は `system`）

- `M:G` はモジュール `M` の文脈で `G` を実行します（未定義モジュールは `existence_error(module, M)`）。
- `meta_predicate/1`（`:`, `0`〜`9`, `^`, `//`）の該当引数には、呼び出し時に呼び出し元モジュールが付与されます。
- `op/3` はモジュールローカルです。エクスポートした演算子（`op(P, T, N)`）は `use_module/1`・`except/1`・`reexport/1` で伝播します。`user` の演算子はすべてのモジュールから参照できますが、`library(...)` 読み込み時は ISO コアと自モジュールの演算子のみを使用します。
- `double_quotes` と `japanese_punctuation` は読み込むファイル単位で保存・復元されます。
- `use_module/1,2` と `ensure_loaded/1` はディレクティブ（読み込み元ファイル基準の相対パス）だけでなくゴール（作業ディレクトリ基準）としても呼び出せます。ゴール読み込みが失敗すると、診断メッセージを `user_error` に 1 回出力して失敗します。
- `reexport/1,2` は定義元モジュールを直接参照する形で再エクスポートするため、同一述語を複数経路でインポートしても衝突しません（ADR 0026）。
- 同時読み込みの入れ子は最大 64 段までで、循環読み込みやヒープ上限超過時は読み込み全体をロールバックします。

### モジュール操作述語（`system`）

| 述語 | モード | 概要 |
| --- | --- | --- |
| `strip_module/3` | `(?Term, ?Module, ?Plain)` | 先頭の `M:` 修飾を取り除く（修飾がなければ現在の文脈モジュール）。 |
| `context_module/1` | `(?M)` | 現在の文脈モジュールを `M` に単一化する。 |
| `module_property/2` | `(?M, ?Prop)` | `module/2` で作成したモジュールの `file(F)`・`exports(L)`・`exported_operators(L)` を列挙する。 |
| `import/1` | `(+M:PI)` | `M` がエクスポートしている単一の述語を現在の文脈モジュールへインポートする。 |

### 標準ライブラリ（`lib/`）

標準ライブラリは Prolog で記述され、`$MOSA_LIB` および実行ファイル隣の `lib/` から探索します（`mosac` 実行ファイルには静的同梱されます）。

| モジュール | 主な述語 |
| --- | --- |
| `library(lists)` | `append/3`, `member/2`, `memberchk/2`, `length/2`, `nth0/3`, `nth1/3`, `last/2`, `reverse/2`, `msort/2`, `sum_list/2`, `max_list/2`, `list_to_set/2` |
| `library(apply)` | `maplist/2..5`, `foldl/4..6`, `include/3`, `exclude/3` |
| `library(between)` | `between/3`, `succ/2`, `plus/3` |
| `library(format)` | `format/1,2,3`（`~w`, `~p`, `~q`, `~k`, `~W`, `~a`, `~d`, `~D`, `~r`, `~R`, `~f`, `~e`, `~E`, `~g`, `~G`, `~s`, `~c`, `~i`, `~n`, `~N`, `~t`, `~\|`, `~+`） |
| `library(strings)` | `atomic_list_concat/2,3`, `split_atom/4`, `upcase_atom/2` |
| `library(json)` | `json_atom/2`, `json_codes/2`, `json_read/2`, `json_write/2` |
| `library(svg)` | `svg_atom/2`, `svg_codes/2`, `svg_write/2`, `svg_file/2` |
| `library(html_canvas)` | `html_canvas_atom/2`, `html_canvas_codes/2`, `html_canvas_write/2`, `html_canvas_file/2` |
| `library(dcg)` | `expand_term/2` |
| `library(japanese)` | `ひらがな_カタカナ/2`, `全角_半角/2`, `読み幅/2` |
| `library(pairs)` | `pairs_keys_values/3`, `pairs_keys/2`, `pairs_values/2`, `group_pairs_by_key/2`, `transpose_pairs/2`, `map_list_to_pairs/3` |
| `library(assoc)` | AVL 木による 18 述語（`empty_assoc/1`, `list_to_assoc/2`, `get_assoc/3,5`, `put_assoc/4`, `del_assoc/4`, `map_assoc/2,3` など） |
| `library(ordsets)` | 順序付き集合の 20 述語（`is_ordset/1`, `list_to_ord_set/2`, `ord_union/2..4`, `ord_intersection/2..4`, `ord_subtract/3` など） |

## 6. アーキテクチャ

### 処理パイプライン

1. **字句解析**（`src/read/`）: UTF-8 入力を Unicode 文字表に基づいてトークン化。
2. **構文解析**（`src/read/`）: 深いネストに対応する反復型 Pratt パーサ（`read_term/3` オプション対応）。
3. **読み込み**（`src/machine/`）: ディレクティブ処理、条件付きコンパイル、モジュール解決、DCG 変換。
4. **節コンパイラ**（`src/machine/`）: 節を共通 IR へ変換し、第 1 引数インデックスを構築。
5. **実行**: `mosa` は IR を直接解釈実行し、`mosac` は同じ IR から C++20 コードを生成。

### ランタイム（`libmosa`）

| 要素 | 設計 |
| --- | --- |
| `Cell` | 64 ビットタグ付き整数（下位 3 ビットがタグ: `REF`, `ATOM`, `INT` 61 ビット即値, `STR`, `LIS`, `FLT`, `BIG`。61 ビット超の int64 はボックス化）。ADR 0001, 0002, 0025。 |
| ヒープと GC | 起動時に上限分の仮想アドレス空間を予約し必要に応じてコミット（既定上限 4 GiB、`--heap-max` / `MOSA_HEAP_MAX`）。バックトラック巻き戻しに加え、安全点で動作するスライド式マーク＆コンパクト GC を実装（ADR 0010, 0031, 0032）。 |
| トレイルと選択点 | 条件付きトレイル。選択点は継続・トレイル位置・ヒープ位置・節カーソル・カット障壁を保持（低頻度欄は `EntryAux` に分離、ADR 0032）。 |
| 実行モデル | 二項化＋明示的継続による非再帰トランポリンループ（ADR 0003, 0009, 0011, 0031, 0032）。 |
| 例外 | Prolog の `throw/1` は選択点スタックの `catch` フレームを巻き戻す。C++ 例外は致命的制限（`heap_limit`）のみに使用。 |
| ストリーム | ファイル（チャンク読み込み）・標準入出力・メモリストリームをタグ付き構造体で統一管理（ADR 0005）。 |

### コンパイラ（`mosac`）

- モジュールごとに連番の C++ ユニット（`u0.cpp`/`u0.hpp`, `u1.cpp`/`u1.hpp`, ...; ADR 0030）と `main.cpp`・`CMakeLists.txt` を生成します。事前ビルド済みの標準ライブラリはマングル済みモジュール名（`mosa_gen::mlists` 等）を使用します。
- 静的述語を C++ ステートマシン（`rt::NativeProc`）へ変換し、`dynamic` や `assert` された節は同一 `Machine` 上の IR 実行と共存します。
- サブコマンド: `build`（既定、`-O2` / `/MT` 静的リンク）、`run`、`emit`、`dist`（配布用アーカイブ生成、ADR 0023）、`toolchain`。
- コンパイラ探索順: `--cxx` → `MOSA_CXX` → `CXX` → OS 既定（`clang++`、`g++`、Windows は `vswhere` で MSVC を検出）。CMake がない場合はコンパイラを直接起動します。
- 条件付きコンパイルはビルド時に翻訳対象を選びつつ、実行ファイル起動時にも再評価して `mosa` と同じ結果を保証します（ADR 0027）。

### デバッガ（`mosa`）

- `mosa` コマンドの対話セッションでのみ `DebugConsole` を介して動作します（ADR 0028）。`mosac` 実行ファイル・`mosatest`・埋め込み `Machine` の出力には影響しません。
- 番兵と出口フレーム（`Pick::DebugBox`, `Ctrl::DebugExit`, `Pick::DebugRedo`）で `call`/`exit`/`redo`/`fail`/`exception` の 5 ポートを捕捉し、オフ時や leap 時のオーバーヘッドを最小限に抑えます。
- `abort`（`a`）は `StopKind::Abort` を発生させ、未実行の `setup_call_cleanup/3` 後始末を実行してからプロンプトへ戻ります。
- ポート表示は `write_term` の `max_depth(10)` を使用します。

### ソース構成

| ディレクトリ | 内容 |
| --- | --- |
| `include/mosa/` | 公開ヘッダ（生成コード用 `runtime.hpp`、埋め込み API `mosa.hpp`） |
| `src/core/` | `Cell`、ヒープ、GC、トレイル、アトム表、単一化 |
| `src/read/` | 字句解析器、反復リーダ、演算子表、Unicode テーブル |
| `src/write/` | `write_term/3`、`writeq`、浮動小数点フォーマット |
| `src/machine/` | トランポリン、選択点、`catch`/`throw`、IR、節コンパイラ、インデックス、デバッガ |
| `src/builtins/` | ISO 章別の組込述語実装 |
| `src/module/` | モジュール表、インポート解決、`meta_predicate` |
| `src/codegen/` | IR → C++20 コード生成器と `mosac` ドライバ |
| `src/mcp/` | MCP サーバ（`mosa-mcp`）、JSON-RPC 層、サンドボックス、証明木記録、推論ツール |
| `src/platform/` | OS 依存処理（コンソール、仮想メモリ、プロセス起動、パス処理） |
| `lib/` | Prolog 製標準ライブラリとメッセージカタログ（`messages_en.pl`, `messages_ja.pl`） |

## 7. 組込述語とエラー体系

### 実装段階と対象述語

| 段階 | 規格条項 | 主な述語 |
| --- | --- | --- |
| A | 7.8, 8.2–8.5, 8.15 | 単一化（`=/2`, `\=/2`, `unify_with_occurs_check/2`, `subsumes_term/2`）、型検査（`var/1`〜`callable/1`, `acyclic_term/1`, `is_list/1`）、項比較（`@</2`〜`compare/3`, `==/2`, `\==/2`）、項操作（`functor/3`, `arg/3`, `=../2`, `copy_term/2`, `term_variables/2`）、制御（`true`, `fail`, `!`, `,`, `;`, `->`, `*->`, `if/3`, `catch/3`, `throw/1`, `call/1..8`, `\+/1`, `once/1`, `repeat/0`, `halt/0,1`） |
| B | 8.6–8.7, 8.16, 9 | `is/2`、算術比較、すべての ISO/Cor.2 算術関数、アトム・数値変換（`atom_length/2`, `atom_concat/3`, `sub_atom/5`, `atom_chars/2`, `atom_codes/2`, `char_code/2`, `number_chars/2`, `number_codes/2`, `atom_number/2`） |
| C | 8.8–8.10 | データベース操作（`clause/2`, `current_predicate/1`, `asserta/1`, `assertz/1`, `retract/1`, `retractall/1`, `abolish/1`）、全解探索（`findall/3,4`, `bagof/3`, `setof/3`） |
| D | 8.11–8.14 | ストリーム制御（`open/3,4`, `close/1,2`, `stream_property/2` 等）、文字・バイト入出力、項入出力（`read_term/2,3`, `write_term/2,3`, `op/3`, `char_conversion/2` 等） |
| E | 7.4.2, 8.17 | フラグ（`set_prolog_flag/2`, `current_prolog_flag/2`）、ファイル読み込み（`consult/1`, `[File]`, `ensure_loaded/1`, `include/1`, `initialization/1`, `dynamic/1`, `discontiguous/1`, `multifile/1`） |
| F | 第 5 節 | モジュール関連（`module/2`, `use_module/1,2`, `reexport/1,2`, `current_module/1`, `module_property/2`, `predicate_property/2`, `meta_predicate/1`, `export/1`, `strip_module/3`, `context_module/1`, `import/1`） |
| G | ユーティリティ | `sort/2`, `keysort/2`, `sort/4`, `msort/2`, `forall/2`, `nb_setval/2`, `nb_getval/2`, `tab/1,2`, `term_to_atom/2`, `numbervars/3`, `setup_call_cleanup/3`, `garbage_collect/0`, `statistics/2`, `phrase/2,3`, および `library(*)` |
| H | デバッガ | `trace/0`, `notrace/0`, `debug/0`, `nodebug/0`, `spy/1`, `nospy/1`, `nospyall/0`, `leash/1`, `debugging/0`, および `write_term` の `max_depth/1` |

### エラー体系のルール

- すべてのエラーは `error(Formal, context(PI, Extra))` 形式で送出します（構文エラーの `Extra` は `syntax(stream(S, Line, LinePos, CharNo), Token)`、ADR 0007）。
- 引数チェックの順序は ISO 各述語定義（`8.x.y.3 Errors`）の順に厳密に従います。
- C++ 実装では `throw_error` および `make_*_error` 系ヘルパーのみを使用し、アトム名の文字列リテラル直書きを禁止します。
- 未捕捉例外や診断メッセージは `message_language`（既定値は `LANG` または Windows 表示言語）に従い `lib/messages_en.pl` / `lib/messages_ja.pl` から生成します。

## 8. テスト戦略

| 層 | 配置場所 | 実行方法 | 目的 |
| --- | --- | --- | --- |
| 1. C++ 単体テスト | `tests/cpp/` | `ctest` | ランタイム基本部品の検証（外部フレームワーク不要の `harness.hpp`） |
| 2. Prolog テスト | `tests/pl/` | `mosatest tests/pl/` | 章別の機能テスト（`test(Name, Goal, Expected)`）、`japanese.pl` を含む |
| 3. 準拠テストスイート | `tests/conformance/logtalk/` | `mosatest --suite tests/conformance` | 同梱の Logtalk スイート（Apache-2.0）。`docs/conformance.md` とバッジ JSON を生成（ISO 下限 90%、退行禁止） |
| 4. 差分テスト | `tests/pl/`, `tests/conformance/` | `mosatest --diff` | `mosa` と `mosac` 実行ファイルの出力をバイト単位で比較 |
| 5. マニュアル検証 | `docs/manual/` | `mosatest --manual docs/manual` | 英日マニュアル内の実行例をすべて実機検証 |

- CTest プリセットは並列実行とタイムアウトを設定済みです。CI では GC ストレステスト（`MOSA_GC_STRESS`）と Linux の ASan/UBSan ビルドも実行します。
- ベンチマーク（`bench/`）は [bench.ja.md](bench.ja.md) で記録し、CI で 20% 以上の性能低下を警告します。

## 9. 開発フェーズ

フェーズ 0〜14 はすべて完了しています（[STATUS.md](STATUS.md) を参照）。

| フェーズ | マイルストーン |
| --- | --- |
| 0 | プロジェクト骨組み、CMake プリセット、3 OS CI、テストハーネス |
| 1 | `Cell`、ヒープ、アトム表、単一化、Unicode テーブル、字句解析・リーダ・ライタ |
| 2 | 実行 IR、節コンパイラ、トランポリン、選択点、カット、`catch`/`throw`、REPL、`consult/1` |
| 3 | ISO 組込述語一式、ストリーム、フラグ、ディレクティブ、エラー体系（準拠率 90% 以上） |
| 4 | モジュールシステムと初期 `library(*)` 群 |
| 5 | 準拠率向上、全角記号モード、Windows UTF-8 コンソール、日本語メッセージ |
| 6 | `mosac` C++20 コンパイラ、同梱ランタイム、差分テスト（差分 0、`nrev` 3 倍以上高速化） |
| 7 | マーク＆コンパクト GC、反復処理化、英日マニュアル、`mosac dist`、配布パッケージ |
| 8 | 文法規則（`-->`, `phrase/2,3`） |
| 9 | `subsumes_term/2`、`acyclic_term/1`、反復フレームリーダ、`Name//Arity`、`expand_term/2` |
| 10 | 任意精度整数（`BIG` セル、上限なし算術、`bounded = false`） |
| 11 | ISO・ライブラリ準拠集計の拡充、`format/1,2,3` の書式指定拡充 |
| 12 | ゴール形式 `use_module`/`ensure_loaded`、`reexport/1,2`、モジュール操作述語 |
| 13 | 条件付きコンパイル（`if`/`elif`/`else`/`endif`）と `pairs`・`assoc`・`ordsets` ライブラリ |
| 14 | `mosa` 対話型デバッガと `write_term` の `max_depth/1` オプション |

**フェーズ横断の制約**: `Cell` 表現や IR の変更には承認済み ADR（`docs/adr/`）が必要です。準拠テストスイートの差異は必ず [iso-notes.ja.md](iso-notes.ja.md) に記録します。
