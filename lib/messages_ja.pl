% 日本語の文面（ADR 0007）。message(Key, Format) の Format は format/2 の書式原子。
% 何も公開しない。C++ は messages_ja:message/2 と修飾して引くので、user の名前は増えない。
:- module(messages_ja, []).
:- use_module(library(format)).

message(goal_raised, '警告: ゴールは例外を送出しました: ~q').
message(heap_limit, '警告: ヒープの上限を超えました').
message(heap_limit_size, 'ヒープが上限（~w MiB）に達したので、問い合わせを止めました').
message(heap_reserve, 'ヒープ ~w MiB 分の番地空間を予約できませんでした。--heap-max か MOSA_HEAP_MAX で上限を小さくしてください').
message(heap_max_env_ignored, '警告: MOSA_HEAP_MAX=~w は MiB の整数ではないので無視しました（既定は ~w MiB）').
message(gc_trace, '% GC ~w 回目: ~w KiB → ~w KiB（容量 ~w KiB、~w ms）').
message(help_japanese_variables, '日本語の名前の変数は _太郎 のように下線で始める。下線の無い 太郎 は原子である。').

% 構文エラー（ADR 0007）。理由の鍵は syntax_error(Key) の Key と同じ。
message(syntax_error, '構文エラー: 行 ~d 列 ~d: ~w ~q').
message(syntax_error_at_end, '構文エラー: 行 ~d 列 ~d: 入力の終わりで~w').
message(invalid_utf8, '不正な UTF-8').
message(illegal_character, '使えない文字').
message(unterminated_quoted, '引用が閉じていない').
message(unterminated_comment, 'コメントが閉じていない').
message(bad_escape, '不正なエスケープ').
message(float_overflow, '浮動小数点数が範囲を超えている').
message(unexpected_token, '予期しないトークン').
message(max_arity, '引数が多すぎる').
message(incomplete_term, '項が閉じていません').

% 読み込みと使い方の診断（ADR 0007、Task 12b）。
message(usage, 'mosa: 使い方: mosa [ファイル...] [-g ゴール]... [-t halt] [--heap-max MiB] [-- 引数...]').
message(mosa_mcp_usage, 'mosa-mcp: 使い方: mosa-mcp [--heap-max MiB] [--max-steps N] [--allow-dir ディレクトリ]... [--version] [--help]').
message(mosatest_usage, 'mosatest: 使い方: mosatest --roundtrip <ファイル>~nmosatest --suite <ディレクトリ> [--report <ファイル>]~nmosatest --bench <ファイル> [--count <N>] [--work <ディレクトリ>] [--cmake <パス>] [--report <ファイル>]~nmosatest --diff <ディレクトリ> [--report <ファイル>] [--work <ディレクトリ>] [--cmake <パス>] [--config <名前>]~nmosatest --manual <ディレクトリ> [--mosa <パス>] [--work <ディレクトリ>] [--all-tables]~n--report を省けるのは、リポジトリ直下で tests/conformance（--diff では tests/pl も）を渡したときだけです').
message(mosac_dist_readme, '~w~n~nこのプログラムは Mosa Prolog ~w で作りました。動かすには、このフォルダーで端末を開いて ~w と打ちます。~n~nMosa Prolog の実行時ライブラリを含みます。そのライセンスは Apache License, Version 2.0 です（LICENSE と NOTICE を見てください）。').
message(mosac_dist_name_clash, 'mosac: 実行ファイル ~w は、dist が隣に置くファイル ~w と同じ名前になります~n原文のファイルの名前を変えてください').
message(mosac_usage, 'mosac: 使い方: mosac build <ファイル> [-o <ファイル>] [--interactive] [--debug] [--verbose] [--clean] [--cxx <コンパイラ>] [--runtime-source]~nmosac run <ファイル> [--debug] [--verbose] [--keep] [--clean] [--cxx <コンパイラ>] [--runtime-source] [-- <引数>...]~nmosac dist <ファイル> [-o <ディレクトリ>] [--interactive] [--debug] [--verbose] [--clean] [--cxx <コンパイラ>] [--runtime-source]~nmosac emit <ファイル> -o <ディレクトリ>~nmosac emit --library <lib/名前.pl> -o <ディレクトリ>~nmosac emit --units <ディレクトリ> -o <ディレクトリ>~nmosac toolchain [--cxx <コンパイラ>]').
message(mosac_cannot_write, 'mosac: 書き出せません: ~w').
message(mosac_cannot_read, 'mosac: 読めません: ~w').
message(mosac_output_is_source, 'mosac: 出力 ~w は原文のファイルそのもので、ビルドすると原文を上書きします~n-o で別の出力名を与えてください').
message(mosac_output_not_executable, 'mosac: 出力 ~w は実行ファイルではない既存のファイルなので上書きしません~n-o で別の出力名を与えてください').
message(mosac_emit_refused, 'mosac: 出力先 ~w は mosac が出したファイルではないか記号リンクなので上書きしません~n-o で空のディレクトリか別の出力先を与えてください').
message(mosac_stem_dot, 'mosac: 原文 ~w の語幹 ~w は出力のファイルの名前になりません~n原文のファイルの名前を変えてください').
message(mosac_undefined_call, '警告: ~w を呼んでいるが、どこにも定義が無い（assertz/1 で実行時に作るなら :- dynamic(~w). と宣言する）').
message(mosac_export_undefined, '~w を export したが定義が無い').

% mosac toolchain（SPEC 第6節、計画 Task 8）。見つからないときの導入手順は OS ごとに 1 つ。
message(toolchain_compiler, 'コンパイラ: ~w').
message(toolchain_version, '版: ~w').
message(toolchain_cmake, 'CMake: ~w').
message(toolchain_cmake_missing, 'CMake: 見つかりません（mosac がコンパイラを直接呼びます）').
message(toolchain_runtime, '実行時ライブラリ: ~w').
message(toolchain_msvc_env, '環境: vcvarsall.bat から ~w 個の変数').
message(toolchain_not_found, 'mosac: C++20 のコンパイラが見つかりません').
message(toolchain_named_not_found, 'mosac: コンパイラ ~w（~w で指定）が見つからないか、起動できません').
message(toolchain_hint_macos, 'Xcode Command Line Tools を入れてください: xcode-select --install').
message(toolchain_hint_linux, 'C++ のコンパイラを入れてください: sudo apt update && sudo apt install g++').
message(toolchain_msvc_needs_prompt, 'mosac: cl が Visual Studio の環境無し（INCLUDE が未設定）で動きます。mosac が vcvarsall.bat を呼ぶのはコンパイラを名指ししないときだけです~nVisual Studio の開発者用コマンドプロンプトを開くか、--cxx（と MOSA_CXX、CXX）を外して mosac に vcvarsall.bat を呼ばせてください').
message(toolchain_hint_windows, 'Build Tools for Visual Studio 2022 を「C++ によるデスクトップ開発」のワークロード付きで入れてください: https://aka.ms/vs/17/release/vs_BuildTools.exe').

% mosac build と run（SPEC 第6節、計画 Task 9）。環境の問題は直し方まで書き、生成コードの誤りは内部エラーとして出す。
message(mosac_internal_error, '内部エラー: 生成コードがコンパイルできません。~w を添えて報告してください').
message(mosac_disk_full, 'mosac: ディスクの空きが足りず ~w に書けません~n空きを作ってからもう一度動かしてください。.mosac-cache の古い中間物は mosac build --clean で消せます').
message(mosac_no_permission, 'mosac: ~w に書く権限がありません~n書き込めるディレクトリで動かすか、-o で書き込める場所を指してください').
message(mosac_runtime_missing, 'mosac: 実行時ライブラリが見つかりません: ~w~nmosac toolchain で場所を確かめてください').
message(mosac_runtime_unreadable, 'mosac: 実行時ライブラリの部品を読めません: ~w').
message(mosac_cannot_start, 'mosac: 起動できません: ~w').
message(mosac_verbose_run, 'mosac: 実行: ~w').
message(mosac_cache_hit, 'mosac: キャッシュを使います: ~w').
message(mosac_kept, 'mosac: 一時ディレクトリを残しました: ~w').
message(mosac_cmake_configure_failed, 'mosac: CMake の構成に失敗しました（ログ: ~w）~nCMake とコンパイラを確かめるか、MOSA_NO_CMAKE=1 を設定して mosac にコンパイラを直接呼ばせてください').
message(mosac_cache_symlink, 'mosac: ~w が記号リンクなので使いません~n消してからもう一度動かしてください').

% 同梱の実行時ライブラリと翻訳済みの lib/*.pl（SPEC 第6節、計画 Task 10）。
message(mosac_library_not_module, 'mosac: ~w は module/2 で始まっていないので、ライブラリの単位にできません').
message(mosac_catalog_missing, 'mosac: 文面の表 messages_ja と messages_en が読めません（~w）~nmosac の隣の lib/ か、環境変数 MOSA_LIB の場所を確かめてください').
message(mosac_runtime_abi_missing, 'mosac: このコンパイラ用の実行時ライブラリがありません: ~w~nmosac と同じコンパイラを使うか、mosac build --runtime-source で同梱の源から作ってください（結果は .mosac-cache に残ります）').
message(mosac_unit_missing, 'mosac: 翻訳済みのライブラリ ~w が見つかりません~nmosac toolchain で実行時ライブラリの場所を確かめてください').
message(mosac_runtime_source_missing, 'mosac: 同梱の実行時ライブラリの源が見つかりません: ~w').
message(mosac_runtime_source_needs_cmake, 'mosac: --runtime-source には CMake 3.25 以上が要ります（mosac toolchain で確かめてください）').
message(mosac_runtime_source_needs_generator, 'mosac: Windows で ~w を使って --runtime-source をビルドするには Ninja（ninja.exe）か対応する make ツールが PATH かコンパイラの隣に要ります').
message(mosac_runtime_building, 'mosac: 実行時ライブラリを同梱の源から作ります: ~w').
message(mosac_runtime_build_failed, 'mosac: 実行時ライブラリを源から作れませんでした（ログ: ~w）~nコンパイラと CMake を確かめてください').
message(mosac_runtime_cached, 'mosac: 源から作った実行時ライブラリを使い回します: ~w').
message(mosac_verbose_units, 'mosac: 結ぶ翻訳済みライブラリ: ~w').
message(mosac_verbose_source_only, 'mosac: 原文だけを同梱するライブラリ（mosac の隣の lib/ と違う版なので IR のまま動く）: ~w').
message(mosac_duplicate_key, 'mosac: ~w と ~w は同じ名前 ~w で埋め込まれます。実行ファイルの中で区別できないので、どちらかのファイル名を変えてください').

message(cannot_open_file, '~w: ファイルを開けません').
message(file_cycle, '~w: ファイルが循環しています').
message(load_too_deep, '読み込みの入れ子が深すぎます（~w 段まで）').
message(clauses_apart, '述語 ~w の節が離れている').
message(predicate_running, '実行中の述語は置き換えられない').
message(directive_unsupported, 'この指示には対応していません: ~w').
message(directive_failed, 'この指示のゴールは失敗した: ~w').
message(cond_unmatched, '対応する if が無い: ~w').
message(cond_after_else, 'else の後ろには置けない: ~w').
message(cond_unclosed, 'endif で閉じていない if がある').
message(not_predicate_indicator, '述語指示子ではありません').
message(static_to_dynamic, '静的な述語は動的にできない').
message(op_bad_priority, '優先度が範囲外です').
message(op_bad_specifier, '演算子の指定子が不正です').
message(op_modify_comma, 'コンマの演算子は変更できません').
message(op_create_empty, '空リストや空の中括弧は演算子にできません').
message(op_infix_and_postfix, '中置と後置は同時に宣言できません').
message(op_create_bar, 'この縦棒は演算子にできません').
message(op_name_not_atom, '演算子名がアトムではありません').
message(op_failed, '演算子を宣言できません').

% mosatest --bench（計画 Task 6）。時間はミリ秒、比はインタプリタの時間を翻訳の時間で割った値。
message(bench_header, '~w: bench(~w)、~w 回の中央値').
message(bench_interpreter, 'インタプリタ: ~w ms').
message(bench_translated, '翻訳: ~w ms').
message(bench_ratio, '比: ~w').
message(bench_cannot_start, 'mosatest: ~w を起こせません').
message(bench_not_found, 'mosatest: ~w が見つかりません').
message(bench_run_failed, 'mosatest: ~w が終了コード ~w で終わりました').
message(bench_step_failed, 'mosatest: ~w が終了コード ~w で失敗しました（出力は ~w）').
message(bench_cannot_write, 'mosatest: ~w に書けません').
message(report_same_name, 'mosatest: 報告書 ~w は隣に書く ~w と同じファイルになります。--report には別の拡張子を渡してください').
message(report_refused, 'mosatest: ~w はこの報告が出したファイルではないか記号リンクなので上書きしません').
message(conformance_regressed, 'mosatest: 準拠の合格率が下がりました: ~w -> ~w').
message(badge_unreadable, 'mosatest: 前のバッジ ~w の合格率が読めません。直すか消してから流してください').
message(library_conformance_regressed, 'mosatest: ライブラリ欄の合格率が下がりました: ~w -> ~w').
message(diff_usage, '使い方: ~w <ディレクトリ> [--report <ファイル>]').
message(diff_no_files, 'mosatest: ~w に試験のファイルがありません').
message(suite_no_tests, 'mosatest: ~w に試験がありません').
message(suite_halted, '読み込みが halt(~w) で止まりました').
message(diff_not_emitted, '~w: この実行ファイルには翻訳が入っていません').
message(diff_cannot_read, '~w: 組み立てられません: ~w').
message(diff_module_file, 'モジュール ~w のファイルなので、足した試験のゴールが user に入りません').
message(diff_source_changed, '~w: mosac emit --units のあとで原文が変わりました').
message(diff_mismatch, '~w ~w: 出力が違います').
message(diff_interpreter, '  インタプリタ: ~w').
message(diff_translated, '  翻訳:         ~w').
message(diff_file, '~w: 比較 ~w 件、一致 ~w 件、翻訳したゴール ~w 件、付けた述語 ~w/~w').
message(diff_not_attached, '~w: 翻訳した述語のうち付いたのは ~w/~w 個（指紋の不一致）').
message(diff_no_self, 'mosatest: 自分の場所が分かりません').
message(diff_total, '一致 ~w/~w、翻訳した述語 ~w/~w（~w%）、違い ~w 件').
message(mosac_units_skipped, 'mosac: ~w は翻訳しません: ~w').

% mosatest --manual（リリース 0.1.0 Task 4）。印の規則は tests/manual/README.md。
message(manual_unmarked, '直前の行に check:、skip:、file: の印が無いコードブロックです').
message(manual_marker_alone, '印の次の行がコードブロックではありません').
message(manual_marker_bad, '印の形が違います: ~w').
message(manual_marker_unclosed, '複数行の check: の印を閉じる --> の行がありません').
message(manual_override_arrow, '複数行の check: の入力の行に --> があります。GitHub はそこで印の注釈を閉じ、後ろを文として映すので、その入力は file: のブロックに書きます: ~w').
message(manual_marker_in_comment, '複数行の注釈を閉じる行に印があります。GitHub はその印を注釈の中に隠すので、注釈はその前の行で閉じます: ~w').
message(manual_fence_unclosed, 'コードブロックが閉じていません').
message(manual_fence_unsupported, '囲いの行が 0 桁目にありません（字下げ、ブロック引用の中、箇条書きの印と同じ行、タブの後ろ）。コードブロックは箇条書きと引用の外で、0 桁目で開いて 0 桁目で閉じます').
message(manual_file_name, 'file: の名前はディレクトリを含まないファイル名にします: ~w').
message(manual_file_kind, 'file: は prolog のコードブロックに付けます').
message(manual_check_kind, 'check: は "?- " で始まる text のコードブロックか console のコードブロックに付けます').
message(manual_duplicate_id, '例の id ~w がこのファイルで 2 度使われています').
message(manual_console_start, 'console のコードブロックは "$ " の行で始めます').
message(manual_console_quote, 'コマンドの引用が閉じていません').
message(manual_console_special, 'コマンドの ~w はシェルが特別に扱うので、一重引用符の中に書きます').
message(manual_console_program, 'コマンドは mosa、mosac、mosatest か ./NAME で始めます: ~w').
message(manual_missing, '~w がありません（~w はあります）').
message(manual_ids_differ, '~w と ~w で例の id が違います（~w / ~w）').
% 述語の表（リリース 0.1.0 Task 5）。
message(manual_tables_differ, '~w と ~w で述語の表が違います（~w / ~w）').
message(manual_predicates_twice, '述語 ~w が ~w の表に 2 度あります').
message(manual_predicates_unknown, '~w の述語の一覧はありません。表に書けるのは system か ~w です').
message(manual_predicates_differ, '~w の表が Mosa と違います（Mosa に無いもの [~w]、表に無いもの [~w]）').
message(manual_table_row, '述語の表の行は | で始め、最初の欄にコードスパン `name/arity` を 1 つだけ書き、コードスパンの外に < を書きません: ~w').
message(manual_table_header, '述語の表の見出しの行のすぐ下に、欄の数が同じ | --- | の行がありません: ~w').
message(manual_section_line, '述語の区切りの中に書けない行です。区切りに置けるのは表だけです（書けるのは空の行、バッククォートも < も無い | 見出し | の行、そのすぐ下の | --- |、| `name/arity` | の行。文は印の前に書きます）: ~w').
message(manual_section_control, '述語の区切りの行に制御文字 ~w があります（タブ、改ページ、NUL、LF の付かない CR は書けません。行は LF か CRLF で終えます）').
message(manual_html_tag, '生の HTML のタグです。GitHub は HTML として映します（<details> や <script> は後ろの表を隠します）。predicates: の印を持つ章で < の後ろに英字、/、?、! を続けてよいのは、コードスパン、コードブロック、<!-- --> の注釈の中だけです: ~w').
message(manual_tables_missing, '~w に ~w の述語の表がありません').
message(manual_library_unloadable, 'library(~w)（~w）を読めません: ~w').
message(manual_library_no_module, 'ファイルがモジュール ~w を定義していません').
message(manual_version_differs, 'mosatest: ~w --version の出力は ~w で、~w ではありません。この mosatest と同じ組み上げの mosa を渡します').
message(manual_no_editions, 'mosatest: ~w に en/ と ja/ が要ります').
message(manual_cannot_list, 'mosatest: ディレクトリ ~w を読めません').
message(manual_no_examples, 'mosatest: ~w に check: の例がありません').
message(manual_cannot_clear, 'mosatest: ~w を空にできないので、その章は動かしていません').
message(manual_chapter_name, '~w: 章のファイル名の語幹に "." や ".." は使えません').
message(manual_work_overlaps, 'mosatest: 作業ディレクトリ ~w がマニュアルのディレクトリ ~w と重なります。--work には別のディレクトリを渡してください').
message(manual_abnormal_exit, '~w は異常終了しました（終了コード ~w）').
message(manual_expected, '期待した出力:').
message(manual_actual, '実際の出力:').
message(manual_no_newline, '（最後に改行がありません）').
% 件数の 1 行は英語と同じ字にする。スクリプトがどちらの言語でも同じ形で読めるように（Task 4 の修正）。
message(manual_summary, 'manual: ~w checked, ~w skipped, ~w failed').

% デバッガ（フェーズ14、ADR 0028）。スパイポイントの知らせと debugging/0 の字面。
message(debug_spy_set, '% ~w にスパイポイントを置きました').
message(debug_spy_removed, '% ~w のスパイポイントを外しました').
message(debug_spy_none, '% ~w という名前の述語はありません').
message(debug_spy_no_ports, '% ~w にはポートが無いので、スパイポイントを置きません').
message(debug_status_off, '% デバッグ: 切り').
message(debug_status_on, '% デバッグ: 入り（~w）').
message(debug_status_spies, '% スパイポイント: ~w').
message(debug_status_leash, '% 止まるポート: ~w').
message(debug_status_none, 'なし').
% ポートの名前。行の形（" 名前: (深さ) ゴール"）は debug_port.cpp が組む。
message(debug_port_call, '呼出').
message(debug_port_exit, '成功').
message(debug_port_redo, '再試行').
message(debug_port_fail, '失敗').
message(debug_port_exception, '例外').
% デバッガの a で問い合わせを止めたときの知らせ（ADR 0028）。
message(debug_aborted, '% 実行を中断しました').
% 止まったポートの h と ? が書くコマンドの一覧（1 行に 1 つ）と、知らない入力の知らせ。~w は打った最初の字。
message(debug_help, 'c、Enter  creep: 次のポートで止まる~ns         skip: 呼出と再試行では、この呼び出しの次のポートまで止まらない~nl         leap: スパイポイントの述語のポートまで止まらない~nf         fail: この呼び出しを失敗させる~nr         retry: この呼び出しの呼出のポートに戻る~na         abort: 問い合わせを止める~nn         nodebug: デバッグを切って続ける~ng         goals: 開いている呼び出しを内側から書く~nw         write: ゴールを深さを切らずに書く~n+、-      spy: この述語にスパイポイントを置く、外す~nh、?      help: この一覧を書く').
message(debug_unknown_command, '知らないコマンドです: ~w（h で一覧）').
