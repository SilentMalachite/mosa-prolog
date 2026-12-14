[English](review-2026-12-14-round2.md) | 日本語

# リポジトリ全体のコードレビュー 第2回（2026-12-14）

`main` の `d8b3ef06`（`mosa 0.5.5` に [前回レビュー](review-2026-12-14.ja.md) の R01〜R14 を反映した状態）を対象に、リポジトリ全体のコードと規約への適合状況を調べた。[open-items.md](open-items.md)、[iso-notes.md](iso-notes.ja.md)、および過去レビューの判断待ち項目を除き、修正すべき点を25件（P1が4件、P2が19件、P3が2件）記録する。

P1の4件（標準入力の読み取り停止、ヒープ上限到達後の REPL 停止、`mosatest` の異常終了2件）から先に修正し、続けて `mosa` と `mosac` の結果が食い違う CR-05〜CR-08 に進むのがよい。CR-19、CR-21、CR-25 の3件は仕様や運用の選択を含むため、着手前に方針 A・B を決める必要がある。

[AGENTS.md](../AGENTS.ja.md) のコード規約については、手書きファイル800行以下、C++ 関数60行以下、生の `new`/`delete` や `reinterpret_cast`・マクロ・C配列の禁止、`src/platform/` 外での OS 分岐禁止、エラー送出ヘルパの統一がいずれも守られていた。64ビット `Cell` 表現、Mark-and-Compact GC、`BigInt` の正規形維持、ADR 0031 の引数レジスタと自己末尾ループ、[messages_en.pl](../lib/messages_en.pl) と [messages_ja.pl](../lib/messages_ja.pl) 全170キーの一致にも問題は見つからなかった。

| ID | 重要度 | 領域 | 問題 | 修正すべき点 |
| --- | :---: | --- | --- | --- |
| CR-01 | P1 | Lexer / Reader | 引用内の字句エラーで閉じ引用符が残る | エラー記録後も閉じ引用符か改行まで引用内として読み進める |
| CR-02 | P1 | Heap / GC | `nb_setval/2` が `Heap::state()` を見ず REPL が停止し続ける | `held_past_limit` に `state()` を足し、`drop_run` 等で水位を戻す |
| CR-03 | P1 | `mosatest` | 期待項の照合が巡回項と深い項で `SIGSEGV` になる | `same_shape`・`subsumes`・`fold_minus` 等を反復走査にし巡回を記録する |
| CR-04 | P1 | `mosatest` | `suite.cpp` 等でヒープ上限例外が捕捉されず `SIGABRT` になる | ファイル・テスト実行境界と `main` で `is_heap_exhaustion()` を捕捉する |
| CR-05 | P2 | `mosac` | 頭部の初出変数スロット上書きで変数の標準順序が逆転する | 確保済みスロットは直接代入せず `rt::unify` で単一化する |
| CR-06 | P2 | `mosac` | 組み込みの別名取り込み等を再公開すると未定義エラーになる | `export_warnings` でモジュールの取り込みと組み込み別名を解決する |
| CR-07 | P2 | `mosac` | `$MOSA_LIB` 内のシンボリックリンクが単体実行で読み込めない | 要求されたライブラリ名も同梱表に登録し、`library/` 外への相対脱出を防ぐ |
| CR-08 | P2 | `mosac` | `CMakeFiles.pl`（`cmakefiles.pl`）のビルドが衝突して失敗する | 生成 `CMakeLists.txt` の実行ファイル出力先ディレクトリを分離する |
| CR-09 | P2 | Reader | 括弧文字に `op/3` を定義すると引用なし括弧まで演算子になる | `TokenKind::Solo` を演算子検索から外し、引用された名前だけを検索する |
| CR-10 | P2 | Lexer | 文字コード `0'c` の本体とエスケープに文字変換がかかる | `scan_char_code` でも `FlagScope raw(raw_, true)` を有効にする |
| CR-11 | P2 | Reader | 高優先度の前置 `;` 追加で `\+ ; b.` が構文エラーになる | `can_start` に被演算子の優先度上限を渡して前置演算子を判定する |
| CR-12 | P2 | Loader / VM | `with_output_to/2` と `once/1` の中で再 consult が拒否される | `take_over` の非選択点スキップ対象に `Pick::Capture` と `Pick::Once` を足す |
| CR-13 | P2 | Modules / DB | `as (:-)` の取り込みが成功し、別名経由の `assertz` が型エラーになる | `add_import` と `run_assert` で `neck_static` を組み込みと同様に扱う |
| CR-14 | P2 | Modules | 再公開した組み込みに `exported` が付かず、複数取り込みで衝突する | `predicate_property/2` で公開表を確認し、`Export::from` を `system` にする |
| CR-15 | P2 | Debugger | ポート非対象の別名に箱が作られ、失敗ロードで `SpyKey::via` が残る | 別名解決後の名前で箱と `+` を判定し、`reject_load` で `respell_spies` を呼ぶ |
| CR-16 | P2 | REPL / I/O | `read/1` 直後の `peek_char/1` で終止符後の改行が応答に消費される | 先読みで戻した行末の追跡を `user_input` と連動させ、消費時の位置も進める |
| CR-17 | P2 | CLI (`-g`) | `-g` が先頭1項しか見ず、空文字列や終止符後の誤りを見逃す | 1項目の成立と2回目の `next()` が `eof` であることを検査する |
| CR-18 | P2 | Loader | `consult`・`use_module`・`library(...)` が NUL を含む名前を受け付ける | パス解決の共通関数と `find_library_file` で `'\0'` を拒否する |
| CR-19 | P2 | Built-ins | `atom_number/2` 等の `1.5NaN` で出力具体化の有無により成否が変わる | 方針 A（両方成功）または B（両方失敗）を選び、3述語の挙動をそろえる |
| CR-20 | P2 | `lib/*.pl` | `lists`・`apply`・`ordsets`・`strings` が出力引数と途中で単一化する | 出力リストを完成させてから単一化し、`ord_selectchk/3` の部分リストを扱う |
| CR-21 | P2 | `mosatest` | 全角記号や文字変換で偽陰性・二重変換が起き、`--roundtrip` が0件で通る | `query_exported` 化とフラグ初期化を入れ、`--roundtrip` の仕様 A/B を決める |
| CR-22 | P2 | Platform | Windows の版取得に `vcvarsall` 環境が渡らず、ログ出力がリンクを追う | `capture` に `env` を渡して終了値を見、ログ作成に再解析点フラグを付ける |
| CR-23 | P2 | Build / CI | CMake の `VERBATIM` と CI の `agreement.md` 検査が欠けている | カスタムコマンドに `VERBATIM` を付け、CI と `bench_compare.sh` をそろえる |
| CR-24 | P3 | C++ API | `Machine::halt(code)` 直後の `Machine::next()` が停止しない | `Machine::next()` の先頭でも `halt_pending` を確認する |
| CR-25 | P3 | Docs | `qiita-optimization.md` 等に対訳がなく、差分件数が7,420のまま残る | 方針 A（単独言語の例外に追記）または B（対訳追加）を選び、件数を更新する |

---

## P1 — ハング、異常終了、REPL のロックアウト

### CR-01　引用トークン内の字句エラーで閉じ引用符が消費されず、`user_input` の `read/1` がハングし後続の項も消える

`src/read/lexer_literal.cpp:388–423` の `Lexer::quoted_body` は、`'`、`"`、`「` で始まる引用の途中で不正な UTF-8 バイト（`InvalidUtf8`）、不正なエスケープ（`\z` などの `BadEscape`）、または生のタブや改行（`IllegalCharacter`）に出会うと、その位置で `raw_` を抜けて失敗を返す。直後に `src/read/reader.cpp:310–329` の `Reader::absorb_full_stop` が引用の外として残りを読むため、元のトークンの閉じ引用符が新しい開き引用符として読まれる。

この結果、本来の終止符 `.` と後ろに続く別の項が未終了の引用の中に取り込まれる。

```sh
./build/mosa -g "open_string('X = ''a\\\\zb''. ok.', S), catch(read(S, _), E, true), read(S, Next), writeq(Next), nl" -t halt
```

2回目の `read(S, Next)` は `ok` になるはずだが、`end_of_file` が返る。生のタブを含む引用でも同じ結果になり、`:- if(fail).` の読み飛ばし中に置いた場合は `:- endif.` まで呑み込まれる。

さらに開いたパイプや端末の `user_input` で `read/1,2` を呼ぶと、`src/builtins/read_pred.cpp:462–505` の `intake_term` で `. \n` が呑み込まれて `consumed == slice.size()` になり、`deliver` に戻れず入力待ちで止まり続ける。`invalid_utf8` を `replace` にして本来 `X = 'a\uFFFD'` と読めるはずの入力 `X = 'a\xff'. \n` をパイプから流しても、パイプが閉じるまで応答が返らない。

`quoted_body` で字句エラーを記録したあとも、生の改行または対応する閉じ引用符（`''` の連続を考慮）まで引用の中として読み進めてから失敗を返す必要がある。

### CR-02　`check_held_swap` が `Heap::state()` を数えず、`nb_setval/2` の値上書きと REPL の恒久停止を起こす

安全点の `stop_past_limit`（`src/machine/gc.cpp:226–230`）は `heap.size() + heap.held() + heap.state() > limit` で `ResourceLimit` を送出する。一方、`nb_setval/2` の `check_held_swap` と `hold_answer_words` が呼ぶ `held_past_limit`（`src/machine/gc.cpp:261–277`）は `heap.size() + held > limit` だけを調べ、`heap.state()` を加えていない。

あわせて、`src/machine/state_count.cpp:76–83` の `give_back` はベクタ容量が `kKeptItems`（64）以下のとき常に `false` を返し、`src/machine/engine.cpp:460–479` の `drop_run` も `counted_vectors` を戻さない。一度でも選択点や制御枠を使うと、最大約2,880語が `Heap::state()` に残り続ける。

この2つが重なり `size + new_held <= limit < size + new_held + state` になると、`nb_setval/2` が値を書き換えた直後の安全点で `heap_limit` が投げられる。上限で止まったのに古い値が上書きされるうえ、`drop_run` のあとも `held + state > limit` が解消されない。

```sh
python3 -c '
lit20 = "[" + ",".join(f"X{j}" for j in range(20)) + "]"
lines = ["assertz(p(0)).", "assertz((p(N) :- N > 0, (M is N - 1, p(M) ; true))).", "once(p(55))."] \
  + [f"length(L, 1000), nb_setval(k{i}, L)." for i in range(1, 8)] \
  + [f"nb_setval(s{i}, {lit20})." for i in range(1, 14)] \
  + ["write(alive_check), nl.", "X = 1.", "nb_setval(k1, a).", "halt."]
print("\n".join(lines))
' | LANG=C MOSA_TRANSCRIPT=1 ./build/mosa --heap-max 1
```

`nb_setval(s13, ...)` が上限で止まったあと、`write(alive_check), nl.`、`X = 1.`、値を小さく戻すための `nb_setval(k1, a).` まで全てステップ0で上限停止になり、プロセスを再起動するまで回復しない。また容量が64を超える場合も `capacity() / 4 > size()` になるまで `counted_vectors` が下がらないため、`--heap-max 16` で選択点52,000個を `!` で切ったあとに実生存量約8.5 MiBの問い合わせを動かすと上限停止になる。

`held_past_limit` に `machine.heap.state()` を加えるとともに、`drop_run` と縮小時に `counted_vectors` を実際の要素数に合わせて下げる必要がある。

### CR-03　`lgt_same_shape`・`lgt_subsumes` の巡回項と `fold_minus` 等の深い項で `mosatest` が `SIGSEGV` になる

`src/machine/lgt_shape.cpp:39–61` の `same_shape` と `134–169` の `subsumes` は訪問済みの組を持たず、C++ の関数呼び出しで再帰する。期待項に同じ変数が2回現れ、投げられた巡回項がそこに対応すると停止しない。

```prolog
test(cyc, (X = f(X), throw(g(X, X))), ball(g(Y, Y))).
```

この1行を置いたファイルを `./build/mosatest` に渡すと、`same_shape(heap, X, X)` が無限再帰して `SIGSEGV`（終了コード -11）で落ちる。`mosatest --suite` の `true(X == Y)` や `subsumes/2`（`src/machine/lgt_check.cpp:61, 84`）でも巡回項どうしの比較で同じ経路を通る。

また R14 で `make_exam` の変数収集は反復走査に直されたが、`src/machine/suite.cpp:168–217` の `fold_minus` と `binding_pairs`、および `lgt_subsumes` は再帰のままである。20万段の `f(f(...(1)...))` を `ball(...)` に入れた `test/3` でも `fold_minus` で `SIGSEGV` になった。いずれも明示的なスタックによる反復走査に改め、`same_shape` と `subsumes` には訪問済みの組を記録する必要がある。

### CR-04　`mosatest <file|dir>` と `--roundtrip` でヒープ上限例外が捕捉されず `SIGABRT` で途中終了する

`iso_suite.cpp` や `diff.cpp` と違い、`src/machine/suite.cpp:316–372`（`run_one`, `run_suite`）、`src/main_mosatest.cpp:48–94`、`src/read/roundtrip.cpp:182–196`、`src/machine/manual_check.cpp:555–583` には `ResourceLimit`（`is_heap_exhaustion()`）を受ける `try / catch` がない。

ディレクトリ内に `a.pl`（`test(boom, (_X is 1 << 40000000000), true).`）と `b.pl`（`test(after, fail, true).`）を置いて `./build/mosatest` を実行すると、`a.pl` の多倍長整数の事前見積もりが投げた `ResourceLimit` で `SIGABRT`（終了コード -6）になり、`b.pl` が実行されない。各試験・ファイルの境界と `main_mosatest.cpp` で `is_heap_exhaustion()` を捕捉し、失敗を記録して次の試験へ進むようにする。

---

## P2 — `mosa` と `mosac` の不一致、単体ビルド失敗

### CR-05　頭部単一化の初出変数スロット上書きで、変数の標準順序が `mosa` と `mosac` で逆転する

節コンパイラ（`src/machine/compile.cpp:582–593`）は本体から頭部の順に変数スロット番号を振り、`mosa`（`enter_clause`）も `mosac`（`emit_slot_cells`）もスロット番号の昇順でヒープ上に未束縛セルを確保する。ところが `src/codegen/emit_head.cpp:163–175` の `match_var` は、深さ1以上で初出のスロット（`state.allocated == true`）に対し、`rt::unify` を呼ばず `v<slot> = <expr>;` で事前確保したセルを捨てている。

```prolog
:- initialization(main, main).
p(f(Y, X), f(Z, _)) :- compare(O, Z, X), write(O), nl.
main :- p(A, A).
```

第1引数の単一化で呼び手の未束縛変数 `A` が `f(Y, X)` に束縛されたあと、第2引数に同じ `A` が来ると、取り出される `Y` のセルは `Z` の事前確保セルより新しいヒープ番地を持つ。`mosa` は単一化規則どおり古い `Z` を残して `<` を出力するが、`mosac run` は `Z` を捨てて `Y` を使うため `>` を出力する。`state.allocated` が真のスロットでは直接代入せず `rt::unify(machine, v<slot>, <expr>)` を使う必要がある。

### CR-06　組み込み述語の別名取り込み（R08）や他モジュール述語を再公開するモジュールを `mosac` が拒否する

`src/codegen/check.cpp:133–137` の呼び出し検査は `resolve_pred` を使うが、同じファイルの `169–172` にある `export_warnings` は `find_pred`、`declared_only`、`is_builtin_procedure` しか見ない。

`mid.pl` に `:- module(mid, [len/2]).` と `:- use_module(library(lists), [length/2 as len]).` を書き、`app.pl` から `mid:len([a, b], N)` を呼ぶと、`./build/mosa app.pl` は `2` を出力して終了コード0になるが、`./build/mosac run app.pl` は `mid.pl:1:1: exported procedure mid:len/2 is not defined` で失敗する。`export_warnings` でも自モジュール内の取り込み表と組み込み別名を解決して判定する必要がある。

### CR-07　`$MOSA_LIB` 内のシンボリックリンクが単体実行ファイルで読み込めず、外部指しリンクで `library/` から外れる

R04 のライブラリ側に2つの抜けがある。

1つ目はゴール形式の `use_module(library(alias))` である。`$MOSA_LIB` 内の `alias.pl` が `helper.pl` へのシンボリックリンクのとき、`src/machine/load_note.cpp:41, 49–54` は実体の正規化パス `helper.pl` だけを記録し、ゴール読み込みには親ファイル（`opening`）がないため `embed_link` も出ない。結果として `bundle_library("helper", ...)` だけが出力される。`main :- use_module(library(alias)), value(X), write(X), nl.` を `MOSA_LIB` 付きで `mosac build` し、単体で起動すると `existence_error(source_sink, library(alias))` で終了コード1になる（`mosa` では `ok` が出る）。

2つ目は `$MOSA_LIB` の外（`../real/helper.pl` など）を指すシンボリックリンクである。`src/codegen/project.cpp:124–137` が `lexically_relative` の先頭の `..` を弾かずに `"library" / relative` を作るため、埋め込みキーが `"library/../real/helper.pl"`（正規化すると `"real/helper.pl"`）になり、プログラム側の同名パスとの重複エラーや `src/machine/native_library.cpp:126–136` の `locate_bundled_plain` の失敗を招く。要求されたライブラリ名と実体の対応を同梱表に残し、埋め込みキーも `library/<名前>.pl` の下に収める必要がある。

### CR-08　`CMakeFiles.pl`（macOS・Windows では `cmakefiles.pl` も）の `mosac` ビルドが衝突して失敗する

R11 でキャッシュ完成品は `<work>/bin/` に移されたが、`src/codegen/project_main.cpp:168` と `src/codegen/build.cpp:196–211` が使う CMake ビルド木では、中間実行ファイルの出力先が `<work>/build/<target>` のままになっている。`src/codegen/project.cpp:293–307` の `target_name` は `CMakeFiles` を避けないため、`cmakefiles.pl`（Linux などの大文字小文字を区別する環境では `CMakeFiles.pl`）を `./build/mosac run` に渡すと、`<work>/build/CMakeFiles` ディレクトリと出力先がぶつかり `mosac_internal_error` で失敗する。生成する `CMakeLists.txt` で `RUNTIME_OUTPUT_DIRECTORY` を別ディレクトリに分けるか、CMake のターゲット名を固定すると解消する。

---

## P2 — 字句・構文解析、VM、モジュール、デバッガ、CLI

### CR-09　括弧文字に演算子を定義すると引用なし括弧まで演算子として扱われ、通常構文と往復変換が壊れる

ISO/IEC 13211-1 の 6.4.2 と 6.5.3 では、引用なしで演算子（name token）になれる単独文字は `;` と `!`（および中置の `|`）に限られ、引用なしの `(`, `)`, `[`, `]`, `{`, `}`（`TokenKind::Solo`）は括弧トークンである。しかし `src/read/reader.cpp:291–294` の `Reader::follow` と `167–173` の `Reader::can_start` は `TokenKind::Solo` の括弧にも演算子表を引く。

```sh
./build/mosa -g "op(500, xf, ')'), open_string('f(a).', S), read(S, T)" -t halt
./build/mosa -g "op(500, xfx, '('), open_string('1 ( 2.', S), read(S, T), writeq(T), nl" -t halt
```

1行目は通常の複合項 `f(a).` が `syntax_error(unexpected_token)` になり、`writeq(')'((a,b)))` が出す `(a,b)')'` も読み戻せない（`']'` や `'}'` でも `[a,b].` や `{a}.` が壊れる）。2行目は括弧の閉じていない `1 ( 2.` が `1'('2` として受理される。`TokenKind::Solo` は常に括弧として扱い、引用された `TokenKind::Name` だけを演算子検索に渡す必要がある。

### CR-10　文字コードリテラル `0'c` の本体文字とエスケープ列に `char_conversion` が適用される

ISO 6.1.2(b) と 6.4.4 により、`0'` に続く文字とエスケープ列は単一引用符の中と同じく `char_conversion` の対象外である。`quoted_body` は `FlagScope raw(raw_, true)` で文字変換を止めているが、`src/read/lexer_literal.cpp:207–235` の `Lexer::scan_char_code` は `fullwidth_` を `false` にするだけで `raw_` を `true` にしていない。

そのため `set_prolog_flag(char_conversion, on)` のもとで `char_conversion(a, b)` を置くと、`'a'` は `a` のままなのに `0'a` が `98` に変わる。`char_conversion(n, x)` を置くと `0'\n.` の `n` が `x` に変換されて16進エスケープと解釈され、`syntax_error(bad_escape)` になる。`scan_char_code` でも `FlagScope raw(raw_, true)` を設定する。

### CR-11　`;` 等に外側より優先度数が高い前置演算子を足すと `\+ ; b.` が構文エラーになる

`\+; b.` は既定で前置演算子 `\+`（優先度900、`fy`）を裸のアトムとした `';'(\+, b)` に読まれる。ここに `op(1000, fx, ';')` を追加すると、`\+` の被演算子には優先度900以下しか入れないため前置の `;`（1000）は始まれないにもかかわらず、`src/read/reader.cpp:167–173` の `Reader::can_start`（`241–243` の `parse_name` から呼ばれる）が上限を `1200` 固定にして `find_prefix(";", 1200)` を真と判定する。結果として `\+` が前置枠になり、続く `;` がアトムに還元された直後の `b` で `syntax_error(unexpected_token)` が起きる。`can_start` にはその位置で許される優先度上限を渡す必要がある。

### CR-12　`with_output_to/2`（R03 の退行）と `once/1` の中で、開いた選択点がない再 consult が拒否される

`src/machine/load_clauses.cpp:34–42` の `take_over` は、選択点が残っている状態での述語の置き換えを断るために `machine.stack` を走査し、`Cleanup`、`Catch`、`CallCleanup`、`DebugBox`、`DebugRedo` だけを読み飛ばす。R03 で継続実行に変わった `with_output_to/2` が積む `Pick::Capture` と、`once/1` が積む `Pick::Once` は代替解を持たない枠だが、この除外に入っていない。

```sh
./build/mosa -g "consult('tests/pl/modules/goal_plain.pl'), with_output_to(atom(S), consult('tests/pl/modules/goal_plain.pl'))" -t halt
```

`catch/3` や `setup_call_cleanup/3` の中では成功する同じ再 consult が、`with_output_to/2` と `once/1` の中では「実行中の述語は置き換えられない」となって失敗する。`take_over` で `Pick::Capture` と `Pick::Once` も除外する。

### CR-13　`(:-)/1,2` の `as` 別名取り込みが成功し、別名経由の `assertz/1` が誤った `type_error` を出す

`add_import`（`src/module/import.cpp:124–126`）は、`as` の別名が組み込みを隠さないか調べる際に `is_builtin_procedure` だけを見て `neck_static`（`(:-)/1,2`）を見ていない。そのため `use_module(library(lists), [reverse/2 as (:-)])` が成功し、`':-'([1,2], X)` で `[2,1]` が返る。

また、`:- module(m_neck, [(:-)/2]).` から `use_module('m_neck.pl', [(:-)/2 as neck2])` で取り込んだあとに事実 `assertz(neck2(1, 2))` を呼ぶと、`src/builtins/database.cpp:280` の `named_head` が先に項を `1 :- 2`（規則）へ書き換えて `compile_asserted` に渡す。そのため `300` 行目の `permission_error(modify, static_procedure, (:-)/2)` に届く前に頭部の `1` が弾かれ、`type_error(callable, neck2(1, 2))` が出る。取り込み検査と節更新の両方で `neck_static` を組み込みと同じ順序で扱う必要がある。

### CR-14　再公開した組み込み述語に `predicate_property/2` の `exported` が付かず、複数モジュールからの取り込みが衝突する

`src/builtins/module_prop.cpp:127–139` の `run_predicate_property` は、対象が組み込み述語のとき `exported_by` を調べない。そのため `module_property(lists, exports(Ex))` には `length/2` が入っているのに、`predicate_property(lists:length(_,_), exported)` が失敗する（`lists:append(_,_,_)` は成功する）。

さらに `src/module/qualify.cpp:76–82` の `add_keys` が、公開リストにある組み込み述語の定義元 `Export::from` を `system` ではなくそのモジュール名にするため、`length/2` を公開する別モジュールと `library(lists)` の両方を取り込むと、`src/module/import.cpp:132–137` で定義元不一致と判定されて `permission_error(import_into, procedure, ...)` が起きる。組み込み分岐での `exported` 付与と、`Export::from` の `system` への統一が必要である。

### CR-15　ポートを持たない組み込みの別名に `DebugBox` が作られ、ロード失敗の巻き戻しで `SpyKey::via` が残る

1点目として、`src/machine/debug_box.cpp:185–211` の `debug_wants_box` は別名解決前の `goal.name` だけで `unboxed` を判定する。モジュールから `[(!)/0 as my_cut, call/1 as my_call]` を取り込んで `trace` で動かすと、箱を作らないはずの述語に `DebugBox` が作られる。選択点の下で `my_cut` を呼ぶと自分の `DebugBox` ごと `trim_stack` で切られて `Exit` ポートが出ず、`my_call(true)` のポートで `+` を打つと `src/builtins/debugger_pred.cpp:470–478` の `spy_command` に `debug_has_ports` 検査がないため `% Spy point on call/1` が登録される。

2点目として、定義前の `m_spy:my_p/1` にスパイポイントを置いたあと、`[gp_a/1 as my_p]` を取り込む `m_spy.pl` を読み込むと `SpyKey::via` が `gp_a` に更新されて `debug`（leap）で止まる。続けて取り込み先を `[gp_b/1 as my_p]` に変えて末尾に `:- fail.` を置いた `m_spy.pl` を再 consult すると、`src/machine/load.cpp:47–58` の `reject_load` が `machine.modules` を戻したあとに `respell_spies(machine)` を呼ばないため、`SpyKey::via` が `gp_b` のまま残り、以後の `m_spy:run(Y)` がスパイポイントで止まらなくなる。

### CR-16　`read/1` 直後の `peek_char/1` で、終止符直後の改行がプロンプトへの応答として誤消費される

`read/1` が `foo.\n` を読んだ際、終止符確認のために先読みした `\n` は `src/builtins/read_pred.cpp:414–420` の `give_back` でコンソールの `returned` に戻され、通常は `src/machine/session.cpp:67–75` の `Cursor::answer` が `standard_input_drop_returned_line()` で捨てる。しかし同じ問い合わせで続けて `peek_char(C)` を呼ぶと、その `\n` が `returned` から `user_input`（`streams.front().bytes`）へ移るため `standard_input_drop_returned_line()` が空振りし、R09 で入った `Cursor::line`（`38–47` 行）がその `\n` を `;` プロンプトへの Enter 入力として消費する。

```sh
printf 'foo.\n;\nhalt.\n' | LANG=C MOSA_TRANSCRIPT=1 ./build/mosa -g 'read(T), peek_char(C), (X = 1 ; X = 2)'
```

2行目の `;` が読まれる前に `X = 1.` で打ち切られ、残った `;` が次のプロンプトに `?- ;` として読まれる。あわせて `Cursor::line` は `input.cursor` だけを進めて `line`・`line_pos`・`char_no` を更新していないため、ストリーム位置もずれる。終止符確認で戻した行末の扱いと位置更新を `user_input` のバッファとそろえる必要がある。

### CR-17　`-g` が先頭の1項しか読まず、空文字列を `false.` にし、終止符後の構文エラーや第2ゴールを黙殺する

`src/machine/session.cpp:289–317` の `command_goal` と `src/machine/query.cpp:51–61` の `start_query` は `reader.next()` を1回だけ呼ぶ。

- `./build/mosa -g "" -t halt`（空白や `%` コメントのみも同じ）では、`outcome.eof == true` かつ `outcome.failure == nullopt` のまま `command_goal` を通過し、`start_query` で構文エラー（終了コード2）ではなく `false.`（終了コード1）になる。
- `./build/mosa -g "true. )))" -t halt` や `./build/mosa -g "true. throw(boom)" -t halt` では、最初の `.` より後ろが読まれず `true.`（終了コード0）で終わる。

1項目の `outcome.term` が得られたあと、同じ `Reader` で次の `next()` が `eof` かつエラーなしであることを確かめ、検査で使ったヒープも切り詰めて戻す必要がある。

---

## P2 — 組み込み述語、標準ライブラリ、テスト基盤、OS・ビルド

### CR-18　ファイルロード系述語・指令と `library(...)` に埋め込み NUL（`\0`）検査がない

R01 で `open/3,4`（`src/builtins/streams.cpp:443`）には `'\0'` 検査が入ったが、`src/machine/consult.cpp:152–193`、`src/machine/load_use.cpp:128–154`、`src/module/library_path.cpp:15–22` には入っていない。

```sh
./build/mosa -g "atom_codes(Z,[0]), atom_concat('lib/lists.pl',Z,A), atom_concat(A,'.nope',F), consult(F), append([1],[2],R), write(R), nl" -t halt
```

OS 側で `\0` の手前まで切り詰められるため、存在しないはずの名前で `lib/lists.pl` が開かれて `[1,2]` が出る（`use_module(library(Bad))` でも同じ）。ソースパス解決の共通関数と `find_library_file` で NUL を含む名前を拒否する。

### CR-19　`atom_number/2`・`number_chars/2`・`number_codes/2` で `1.5NaN` の出力具体化により成否が反転する

`1.5NaN` は字句として読み書きできる一方、`NaN` どうしの `do_unify` は失敗する（[iso-notes.ja.md](iso-notes.ja.md) 7.2.2）。`src/builtins/atoms_number.cpp:224–234, 265–302` では、出力側が未束縛または変数を含むリストのとき綴りを束縛して成功するが、両側が具体化されていると数値セルどうしの `do_unify` を呼んで失敗する。

```sh
./build/mosa -g "(atom_number(A, 1.5NaN), A = '1.5NaN' -> W1=yes ; W1=no), (atom_number('1.5NaN', 1.5NaN) -> W2=yes ; W2=no), write(W1-W2), nl" -t halt
```

`atom_number/2` と `number_chars/2`（`['1','.','5','N','a',C], C='N'` 対 `['1','.','5','N','a','N']`）の両方で `yes-no` になる。

- 選択肢 A: 両引数が具体化されていても綴りが `1.5NaN` として一致すれば成功させる。
- 選択肢 B: `NaN` の単一化規則に合わせ、数値に `NaN` が渡された場合は未束縛側への変換も失敗（またはエラー）にそろえる。

### CR-20　標準ライブラリ（`lists`・`apply`・`ordsets`・`strings`）が出力引数を途中で単一化する

次の3種類の不整合が再現した。

1. `lib/lists.pl:106–116`（`list_to_set/2`）、`lib/apply.pl:121–139`（`include/3`, `exclude/3`）、`lib/ordsets.pl:62–226`（`ord_union/3,4` ほか集合演算全般）が、要素ごとに呼び出し元の出力引数と単一化してから残りを処理する。そのため `list_to_set([X,a], S), S = [a]` は失敗するのに `list_to_set([Y,a], [a])` は `Y = a` で成功する（`include(var, [X,X], [a])` や `ord_union([X,f(X)], [f(z)], [z,f(z)])` も同様に反転する）。
2. `lib/ordsets.pl:90–105` の `ord_selectchk/3` は `var(Set)` だけで逆モードに分岐するため、部分リストに対して `ord_selectchk(b, S, [a,c]), S = [a|T]` は `T = [b,c]` で成功するのに、`S = [a|T], ord_selectchk(b, S, [a,c])` は失敗し、`ord_selectchk(b, [a|T], R)` は停止しない。
3. `lib/strings.pl:42, 79, 119–122` の `chars_atoms/2` が出力リストの要素を直接 `atom_chars/2` に渡すため、`atomic_list_concat([1,Y], ',', '1,2')` や `split_atom('a,b', ',', '', [1,2])` が単一化失敗ではなく `error(type_error(atom, 1), context(atom_chars/2, _))` を投げる。

結果リストを新しい変数で組み立ててから最後に出力引数と単一化し、`ord_selectchk/3` では部分リストの末尾変数を扱えるようにする。

### CR-21　`mosatest` と `--diff` が全角記号モード・文字変換で誤判定し、`--roundtrip` が0件で成功する

1. `src/machine/suite.cpp:61–79, 270` と `src/machine/diff.cpp:65–70, 108–111` の `canonical_options()` は `options.fullwidth = false` のまま書き出すため、`'（'` などが引用なしの `atom(（)` になる。前の試験がゴール内で `set_prolog_flag(japanese_punctuation, true)` を実行すると、続く `test(t2, atom('（'), fail).` は `query_written` の構文エラーが `StopKind::Failure` に変わるため、本来不合格の試験が終了コード0で通過する。またファイル先頭に `:- set_prolog_flag(japanese_punctuation, true).` がある試験は `mosatest` 単体では通るが、`--diff` ではファイル末尾に足した節が構文エラーになる。
2. `src/machine/diff.cpp:103–112` は、読み取り時に1回文字変換された `exam.canonical` をフラグを戻さずファイル末尾に追記する。ファイル内で `char_conversion(p, q)` と `char_conversion(q, r)` を有効にしていると、追記節に2回目の変換がかかって両側とも未定義の `r/1` の存在エラーになり、対象の `q/1` を一度も動かさずに一致（0件の差）と判定する。また `head_text`（`40–43` 行）が名前付き変数をすべて頭部の引数に並べるため、名前付き変数が1,024個あるゴールでアリティが1,025になり `max_arity` で落ちる。
3. `src/read/roundtrip.cpp:44–72, 182–196` は `% case: ` 行が現れるまで入力を無視し、1件もなくても0を返す。`./build/mosatest --roundtrip tests/pl/japanese.pl` は1項も検査せず無出力・終了コード0で終わる。

`suite.cpp` は `query_exported` に切り替え、`diff.cpp` は追記節の直前に `char_conversion` と `japanese_punctuation` を既定へ戻す指令を置き、変数が多い場合はリスト1引数に束ねる。`--roundtrip` については次のどちらかを選ぶ必要がある。

- 選択肢 A: [マニュアル第14章](manual/ja/14-reference.md) の説明どおり、`% case:` がない通常の `.pl` ファイルでも全項を往復検査し、0項なら非0で終える。
- 選択肢 B: `% case:` 形式の専用検査に限定して0件時は非0終了にし、マニュアル第14章の記述を専用形式の説明に改める。

### CR-22　Windows のツールチェーン検出で `vcvarsall` 環境が渡らず、プロセスログ出力が再解析点を追う

コード確認で見つかった Windows 固有の2点である。

1. `src/platform/toolchain.cpp:450–470` の `find_toolchain` は、開発者プロンプト外で `msvc_environment()` から `vcvarsall.bat` 適用後の環境 `env` を受け取るが、直後の `probe_version(found->cxx)` と `cmake --version` が呼ぶ `capture`（`259–276` 行）に `env` を渡していない。また `probe_version`（`298` 行）の MSVC 経路では `!exited_abnormally(captured->code)` を確かめていない。
2. `src/platform/process.cpp:134–139` の `inheritable` は、`create_private_file`（`212–213` 行）と違って `FILE_FLAG_OPEN_REPARSE_POINT` を付けずに `CREATE_ALWAYS` でログファイルを開く。`create_private_file` を通らない呼び出し（`diff_tool.cpp:70` の `emit.log` や `manual_check.cpp:360` の `output.txt`）でシンボリックリンク先を上書きし得る。

### CR-23　`CMakeLists.txt` の `VERBATIM` 欠落、CI の `docs/agreement.md` 差分検査漏れ、`bench_compare.sh` の検出順ずれ

1. `CMakeLists.txt:51–54`（`mosa_lib_dir`）と `258–265`（`mosa_pl_units`）のカスタムコマンドにパス引用符と `VERBATIM` がないため、括弧や空白を含むパスで Ninja のシェル実行が失敗する。
2. `.github/workflows/ci.yml:51` の `Check badges` が `docs/agreement.json` だけを `git diff --exit-code` で検査しており、同時に生成される `docs/agreement.md` のずれを見逃す。
3. `tools/bench_compare.sh:47–57` の `detect_compiler` は `clang++ g++ c++` の順で探して環境欄に書くが、`mosac build` は Linux の既定順（`toolchain.cpp:92` の `g++` → `clang++`）でコンパイルするため、両方入った Linux 環境で表示と実際のコンパイラが食い違う。`mosac toolchain` の出力から取るようにそろえる。

---

## P3 — 埋め込み C++ API、文書規約

### CR-24　`Machine::halt(code)` の直後に `Machine::next()` を呼ぶと `halt_pending` が無視される

`src/machine/engine.cpp:452–456` の公開 API `Machine::halt(int code)` は `halt_pending = true` を立てる。`src/machine/query.cpp:65–69` の `open_query` は先頭でこれを見て `StopKind::Halt` を返すが、`132–141` の `Machine::next()` は `halt_now` と `abort_now` しか見ない。選択点を残した問い合わせの途中で埋め込み側が `halt(code)` に続けて `next()` を呼ぶと停止しないため、`next()` の先頭でも `halt_pending` を処理する。

### CR-25　`docs/qiita-optimization.md` 等に対訳がなく、古い差分テスト件数（7,420件）が残っている

[AGENTS.md](../AGENTS.ja.md) のコード記述規則は、単独言語を許す例外（`STATUS.md`、`open-items.md`、生成ファイル、`unicode-version.md`）以外の文書に英語正本（`*.md`）と日本語訳（`*.ja.md`）の対を求めている。現在 `docs/qiita-optimization.md`（および初期資料の `docs/ISO Prolog 処理系（C++20変換）— Claude Code Grok Build 向け指示書.md`）は日本語単独の `.md` として置かれており、`qiita-optimization.md:13` の差分テスト件数も R01〜R14 修正前の「7,420件」のまま残っている（現在は7,435件）。

- 選択肢 A: 記事と初期指示書を単独言語の例外として `AGENTS.md`（および `AGENTS.ja.md`）に明記し、記事内の件数または対象リビジョン表記を整える。
- 選択肢 B: 規約どおり英語正本 `.md` と日本語 `.ja.md` の組にする。

---

## 検証範囲と方法

- 全追跡ファイルを対象に、行数・関数長・禁止構文・組み込み述語ヘッダ・対訳ペアの自動検査スクリプトを実行した。そのうえで、コア・GC・多倍長整数、字句・構文解析と出力、VM・モジュール・デバッガ・CLI、組み込み述語と標準ライブラリ、`mosac` コード生成、`mosatest`・OS・ビルド・文書の6領域に分けてコードを精査した。
- CR-01〜CR-21 と CR-25 の22件は、macOS 上の既存の Release ビルド（`./build/mosa`、`./build/mosac`、`./build/mosatest`）と一時ディレクトリを使って実際に再現を確認した。CR-22（Windows 固有経路）、CR-23（CMake・CI・Linux 環境差）、CR-24（C++ 埋め込み API の `halt` → `next` 呼び出し順）の3件はコード上で経路を確認した。
- Linux・Windows 実機でのビルド、フルスイートに対する `MOSA_GC_STRESS=1` と ASan/UBSan の通し実行は今回のレビュー中には行っていない。また `docs/review-2026-11-20.md` と `docs/review-2026-11-23.md` に記録済みの未決項目（`m:p --> [a]` が `(:)/4` を定義する問題など）は重複を避けるため本稿から除いた。
