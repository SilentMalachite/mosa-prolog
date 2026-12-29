[English](iso-notes.md) | 日本語

# ISO 規格解釈メモ

この文書は [英語版](iso-notes.md) の日本語訳です。食い違うときは英語版に従います。

ISO/IEC 13211-1（および 13211-2/3）に対する現行の解釈決定と意図的な拡張を条項別にまとめています。撤回済みの古い決定は省き、現在有効な仕様と未確定事項だけを記載しています。

## 未確定の質問（いずれも既定 A を適用中）

1. **7.4.2 非呼び出し可能部分を含む `initialization/1` ゴール**（例: `(true, 1)`）: **A** — 実行前に `type_error(callable, Goal)` で拒否してロードをロールバックする / **B** — 実行してリーフで例外が出た時点で読み込み済みの節を残す。
2. **7.11.1.2 / 7.11.1.3 `bounded = false` 時の `max_integer` / `min_integer`**: **A** — 64 ビット符号付き整数の上下限を返すフラグを残す / **B** — 両フラグを削除して `domain_error(prolog_flag, ...)` にする。
3. **8.7 / 9.3.8 / 9.3.9 `double` 範囲外の多倍長整数と浮動小数点数の比較・`min/2`・`max/2`**: **A** — 浮動小数点数へ変換して `evaluation_error(float_overflow)` を送出する / **B** — オーバーフローさせずに厳密比較する。
4. **第 5 節 `length/2` の集計区分**: **A** — 非 ISO として扱いライブラリ列で集計する（`system` 配置は維持） / **B** — ISO コアとして ISO 列で集計する。
5. **第 7 節 カットで起動される `setup_call_cleanup/3` 後始末の束縛**: **A** — ADR 0016 を維持して束縛を残す（`lgt_setup_call_cleanup_3_26` は失敗のまま） / **B** — カット時に束縛を取り消す。

## 1. 字句・構文・Unicode（第 6 章・仕様第 4 節）

- **6.3.3 複合項名としての `[]`・`{}`**: 関数記法 `[](x)`・`{}(a)` を許容し、`writeq` / `write_canonical` でもクォートせずに出力します。
- **6.3.3 複合項名としての裸の `|`**: `|` が中置演算子であっても `|(a, b)` は構文エラーです（`'|'(a, b)`・`a | b`・`(|)` は有効）。裸の演算子アトムをオペランドにする表記（`- -` 等）は許容します。
- **6.4.2 記号トークン直後のピリオド**: トークン先頭の `.`（全角モード時は `。`）に空白・`%`・EOF が続く場合のみ節終端とします。`+.`・`#.`・`+。` は単一の記号アトムです。
- **6.4.4 文字コード定数**: `0'` 直後の文字やエスケープ列は単一引用文字です（3.144、6.4.2.1）。文字変換が有効でも `char_conversion/2` の対象外です。
- **6.4.5 浮動小数点リテラルと `NaN`・`Inf`**: 範囲外の浮動小数点リテラルは `syntax_error(float_overflow)`、アンダーフローは `0.0` にします。整数リテラルに上限はありません。`NaN` は `1.5NaN`、無限大は `1.0Inf` / `-1.0Inf` として出力し、リーダでそのまま読み戻せます（`float_overflow = error` 時も含む）。
- **第 4 節 コードポイントと `So` 文字**: 文字数は常に Unicode スカラー値で数えます（`atom_length('𠮷野家', 3)`）。非 ASCII の `So` カテゴリ文字は記号文字として扱い、`writeq` でもクォートしません。
- **第 4 節 `japanese_punctuation` フラグ**: ファイル単位のフラグ（既定 `false`）。`（）［］，、：` を半角相当に、トークン先頭の `。`＋空白/`%`/EOF を節終端として扱います。`「…」` 内は `'…'` と同じエスケープ規則です（`」」` で `」`、入れ子不可）。フラグ `true` 時の `writeq` は、これらを含む記号アトムや `。` で終わる記号アトムをクォートします。
- **第 4 節 `invalid_utf8` と不正 UTF-8 アトム**: 既定値は `error`（`replace` で U+FFFD に置換）。不正 UTF-8 列は Unicode の maximal subpart 単位で 1 文字進めた上で `representation_error(character)` を送出します（`peek_char` は進めず、`read/1` は項末まで飛ばします）。`argv` 等の外部由来で不正 UTF-8 バイトを含むアトムは、各バイト値を対応する Unicode スカラー値（`0xFF` → U+00FF）として出力します。
- **第 4 節 エンコーディングと BOM**: テキストストリームと `encoding` フラグは `'UTF-8'` を報告し、入力では `'UTF-8'`・`utf8`・`'utf-8'` を受理します。バイナリストリームは `encoding/1` と `bom/1` を持ちません。ファイルのテキストストリームは `open/4` と `stream_property/2` で `bom(true/false)` を持ちます（read は既定 `true` で先頭 3 バイトの UTF-8 BOM を飛ばして直後を位置 0 とし、`bom(false)` では消費せず `read/1` で不正文字エラーにします。write は既定 `false` で `true` 指定時のみ BOM を出力します。`append` と `binary` は BOM を読み書きしません）。標準・メモリストリームと `consult`・REPL・`-g` は先頭の U+FEFF のみスキップし、それ以外の位置では不正文字エラーにします。

## 2. 項・順序・循環項・実装制限（第 7.1〜7.3 節）

- **7.1 ネスト深さと実装制限**: リーダ・ライタ・ローダ・単一化・`findall`/`bagof`/`setof`・`mosac` は明示スタックを用い、1 MiB スタック下で深い項を処理できます。ファイル読み込みの同時入れ子は最大 64 段（超過時は `load_too_deep`）です。`mosac` のコード生成上限を超える節は IR 実行にフォールバックします。アトム表は GC 対象外です。
- **7.2.2 `-0.0` と `NaN` の項扱い**: `-0.0` と `0.0` は別の項（`-0.0 \== 0.0`、単一化失敗、`-0.0 @< 0.0`）ですが、算術比較では `-0.0 =:= 0.0` です。`NaN` は自身とも単一化しませんが、`==` と `compare/3` ではすべての `NaN` を等値とみなします。両引数が具体化されている `atom_number/2`、`number_chars/2`、`number_codes/2` では、NaN を出力時の綴り `1.5NaN` と照合します（CR-19、決定 A）。
- **7.3.3 循環ゴールと循環算術式**:
  - 実行時に構築された制御構造（`,`, `;`, `->`, `*->`, `catch/3`, `\+`, `once/1`, `call/1..8`, `M:G`, 同一引数の `if/3`, `phrase/2,3` 本体）の循環、循環 `M:` チェーン、循環 `^` チェーンは実行前に `resource_error(cyclic_term)` を送出します（リーフのみの循環は周期 32 まで検出）。データ引数のみが循環する呼び出し（`call(p(X))` 等）は通常実行します。
  - `asserta/1`・`assertz/1` は循環本体の戻り辺を新しい `call(_)` に切断して格納します。
  - 循環算術式は `catch/3` で捕捉可能な `resource_error(cyclic_term)` を送出します。
- **7.3.3 循環項の単一化と標準順序**: 単一化は再訪した複合項ペアで停止します。標準順序（`==`, `compare/3`, `@<`, ソート）は深さ優先左から右で展開木を比較し、比較中のペアを再訪したときのみ幅優先に切り替えて全順序を保証します（ADR 0029）。使用ヒープ語数を超える記憶表は `--heap-max` に計上します。

## 3. ディレクティブと読み込み（第 7.4〜7.5・7.7 節）

- **7.4 組込述語の再定義と非呼び出し可能本体**: 組込述語・制御構造・`(:-)/1,2` の節定義は `permission_error(modify, static_procedure, PI)` でロード全体をロールバックします。本体に非呼び出し可能部分がある節は `type_error(callable, Body)` です。
- **7.4.2 `discontiguous/1` と `multifile/1`**: ディレクティブ専用で、単一 PI・PI リスト・カンマ列を受理します。`discontiguous/1` は当該ファイル内のみ有効、`multifile/1` は後続ロードへ引き継がれ節を追加します。節のない宣言は `current_predicate/1`・`predicate_property/2` に現れず、呼び出すと `existence_error` ではなく失敗します（7.8.3）。
- **7.4.2 `initialization/1`**: ディレクティブ専用。読み込み完了・ファイル単位フラグ復元後にソース順で 1 回実行します。失敗は無視し、未捕捉例外はロード失敗・後続スキップとして読み込み済みの節を保持します（未確定質問 1 を参照）。
- **7.4.2 `include/1`・`ensure_loaded/1`・`[File]`**: `include/1` と `[File]` はディレクティブ専用、`ensure_loaded/1` はゴールでも呼べます。相対パスはディレクティブでは読み込み元ファイル基準、ゴールでは作業ディレクトリ基準です。通常ファイルでない拡張子なしパスには `.pl` を補完します。循環 `include`/`[File]` は `file_cycle`、同一正規パスの `ensure_loaded/1` は 1 回のみ読み込みます。
- **7.4.2 一般ディレクティブ（`:- G`）**: 出現位置で読み込み中モジュールにて 1 回実行します。失敗・例外はロード全体をロールバックし、`halt/0,1` は即座に終了します。
- **7.4.2 再 consult とゴール読み込み**: 再 consult 時に前回定義から消えた述語は削除します（`multifile` と `assert` 専用述語は保持）。直接の選択点の下で実行中の述語を置換または削除・空化する再ロードは `predicate_running` で失敗します。ゴール読み込み（`consult/1`, `use_module/1,2`, `ensure_loaded/1`）は引数エラーのみ例外送出し、その他の失敗は診断を `user_error` に 1 回出力して失敗します。
- **7.5.4 論理更新ビュー**: 実行中のスキャンは途中で `retract`/`retractall`/`abolish` されても呼び出し時点の全節を試行します（ADR 0008）。
- **7.7.7 `mosac` での未定義呼び出し**: 静的に未定義の述語呼び出しは警告（`:- dynamic/1` の案内付き）を出して翻訳を続行し、実行時に `mosa` と同じ挙動（`unknown` フラグ・`existence_error`）に従います。

## 4. 制御とフラグ（第 7.8・7.11 節）

- **7.8.9 変数を含む `catch/3` ゴール**: ゴール位置に変数や非呼び出し可能部分を含む `Goal`/`Recovery` はデータとして保持し、実行時に `call/1` で実行します（ADR 0014）。
- **第 3 節 `if/3`**: `system` 組込述語として、呼び出し元モジュールでローカルカット付きの `(C *-> T ; E)` を実行します（実行前に呼び出し可能性を検査）。
- **7.11 フラグ**:
  - `iso`（`true`）、`dialect`（`mosa`）、`version`（`Major*10000 + Minor*100 + Patch`）、`version_data`（`mosa(M,m,P,[])`）は読み取り専用です。
  - `unknown` は `error` と `fail` のみ受理します（`warning` 不可）。
  - `float_overflow`・`float_zero_div`・`float_undefined` は `error` のみ受理します。
  - `char_conversion` の既定は `off`、`debug` は既定 `off` で `debug/0`・`nodebug/0` と連動、`message_language` は `ja` または `en`（`LANG` または OS ロケールから決定）です。

## 5. 組込述語（第 8.2〜8.10・8.15〜8.17 節）

- **8.2.2 `unify_with_occurs_check/2`**: 単一化後に今回束縛した変数を検査し、既存の循環項への束縛であっても循環していれば束縛を戻して失敗します。
- **8.2.4 `subsumes_term/2`**: 既存の循環項を含む入力には通常の単一化を用います。
- **8.3.9 `callable/1`**: Cor.2 に従いエラーを送出せず、`callable(3)` や `callable(X)` は失敗します。
- **8 `is_list/1`（非 ISO）**: リストの背骨のみ検査し、要素が循環項でも背骨が `[]` で終われば成功します。
- **8.4.3 `sort/2`**: `keysort/2` とともに `system` の組込述語として実装しています。
- **8.8 `clause/2`・`current_predicate/1`**: 静的・動的を問わず全ユーザー述語を `clause/2` で参照できます（事実の本体は `true`、`false/0` は `fail` に畳み込み）。組込述語は `permission_error(access, private_procedure, PI)`。`current_predicate/1` はユーザー述語のみを定義順で列挙します。
- **8.9.1 変数本体の `asserta/1`・`assertz/1`**: 7.6.2 に従い変数本体 `X` を `call(X)` として格納します。
- **8.10 `findall/4`（非 ISO）**: 差分リスト版。収集前に `Tail` がリストまたは部分リストかを検査します（不正時は `type_error(list, Tail)`）。
- **8.15.4 `call/2..8`（Cor.2、持ち主の決定 B）**: ヒープに展開後ゴールを組む前に `max_arity`（1024）を検査し、超過時は `representation_error(max_arity)` を送出します。モジュール修飾付きの `M:G` では、実行時の `(:)/2` が `M` を検証するより先に、`call/N` が `M:` の層を外した内側の対象の具体化・呼び出し可能性・`max_arity` を検査します。
- **8.16 `atom_number/2`（非 ISO）**: 双方向変換。解析前に両引数の型を検査し、アトム→数値は `number_chars/2` と共通パーサ（`syntax_error(Key)`）、数値→アトムはクォートなし `write_term` を用います。
- **8.17.4 `halt/1`**: 32 ビット符号付き `int` の範囲外は `representation_error(max_integer)` / `representation_error(min_integer)` を送出します。

## 6. ストリーム・入出力・演算子・書式（第 7.10・8.11〜8.14 節）

- **8.11 ストリームとメモリストリーム**: ハンドル形式は `'$stream'(N)`。標準ストリームは `user_input`（`eof_action(reset)`）、`user_output`（`append`）、`user_error`（`append`）で、すべて `reposition(false)` です。`open_string/2` と `with_output_to/2` でメモリストリームを提供し、`with_output_to/2` は最初の解のみ取得して終了時に出力先を復元・内部ストリームを閉じます。
- **8.11 ファイル読み込みと `eof_action(reset)`**: 入力ファイルは `--heap-max` 予算内でチャンク読み込みします（`consult` と `append` は通常ファイル限定）。`eof_action(reset)` は `user_input` では OS から再読み込み、通常ファイルでは先頭へ巻き戻します（7.10.2.11 からの差異）。
- **8.11 エラーと `close/1,2`**: `current_input/1`・`current_output/1`・`stream_property/2` の非ストリーム／エイリアス引数は `domain_error(stream_or_alias, S)`、閉じたハンドルに対する `current_input/output` は `domain_error(stream, S)` です。`open/3,4` と `open_string/2` の具体化済みストリーム引数は `uninstantiation_error(Stream)`（Cor.2）。標準ストリームの `close/1,2` は出力ならフラッシュして閉じずに成功します。`reposition(false)` では `stream_property/2` に `position/1` を出しません。
- **8.12 改行**: 全環境で LF（`U+000A`）に統一しています。Windows の各コマンドと生成実行ファイルは起動時に標準入出力をバイナリモードへ設定し、LF と `0x1A` を POSIX と同様に扱います。
- **7.10.5・8.14 書き出しと `print/1,2`**: 未束縛変数は書き出し呼び出しごとに `_G1`, `_G2`, ... と出力します。重複したオプション（`open/4` を含む）は全要素を検査した上で後の指定を優先します。`print/1,2` は非変数に対して `user` から可視な `portray/1` を呼び、成功時は出力を採用して束縛を戻し、失敗時は `write/1` 相当で複合項の引数を再帰的に `print` します。
- **8.14.3〜8.14.6 `op/3`・`current_op/3`・`char_conversion/2`**: `op/3` の変更はバックトラック・例外・`findall/3` でも戻りません（ロード失敗時のロールバックのみ別）。`|` の優先度 0 は許可し、中置 1〜1000 および前後置の `|`・`,`・`[]`・`{}` は `permission_error` です。`current_op/3` と `current_char_conversion/2` は呼び出し時にスナップショットを取ります。`char_conversion/2` はクォート・コメント外で 1 段階のみ変換します。

## 7. 算術（第 8.7・9 章）

- **7.9.1 エラー優先順**: 引数評価より先に主ファンクタの評価可能性を判定します（`X is foo(bar)` → `type_error(evaluable, foo/1)`）。
- **9.1.4・9.1.6 丸めと `sign/1`**: `sign(NaN)` は `NaN` を返します。`floor/1`・`ceiling/1`・`round/1`・`truncate/1`・`float_integer_part/1`・`float_fractional_part/1` は整数に対して `type_error(float, N)` を送出します。`round/1` は `.5` を正の無限大方向へ丸めます（`round(-2.5) = -2`）。非 ISO の `integer/1` は整数も受理し、0 から離れる方向へ四捨五入します（`integer(-2.5) = -3`）。
- **9.3.1・9.3.10 べき乗**: `0`・`0.0`・`-0.0` の負乗は `evaluation_error(undefined)` です。`0`, `1`, `-1` 以外の整数底に対する負整数指数は `type_error(float, Base)` です。
- **9.3.8・9.3.9 `min/2`・`max/2`**: 整数と浮動小数点数の混在時は浮動小数点数へ変換します。`-0.0` は `0.0`・`0` より小さい扱いです（`double` 範囲外の多倍長整数は未確定質問 3 を参照）。

## 8. モジュールと DCG（13211-2・13211-3・仕様第 5 節）

- **オートロードなし**: 標準ライブラリは明示的な `use_module` でのみ利用できます。
- **モジュール演算子**: `system` に `op(1150, fx, meta_predicate)`、`op(700, xfx, as)`、`op(600, xfy, :)` を定義しています。エクスポート演算子は `use_module/1`・`except(...)`・`reexport/1` で伝播します（明示 PI リストでは伝播しません）。各モジュールは公開演算子を最終実効状態の正規形（`exported_operators/1` の要素と、残余の分類消去・明示マスク解除のみ。途中の消去履歴は保持しません）として保持し、`use_module`・`reexport` 時は削除・消去効果を適用した後に有効な正定義を適用します。`library(...)` 読み込み時は `user` 演算子表ではなく ISO コア演算子表を用います。モジュール内の `op(P, Spec, Name)`（`P > 0`）は同分類の `user`・ISO コア演算子を動的シャドウしつつ定義時点で基底にある同分類演算子を自動マスクし、`op(0, Spec, Name)` は指定した `Spec` のみを削除・隠蔽します（そのため後発の異指定子 `user:op/3` は局所シャドウの解除後に見えます）。
- **モジュールエラー**: `:- module(user, ...)` と `:- module(system, ...)` は `permission_error(create, module, Name)`、非モジュールファイルの `use_module` は `permission_error(load, source_sink, File)`、未エクスポート述語のインポートは `existence_error(procedure, M:N/A)`、異なる定義元の同名衝突は `permission_error(import_into, procedure, DefM:N/A)` です（`reexport` による同一述語の複数経路インポートは衝突しません）。
- **節操作と `predicate_property/2`**: 未知モジュールは `existence_error(module, M)`（モジュール作成は `module/2` のみ）。`M:G` はカット透過。`meta_predicate` の `^` は先頭 `^` 連鎖の内側ゴールを修飾します。`predicate_property/2` は `defined`, `built_in`, `static`/`dynamic`, `exported`, `imported_from(M)`, `multifile`, `meta_predicate(Head)`, `number_of_clauses(N)` を報告します。`@/2`・`add_import_module/3`・`delete_import_module/2` は未実装です。
- **DCG（13211-3）**: ADR 0024 に基づき実装しています（`Head --> Body` を読み込み時変換、`phrase/2,3` は `system`、`expand_term/2` は `library(dcg)`）。

## 9. 拡張機能・ライブラリ・デバッガ

- **段階 G ユーティリティ（`system`）**: `forall/2`、`tab/1,2`、`term_to_atom/2`、`nb_setval/2`、`nb_getval/2`（毎回コピーを返す）、`sort/4`（整数キーのみ）、`numbervars/3`（不正 `End` は `type_error(integer, End)`）、`setup_call_cleanup/3`（`halt`・ヒープ上限時は後始末なし。未確定質問 5 を参照）。
- **ライブラリの細部**: `succ/2` は負整数で `domain_error(not_less_than_zero, N)`、`atomic_list_concat/3` は分割モードの空区切り `''` で `domain_error(non_empty_atom, '')`、`del_min_assoc/4`・`del_max_assoc/4` は空 assoc で失敗します。`memberchk/2` は `library(lists)` に配置しています。
- **`format/2,3`**: Logtalk スイートを優先し、未規定部分は SWI-Prolog に従います（`~r` の既定基数は 8、2〜36 外は `domain_error(radix, N)`）。桁揃え（`~t~|`, `~+`）は呼び出し先頭を 0 として東アジア文字幅（`W`/`F` = 2）で計算し、改行で 0 に戻します。
- **条件付きコンパイル**: SWI-Prolog 4.3.1.2 に準拠します。ただし条件の例外送出はロード失敗・ロールバックとし、スキップ区間内の構文エラーは `.` まで無視します。対応する `if` のない `elif`/`else`/`endif` 等の構造エラーはスキップ区間内を含め常にロード失敗とします。
- **デバッガ**: デバッガ述語 9 つと `'$once'/1`・`'$not'/1` は `system` の組込述語です。`write_term/2,3` に `max_depth(N)` を追加しています（リストの i 番目要素は深さ `d+i-1`、深い循環では `_` より `...` を優先、`quoted(true)` かつ深さ指定ありでは `'...'` をクォート）。ロードのロールバック時はデバッガの on/off・モード・`leash/1` を復元します（存続モジュール上のスパイポイントは維持）。

## 10. 準拠テストスイートと残る不合格項目

同梱の Logtalk 準拠テストスイート（`tests/conformance/logtalk/`、Apache-2.0）を無改変で使用しています。残る不合格項目の内訳は次の 4 分類です。

- **Logtalk オブジェクト構文（`::/2`）と `os::` 条件**: プレーン Prolog ランナーの制限（ISO 列 5 件、`format` 4 件、`lgt_open_4_31`）。
- **スコープ外述語**: `ignore/1`（`lgt_catch_3_13`）。
- **文書化済みの解釈差**: 節のない `multifile/1` に対する `predicate_property/2`（3 件）、`reposition(false)` での `position/1`（`sics_set_stream_position_2_06`）。
- **未確定質問 5（既定 A）**: `lgt_setup_call_cleanup_3_26`。
