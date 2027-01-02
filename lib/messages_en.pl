% 英語の文面（ADR 0007）。message(Key, Format) の Format は format/2 の書式原子。
% 何も公開しない。C++ は messages_en:message/2 と修飾して引くので、user の名前は増えない。
:- module(messages_en, []).
:- use_module(library(format)).

message(goal_raised, 'Warning: goal raised exception: ~q').
message(heap_limit, 'Warning: heap limit exceeded').
message(heap_limit_size, 'The heap reached its limit (~w MiB); the query was stopped').
message(heap_reserve, 'Could not reserve address space for a heap of ~w MiB; set a smaller limit with --heap-max or MOSA_HEAP_MAX').
message(heap_max_env_ignored, 'Warning: MOSA_HEAP_MAX=~w is not a whole number of MiB and was ignored (default ~w MiB)').
message(gc_trace, '% GC #~w: ~w KiB -> ~w KiB (capacity ~w KiB, ~w ms)').
message(help_japanese_variables, 'Variables with Japanese names start with an underscore, as in _太郎. Without it, 太郎 is an atom.').

% 構文エラー（ADR 0007）。理由の鍵は syntax_error(Key) の Key と同じ。
message(syntax_error, 'Syntax error: line ~d column ~d: ~w ~q').
message(syntax_error_at_end, 'Syntax error: line ~d column ~d: ~w at end of input').
message(invalid_utf8, 'invalid UTF-8').
message(illegal_character, 'illegal character').
message(unterminated_quoted, 'unterminated quoted').
message(unterminated_comment, 'unterminated comment').
message(bad_escape, 'bad escape sequence').
message(float_overflow, 'float out of range').
message(unexpected_token, 'unexpected token').
message(max_arity, 'too many arguments').
message(incomplete_term, 'incomplete term').

% 読み込みと使い方の診断（ADR 0007、Task 12b）。
message(usage, 'mosa: usage: mosa [file...] [-g goal]... [-t halt] [--heap-max MiB] [-- argument...]').
message(mosa_mcp_usage, 'mosa-mcp: usage: mosa-mcp [--heap-max MiB] [--max-steps N] [--allow-dir DIR]... [--version] [--help]').
message(mosatest_usage, 'mosatest: usage: mosatest --roundtrip <file>~nmosatest --suite <directory> [--report <file>]~nmosatest --bench <file> [--count <n>] [--work <directory>] [--cmake <path>] [--report <file>]~nmosatest --diff <directory> [--report <file>] [--work <directory>] [--cmake <path>] [--config <name>]~nmosatest --manual <directory> [--mosa <path>] [--work <directory>] [--all-tables]~n--report may be omitted only when tests/conformance (or, for --diff, tests/pl) is given from the repository root').
message(mosac_dist_readme, '~w~n~nThis program was built with Mosa Prolog ~w. To start it, open a terminal in this folder and type ~w~n~nIt contains the runtime of Mosa Prolog, licensed under the Apache License, Version 2.0 (see LICENSE and NOTICE).').
message(mosac_dist_name_clash, 'mosac: the executable ~w would have the same name as the file ~w that dist puts next to it~nRename the source file').
message(mosac_usage, 'mosac: usage: mosac build <file> [-o <file>] [--interactive] [--debug] [--verbose] [--clean] [--cxx <compiler>] [--runtime-source]~nmosac run <file> [--debug] [--verbose] [--keep] [--clean] [--cxx <compiler>] [--runtime-source] [-- <argument>...]~nmosac dist <file> [-o <directory>] [--interactive] [--debug] [--verbose] [--clean] [--cxx <compiler>] [--runtime-source]~nmosac emit <file> -o <directory>~nmosac emit --library <lib/name.pl> -o <directory>~nmosac emit --units <directory> -o <directory>~nmosac toolchain [--cxx <compiler>]').
message(mosac_cannot_write, 'mosac: cannot write: ~w').
message(mosac_cannot_read, 'mosac: cannot read: ~w').
message(mosac_output_is_source, 'mosac: the output ~w is the source file itself, and building would overwrite it~nGive another output name with -o').
message(mosac_output_not_executable, 'mosac: the output ~w is an existing file that is not an executable, so mosac does not overwrite it~nGive another output name with -o').
message(mosac_emit_refused, 'mosac: ~w is not a file emitted by mosac (or is a symbolic link), so mosac does not overwrite it~nGive an empty directory or another place with -o').
message(mosac_stem_dot, 'mosac: the source ~w has the stem ~w, which cannot name an output file~nRename the source file').
message(mosac_undefined_call, 'Warning: call to undefined procedure ~w (if it is created at run time with assertz/1, declare it with :- dynamic(~w).)').
message(mosac_export_undefined, 'exported procedure ~w is not defined').

% mosac toolchain（SPEC 第6節、計画 Task 8）。見つからないときの導入手順は OS ごとに 1 つ。
message(toolchain_compiler, 'compiler: ~w').
message(toolchain_version, 'version: ~w').
message(toolchain_cmake, 'CMake: ~w').
message(toolchain_cmake_missing, 'CMake: not found (mosac calls the compiler directly)').
message(toolchain_runtime, 'runtime: ~w').
message(toolchain_msvc_env, 'environment: ~w variables from vcvarsall.bat').
message(toolchain_not_found, 'mosac: no C++20 compiler was found').
message(toolchain_named_not_found, 'mosac: the compiler ~w given by ~w was not found or did not run').
message(toolchain_hint_macos, 'Install the Xcode Command Line Tools: xcode-select --install').
message(toolchain_hint_linux, 'Install a C++ compiler: sudo apt update && sudo apt install g++').
message(toolchain_msvc_needs_prompt, 'mosac: cl runs without the Visual Studio environment (INCLUDE is not set), because mosac runs vcvarsall.bat only when no compiler is named~nOpen a Developer Command Prompt for Visual Studio, or omit --cxx (and MOSA_CXX and CXX) so that mosac runs vcvarsall.bat itself').
message(toolchain_hint_windows, 'Install Build Tools for Visual Studio 2022 with the "Desktop development with C++" workload: https://aka.ms/vs/17/release/vs_BuildTools.exe').

% mosac build と run（SPEC 第6節、計画 Task 9）。環境の問題は直し方まで書き、生成コードの誤りは内部エラーとして出す。
message(mosac_internal_error, 'internal error: the generated code cannot be compiled. Please report it with ~w attached').
message(mosac_disk_full, 'mosac: not enough disk space to write ~w~nFree some space and try again. mosac build --clean removes old intermediate files in .mosac-cache').
message(mosac_no_permission, 'mosac: no permission to write ~w~nRun mosac in a directory you can write to, or give a writable place with -o').
message(mosac_runtime_missing, 'mosac: the runtime library was not found: ~w~nCheck its location with mosac toolchain').
message(mosac_runtime_unreadable, 'mosac: a file of the runtime library cannot be read: ~w').
message(mosac_cannot_start, 'mosac: cannot start ~w').
message(mosac_verbose_run, 'mosac: running: ~w').
message(mosac_cache_hit, 'mosac: using the cache: ~w').
message(mosac_kept, 'mosac: kept the temporary directory: ~w').
message(mosac_cmake_configure_failed, 'mosac: CMake could not configure the build (log: ~w)~nCheck CMake and the compiler, or set MOSA_NO_CMAKE=1 to let mosac call the compiler directly').
message(mosac_cache_symlink, 'mosac: ~w is a symbolic link, so mosac does not use it~nRemove it and run mosac again').

% 同梱の実行時ライブラリと翻訳済みの lib/*.pl（SPEC 第6節、計画 Task 10）。
message(mosac_library_not_module, 'mosac: ~w does not start with module/2, so it cannot become a library unit').
message(mosac_catalog_missing, 'mosac: the message catalogs messages_ja and messages_en cannot be read (~w)~nCheck the lib/ next to mosac or the directory in the MOSA_LIB environment variable').
message(mosac_runtime_abi_missing, 'mosac: there is no runtime library for this compiler: ~w~nUse the compiler mosac was built with, or run mosac build --runtime-source to build it from the bundled source (the result stays in .mosac-cache)').
message(mosac_unit_missing, 'mosac: the translated library ~w was not found~nCheck the runtime location with mosac toolchain').
message(mosac_runtime_source_missing, 'mosac: the bundled runtime source was not found: ~w').
message(mosac_runtime_source_needs_cmake, 'mosac: --runtime-source needs CMake 3.25 or later (check with mosac toolchain)').
message(mosac_runtime_source_needs_generator, 'mosac: --runtime-source with ~w on Windows needs Ninja (ninja.exe) or a compatible make tool on PATH or next to the compiler').
message(mosac_runtime_building, 'mosac: building the runtime library from the bundled source: ~w').
message(mosac_runtime_build_failed, 'mosac: the runtime library could not be built from source (log: ~w)~nCheck the compiler and CMake').
message(mosac_runtime_cached, 'mosac: reusing the runtime library built from source: ~w').
message(mosac_verbose_units, 'mosac: linked translated libraries: ~w').
message(mosac_verbose_source_only, 'mosac: libraries bundled as source only (they differ from the lib/ next to mosac and run interpreted): ~w').
message(mosac_duplicate_key, 'mosac: ~w and ~w would both be embedded as ~w. The executable cannot tell them apart, so rename one of the files').

message(cannot_open_file, '~w: cannot open file').
message(file_cycle, '~w: files load each other in a cycle').
message(load_too_deep, 'loads are nested too deep (at most ~w)').
message(clauses_apart, 'clauses of ~w are not together').
message(predicate_running, 'cannot replace a predicate that is running').
message(directive_unsupported, 'directive not supported: ~w').
message(directive_failed, 'directive goal failed: ~w').
message(cond_unmatched, 'no matching if: ~w').
message(cond_after_else, 'not allowed after else: ~w').
message(cond_unclosed, 'if without a matching endif').
message(not_predicate_indicator, 'not a predicate indicator').
message(static_to_dynamic, 'a static predicate cannot become dynamic').
message(op_bad_priority, 'operator priority out of range').
message(op_bad_specifier, 'invalid operator specifier').
message(op_modify_comma, 'the comma operator cannot be changed').
message(op_create_empty, '[] and {} cannot be operators').
message(op_infix_and_postfix, 'an operator cannot be both infix and postfix').
message(op_create_bar, 'this bar cannot be an operator').
message(op_name_not_atom, 'operator name is not an atom').
message(op_failed, 'cannot declare the operator').

% mosatest --bench（計画 Task 6）。時間はミリ秒、比はインタプリタの時間を翻訳の時間で割った値。
message(bench_header, '~w: bench(~w), median of ~w runs').
message(bench_interpreter, 'interpreter: ~w ms').
message(bench_translated, 'translated: ~w ms').
message(bench_ratio, 'ratio: ~w').
message(bench_cannot_start, 'mosatest: cannot start ~w').
message(bench_not_found, 'mosatest: ~w not found').
message(bench_run_failed, 'mosatest: ~w exited with code ~w').
message(bench_step_failed, 'mosatest: ~w failed with code ~w (output in ~w)').
message(bench_cannot_write, 'mosatest: cannot write ~w').
message(report_same_name, 'mosatest: the report ~w would be the same file as ~w, which is written beside it; give --report another extension').
message(report_refused, 'mosatest: ~w is an existing file not generated by this report (or is a symbolic link), so mosatest does not overwrite it').
message(conformance_regressed, 'mosatest: conformance pass rate went down: ~w -> ~w').
message(badge_unreadable, 'mosatest: cannot read the pass rate in the previous badge ~w; fix or remove it before the run').
message(library_conformance_regressed, 'mosatest: library conformance pass rate went down: ~w -> ~w').
message(diff_usage, 'usage: ~w <directory> [--report <file>]').
message(diff_no_files, 'mosatest: no test files in ~w').
message(suite_no_tests, 'mosatest: no tests in ~w').
message(suite_halted, 'the load stopped at halt(~w)').
message(diff_not_emitted, '~w: not translated into this executable').
message(diff_cannot_read, '~w: cannot assemble: ~w').
message(diff_module_file, 'it is a file of module ~w, so the added test goals would not be in user').
message(diff_source_changed, '~w: source changed since mosac emit --units').
message(diff_mismatch, '~w ~w: outputs differ').
message(diff_interpreter, '  interpreter: ~w').
message(diff_translated, '  translated:  ~w').
message(diff_file, '~w: ~w compared, ~w agree, ~w translated goals, ~w/~w attached').
message(diff_not_attached, '~w: only ~w of ~w native procedures attached (fingerprint mismatch)').
message(diff_no_self, 'mosatest: cannot determine its own location').
message(diff_total, 'agreement ~w/~w, translated predicates ~w/~w (~w%), differences ~w').
message(mosac_units_skipped, 'mosac: ~w is not translated: ~w').

% mosatest --manual（リリース 0.1.0 Task 4）。印の規則は tests/manual/README.md。
message(manual_unmarked, 'code block without a check:, skip: or file: marker on the line before it').
message(manual_marker_alone, 'marker not on the line right before a code block').
message(manual_marker_bad, 'malformed marker: ~w').
message(manual_marker_unclosed, 'multi-line check: marker without a closing --> line').
message(manual_override_arrow, 'line of a multi-line check: input holds -->, where GitHub ends the marker comment and shows the rest as text; put that input in a file: block: ~w').
message(manual_marker_in_comment, 'marker on the line that closes a multi-line comment, where GitHub hides it inside that comment; close the comment on an earlier line: ~w').
message(manual_fence_unclosed, 'code block not closed').
message(manual_fence_unsupported, 'fence line not at column 0 (indented, in a block quote, on a list marker line or after a tab); start and close every code block at column 0, outside lists and quotes').
message(manual_file_name, 'file: needs a plain file name, not ~w').
message(manual_file_kind, 'file: needs a prolog code block').
message(manual_check_kind, 'check: needs a text code block starting with "?- " or a console code block').
message(manual_duplicate_id, 'example id ~w used twice in this file').
message(manual_console_start, 'console code block must start with a "$ " line').
message(manual_console_quote, 'unclosed quote in the command').
message(manual_console_special, 'the command has ~w, which a shell treats specially; put it inside single quotes').
message(manual_console_program, 'command must start with mosa, mosac, mosatest or ./NAME, not ~w').
message(manual_missing, '~w: missing (~w exists)').
message(manual_ids_differ, '~w and ~w: example ids differ (~w / ~w)').
% 述語の表（リリース 0.1.0 Task 5）。
message(manual_tables_differ, '~w and ~w: predicate tables differ (~w / ~w)').
message(manual_predicates_twice, 'predicate ~w listed twice in the tables of ~w').
message(manual_predicates_unknown, 'no predicate list for ~w; a table names system or one of ~w').
message(manual_predicates_differ, 'table of ~w differs from Mosa (not in Mosa [~w], not in the table [~w])').
message(manual_table_row, 'a row of a predicates table starts with |, has exactly one code span `name/arity` in its first cell and no < outside code spans: ~w').
message(manual_table_header, 'header row of a predicates table without a | --- | row of as many cells right under it: ~w').
message(manual_section_line, 'line not allowed in a predicates section, which holds only tables (allowed: an empty line, a | header | row without a backtick or <, the | --- | row right under it, | `name/arity` | rows; write sentences above the marker): ~w').
message(manual_section_control, 'control character ~w in a line of a predicates section (no tab, form feed, NUL or CR without LF; end lines with LF or CRLF)').
message(manual_html_tag, 'raw HTML tag, which GitHub renders as HTML (a <details> or <script> hides the tables after it); in a chapter with predicates: markers write < followed by a letter, /, ? or ! only inside code spans, code blocks or <!-- --> comments: ~w').
message(manual_tables_missing, '~w: no predicates table for ~w').
message(manual_library_unloadable, 'library(~w) at ~w cannot be loaded: ~w').
message(manual_library_no_module, 'the file does not define the module ~w').
message(manual_version_differs, 'mosatest: ~w --version printed ~w, not ~w; give the mosa built with this mosatest').
message(manual_no_editions, 'mosatest: ~w must hold en/ and ja/').
message(manual_cannot_list, 'mosatest: cannot read the directory ~w').
message(manual_no_examples, 'mosatest: no check: examples in ~w').
message(manual_cannot_clear, 'mosatest: cannot empty ~w, so its chapter was not run').
message(manual_chapter_name, '~w: chapter file name cannot have stem "." or ".."').
message(manual_work_overlaps, 'mosatest: the work directory ~w overlaps the manual directory ~w; give another directory with --work').
message(manual_abnormal_exit, '~w ended abnormally (exit code ~w)').
message(manual_expected, 'expected:').
message(manual_actual, 'actual:').
message(manual_no_newline, '(no newline at end)').
message(manual_summary, 'manual: ~w checked, ~w skipped, ~w failed').

% デバッガ（フェーズ14、ADR 0028）。スパイポイントの知らせと debugging/0 の字面。
message(debug_spy_set, '% Spy point on ~w').
message(debug_spy_removed, '% Spy point removed from ~w').
message(debug_spy_none, '% No predicate named ~w').
message(debug_spy_no_ports, '% ~w has no ports, so it gets no spy point').
message(debug_status_off, '% Debug mode: off').
message(debug_status_on, '% Debug mode: on (~w)').
message(debug_status_spies, '% Spy points: ~w').
message(debug_status_leash, '% Leashed ports: ~w').
message(debug_status_none, 'none').
% ポートの名前。行の形（" 名前: (深さ) ゴール"）は debug_port.cpp が組む。
message(debug_port_call, 'Call').
message(debug_port_exit, 'Exit').
message(debug_port_redo, 'Redo').
message(debug_port_fail, 'Fail').
message(debug_port_exception, 'Exception').
% デバッガの a で問い合わせを止めたときの知らせ（ADR 0028）。
message(debug_aborted, '% Execution aborted').
% 止まったポートの h と ? が書くコマンドの一覧（1 行に 1 つ）と、知らない入力の知らせ。~w は打った最初の字。
message(debug_help, 'c, Enter  creep: stop at the next port~ns         skip: at Call and Redo, do not stop until the next port of this call~nl         leap: do not stop until a port of a spy point~nf         fail: make this call fail~nr         retry: go back to the Call port of this call~na         abort: stop the query~nn         nodebug: switch debugging off and go on~ng         goals: write the open calls, innermost first~nw         write: write the goal without the depth limit~n+, -      spy: place or remove a spy point on this predicate~nh, ?      help: write this list').
message(debug_unknown_command, 'Unknown command: ~w (h for help)').
