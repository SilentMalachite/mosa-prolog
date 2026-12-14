test(write_kanji, (with_output_to(atom(A), write(東)), A == 東), true).
test(writeq_space, (with_output_to(atom(A), writeq('東 京')), atom_chars(A, ['\'', 東, ' ', 京, '\''])), true).
test(writeq_bare, (with_output_to(atom(A), writeq(東京)), A == 東京), true).
test(write_op, (with_output_to(atom(A), write(1 + 2)), A == '1+2'), true).
test(write_star_arrow, (with_output_to(atom(A), write(a('*->'(b,c)))), A == 'a((b*->c))'), true).
test(write_list, (with_output_to(atom(A), write([1, 2])), A == '[1,2]'), true).
test(write_term_list_iso, (with_output_to(atom(A), write_term([1,2,3], [])), A == '[1,2,3]'), true).
test(write_canonical_list_iso, (with_output_to(atom(A), write_canonical([1,2,3])), A == '\'.\'(1,\'.\'(2,\'.\'(3,[])))'), true).
test(write_bare_atom, (with_output_to(atom(A), write('1<2')), A == '1<2'), true).
test(writeq_atom, (with_output_to(atom(A), writeq('1<2')), A == '''1<2'''), true).
test(writeq_hex_2, (with_output_to(atom(A), writeq('\x2\')), A == '\'\\x2\\\''), true).
test(writeq_hex_11, (with_output_to(atom(A), writeq('\x11\')), A == '\'\\x11\\\''), true).
test(writeq_backtick, (with_output_to(atom(A), writeq('`')), A == '\'`\''), true).
test(write_term_quote, (with_output_to(atom(A), write_term('1<2', [quoted(true)])), A == '''1<2'''), true).
test(write_term_plain, (with_output_to(atom(A), write_term('1<2', [])), A == '1<2'), true).
test(write_term_plus, (with_output_to(atom(A), write_term(+1, [])), A == '+1'), true).
test(writeq_minus_atom, (with_output_to(atom(A), writeq(-(-))), A == '- (-)'), true).
test(write_term_minus_one, (with_output_to(atom(A), write_term(-1, [])), A == '-1'), true).
test(write_term_block_open, (with_output_to(atom(A), write_term('/*', [quoted(true)])), A == '\'/*\''), true).
test(write_term_block_close, (with_output_to(atom(A), write_term('*/', [quoted(true)])), A == '*/'), true).
test(writeq_dot, (with_output_to(atom(A), writeq('.')), A == '\'.\''), true).
test(write_dot, (with_output_to(atom(A), write('.')), A == '.'), true).
test(canonical_op, (with_output_to(atom(A), write_canonical(1 + 2)), A == '+(1,2)'), true).
test(canonical_list, (with_output_to(atom(A), write_canonical([1, 2, 3])), A == '''.''(1,''.''(2,''.''(3,[])))'), true).
test(canonical_brace, (with_output_to(atom(A), write_canonical({a})), A == '{}(a)'), true).
test(numbervar_a, (with_output_to(atom(A), write_term('$VAR'(0), [numbervars(true)])), A == 'A'), true).
test(numbervar_a1, (with_output_to(atom(A), write_term('$VAR'(26), [numbervars(true)])), A == 'A1'), true).
test(numbervar_z1, (with_output_to(atom(A), write_term('$VAR'(51), [numbervars(true)])), A == 'Z1'), true).
test(numbervar_neg, (with_output_to(atom(A), write_term('$VAR'(-1), [numbervars(true), quoted(true)])), A == '''$VAR''(-1)'), true).
test(write_numbervar, (with_output_to(atom(A), write('$VAR'(0))), A == 'A'), true).
test(writeq_numbervar, (with_output_to(atom(A), writeq('$VAR'(0))), A == 'A'), true).
test(canonical_numbervar, (with_output_to(atom(A), write_canonical('$VAR'(0))), A == '''$VAR''(0)'), true).
test(var_names, (with_output_to(atom(A), write_term(f(X, X), [variable_names(['A'=X])])), A == 'f(A,A)'), true).
test(var_names_quoted, (with_output_to(atom(A), write_term(X, [quoted(true), variable_names(['A'=X])])), A == 'A'), true).
test(var_names_bound, (X = 1, with_output_to(atom(A), write_term(X, [quoted(true), variable_names(['A'=X])])), A == '1'), true).
% iso-notes 7.10.5 a の決定 B。1 度だけ出る変数も _G と番号で書く。
test(write_fresh, (with_output_to(atom(A), write(X)), A == '_G1'), true).
test(write_two_fresh, (with_output_to(atom(A), write(f(X, Y))), A == 'f(_G1,_G2)'), true).
test(write_named_rest, (with_output_to(atom(A), write_term(f(X, Y), [variable_names(['X' = X])])), A == 'f(X,_G1)'), true).
% レビュー M9（7.10.4、7.10.5 a）。作る _G の名前は variable_names の名前を飛ばす。同じ字面の 2 つの変数は読み戻すと 1 つになる。
% 項に出ない変数の名前も飛ばす。同じ名前の表で項を分けて書く呼び手（節の頭と体など）で、分けた字面の間でも重ならない。
test(m9_given_g1, (with_output_to(atom(A), write_term(f(X, Y), [variable_names(['_G1'=X])])), A == 'f(_G1,_G2)'), true).
test(m9_given_g2, (with_output_to(atom(A), write_term(f(X, Y, Z), [variable_names(['_G2'=Y])])), A == 'f(_G1,_G2,_G3)'), true).
test(m9_given_both, (with_output_to(atom(A), write_term(f(X, Y, Z, W), [variable_names(['_G2'=Y, '_G1'=X])])), A == 'f(_G1,_G2,_G3,_G4)'), true).
test(m9_given_later, (with_output_to(atom(A), write_term(f(Y, Z, X), [variable_names(['_G2'=X])])), A == 'f(_G1,_G3,_G2)'), true).
test(m9_given_shared, (with_output_to(atom(A), write_term(f(Y, X, Y), [variable_names(['_G1'=X])])), A == 'f(_G2,_G1,_G2)'), true).
test(m9_given_absent, (with_output_to(atom(A), write_term(f(Y), [variable_names(['_G1'=_])])), A == 'f(_G2)'), true).
test(m9_given_quoted, (with_output_to(atom(A), write_term([X|Y], [quoted(true), variable_names(['_G1'=X])])), A == '[_G1|_G2]'), true).
% レビュー M22。solutions の答えは束縛をまたいで 1 つの番号で書いて比べる。
test(m22_fresh_apart, (length(L, 2), length(M, 1)), solutions([(L = [_G1,_G2], M = [_G3])])).
test(m22_copies_apart, (copy_term(f(_), X), copy_term(g(_), Y)), solutions([(X = f(_), Y = g(_))])).
test(m22_copies_shared, copy_term(f(Q)-g(Q), X-Y), solutions([(X = f(_G1), Y = g(_G1))])).
test(m9_given_numbervars, (with_output_to(atom(A), write_term(f(X, Y), [numbervars(true), variable_names(['_G1'=X])])), A == 'f(_G1,_G2)'), true).
% _G01 と _G1 は別の名前。束縛済みの組は Cor.3 で無視するので、その名前は作る名前と重ならない。
test(m9_given_leading_zero, (with_output_to(atom(A), write_term(f(X, Y), [variable_names(['_G01'=X])])), A == 'f(_G01,_G1)'), true).
test(m9_given_bound, (X = 1, with_output_to(atom(A), write_term(f(X, Y), [variable_names(['_G1'=X])])), A == 'f(1,_G1)'), true).
test(write_share, (with_output_to(atom(A), write(f(X, X))), A == 'f(_G1,_G1)'), true).
test(write_cycle, (X = f(X), with_output_to(atom(A), write(X)), A == 'f(_)'), true).
test(write_stream, (with_output_to(atom(A), (current_output(S), write(S, 東))), A == 東), true).
test(writeq_stream, (with_output_to(atom(A), (current_output(S), writeq(S, '東 京'))), atom_chars(A, ['\'', 東, ' ', 京, '\''])), true).
test(canonical_stream, (with_output_to(atom(A), (current_output(S), write_canonical(S, [1]))), A == '''.''(1,[])'), true).
test(write_term_stream, (with_output_to(atom(A), (current_output(S), write_term(S, '1<2', [quoted(true)]))), A == '''1<2'''), true).
test(print_same, (with_output_to(atom(A), print('東 京')), with_output_to(atom(B), write('東 京')), A == B, A == '東 京'), true).
test(print_stream, (with_output_to(atom(A), (current_output(S), print(S, 東))), A == 東), true).
test(write_position, (with_output_to(atom(A), (current_output(S), write(S, ab), stream_property(S, position(P)), P == stream_position(2, 1, 3))), A == ab), true).
test(capture_codes, (with_output_to(codes(C), write(ab)), C == [97, 98]), true).
test(capture_empty, (with_output_to(atom(A), true), A == ''), true).
test(capture_codes_empty, (with_output_to(codes(C), true), C == []), true).
test(capture_restores, (with_output_to(atom(_), write(a)), current_output(user_output)), true).
test(capture_fail_restores, (with_output_to(atom(_), fail) ; current_output(user_output)), true).
test(capture_throw_restores, catch(with_output_to(atom(_), throw(x)), x, current_output(user_output)), true).
test(capture_once, (with_output_to(atom(A), (write(a) ; write(b))), A == a), true).
% R03。最初の解で切られる後始末は元の出力先に戻す前に動く。例外の回復は戻した後で動く。
test(capture_cleanup, (with_output_to(atom(A),
  setup_call_cleanup(true, (write(a) ; write(b)), (garbage_collect, write(c)))), A == ac), true).
test(capture_cleanup_throw, (with_output_to(atom(A),
  catch(with_output_to(codes(C), setup_call_cleanup(true, (true ; true), throw(e))), e, write(caught))),
  A == caught, var(C)), true).
test(capture_keeps_bind, (with_output_to(atom(A), (X = a, write(X))), X == a, A == a), true).
test(capture_fail_unbinds, ((with_output_to(atom(_), (X = a, fail)) ; true), var(X)), true).
test(capture_inner_set, (with_output_to(atom(A), (write(a), set_output(user_error))), current_output(user_output), A == a), true).
test(capture_closes, (with_output_to(atom(A), (current_output(S), write(a))), open_string(b, T), S \== T, A == a, stream_property(S, mode(write))), error(existence_error(stream, S))).
test(capture_fail_closes, (findall(S, stream_property(S, mode(write)), Before), (with_output_to(atom(_), fail) ; true), findall(S, stream_property(S, mode(write)), After), Before == After), true).
test(capture_throw_closes, (catch(with_output_to(codes(_), (current_output(S), throw(kept(S)))), kept(S), true), write(S, c)), error(existence_error(stream, S))).
test(capture_leaves_output, (with_output_to(user_output, true), stream_property(user_output, mode(append))), true).
test(write_var, write(S, a), error(instantiation_error)).
test(write_term_var, write_term(S, a, []), error(instantiation_error)).
test(opt_before_domain, write_term(foo, a, [X]), error(instantiation_error)).
test(domain_before_type, write_term(foo, a, bar), error(domain_error(stream_or_alias, foo))).
test(type_list, write_term(user_output, a, bar), error(type_error(list, bar))).
test(opt_partial, write_term(a, [quoted(true)|X]), error(instantiation_error)).
test(opt_bad, write_term(user_output, a, [foo]), error(domain_error(write_option, foo))).
test(opt_before_permit, write_term(user_input, a, [foo]), error(domain_error(write_option, foo))).
test(quoted_bad, write_term(a, [quoted(foo)]), error(domain_error(write_option, quoted(foo)))).
test(quoted_var, write_term(a, [quoted(Q)]), error(instantiation_error)).
% iso-notes 8.14 Write options の決定 B（2026-10-28）。繰り返した選択肢は後の方が勝つ。
test(opt_repeat_last, (with_output_to(atom(A), write_term('A', [quoted(true), quoted(false)])), A == 'A'), true).
test(opt_repeat_quoted, (with_output_to(atom(A), write_term('A', [quoted(false), quoted(true)])), A == '\'A\''), true).
test(opt_repeat_numbervars, (with_output_to(atom(A), write_term('$VAR'(0), [numbervars(true), numbervars(false)])), A == '$VAR(0)'), true).
test(opt_repeat_numbervars_on, (with_output_to(atom(A), write_term('$VAR'(0), [numbervars(false), numbervars(true)])), A == 'A'), true).
test(opt_repeat_names, (with_output_to(atom(A), write_term(V, [variable_names(['Ignored'=V]), variable_names(['Used'=V])])), A == 'Used'), true).
test(opt_repeat_still_checked, write_term(a, [quoted(true), quoted(foo)]), error(domain_error(write_option, quoted(foo)))).
test(opt_repeat_names_checked, write_term(a, [variable_names([]), variable_names(a)]), error(domain_error(write_option, variable_names(a)))).
test(names_bad, write_term(X, [variable_names([a=X])]), error(domain_error(write_option, a=X))).
test(write_input, write(user_input, a), error(permission_error(output, stream, user_input))).
test(write_term_input, write_term(user_input, a, []), error(permission_error(output, stream, user_input))).
test(write_missing, write('$stream'(99), a), error(existence_error(stream, '$stream'(99)))).
test(capture_var, with_output_to(S, true), error(instantiation_error)).
test(capture_goal_var, with_output_to(atom(_), G), error(instantiation_error)).
test(capture_goal_before_domain, with_output_to(no_such, G), error(instantiation_error)).
test(capture_goal_type, with_output_to(atom(_), 1), error(type_error(callable, 1))).
test(capture_alias, with_output_to(no_such, true), error(domain_error(stream_or_alias, no_such))).
test(capture_input, with_output_to(user_input, true), error(permission_error(output, stream, user_input))).
test(capture_atom_type, with_output_to(atom(1), true), error(type_error(atom, 1))).
% 6.3.4.1: `- 1` も負の数と読まれる。-(1) は数を括弧で包んで前置演算子のまま読み戻す。
test(writeq_minus_int, (open_string('-(1). ', S), read(S, T), with_output_to(atom(A), writeq(T)), A == '- (1)'), true).
test(writeq_minus_float, (open_string('-(1.0). ', S), read(S, T), with_output_to(atom(A), writeq(T)), A == '- (1.0)'), true).
test(writeq_minus_neg, (open_string('-(-1). ', S), read(S, T), with_output_to(atom(A), writeq(T)), A == '- -1'), true).
test(writeq_minus_name, (with_output_to(atom(A), writeq(-(a))), A == '-a'), true).
% 6.3.4.1, 7.10.5: 被演算子の字面が符号なしの数で始まるときも括弧に入れる。-1^2 は (-1)^2 と読まれる。
minus_round(T, A) :- with_output_to(atom(A), writeq(T)), atom_concat(A, ' .', B), open_string(B, S), read(S, R), R == T.
test(writeq_minus_pow, minus_round(-(1^2), '- (1^2)'), true).
test(writeq_minus_starstar, minus_round(-(1**2), '- (1**2)'), true).
test(writeq_minus_float_pow, minus_round(-(1.5^2), '- (1.5^2)'), true).
test(writeq_minus_chain, minus_round(-(1^a^b), '- (1^a^b)'), true).
test(writeq_minus_code, minus_round(-(0'a^2), '- (97^2)'), true).
test(writeq_minus_exp, minus_round(-(1.0e10^2), '- (1.0e+10^2)'), true).
test(writeq_minus_postfix, (op(200, xf, '~~'), (minus_round(-('~~'(1)), A) -> R = A ; R = no), op(0, xf, '~~'), R == '- (1~~)'), true).
% 左端が数でなければ今までどおり。括弧に入る被演算子、負の数、名前は字面を変えない。
test(writeq_minus_name_pow, minus_round(-(a^b), '-a^b'), true).
test(writeq_minus_paren_left, minus_round(-((1^2)^3), '- (1^2)^3'), true).
test(writeq_minus_neg_pow, minus_round(-((-1)^2), '- -1^2'), true).
test(writeq_minus_wide, minus_round(-(1-2), '- (1-2)'), true).
test(writeq_minus_numbervar, (with_output_to(atom(A), writeq(-('$VAR'(1)^2))), A == '-B^2'), true).
test(writeq_minus_cycle, (X = X^2, with_output_to(atom(A), writeq(-(X))), A == '-_^2'), true).
% 8.14.2.3 の選択肢の検査。部分リストと quoted の変数は opt_partial と quoted_var が見る。
test(wt_opt_var, write_term(a, [_]), error(instantiation_error)).
test(wt_opt_quoted_fail, write_term(a, [quoted(fail)]), error(domain_error(write_option, quoted(fail)))).
test(wt_opt_vn_var, write_term(a, [variable_names(_)]), error(instantiation_error)).
test(wt_opt_vn_bad, write_term(a, [variable_names(a)]), error(domain_error(write_option, variable_names(a)))).
test(wt_opt_vn_tail, write_term(a, [variable_names(['A'=_|a])]), error(domain_error(write_option, variable_names(['A'=_|a])))).
test(wt_opt_vn_pair_var, write_term(a, [variable_names([_='A'])]), error(instantiation_error)).
test(wt_opt_ok, with_output_to(atom(_), write_term(a, [quoted(false), numbervars(true), variable_names(['Used'=_])])), true).
% 後ろの選択肢が誤りでも、書き出しは一文字も始めない。
test(wt_opt_no_partial, (with_output_to(atom(A), catch(write_term(f(a, b), [quoted(true), bogus]), _, true)), A == ''), true).
% 7.10.5、6.3.4.2: 演算子のアトムを演算子の被演算子にするときは括弧に入れる。引数（6.3.3.1）とリストの要素には付けない。
test(writeq_op_atom_left, (with_output_to(atom(A), writeq((-)/1)), A == '(-)/1'), true).
test(writeq_op_atom_neck, (with_output_to(atom(A), writeq((:-)/2)), A == '(:-)/2'), true).
test(writeq_op_atom_right, (with_output_to(atom(A), writeq(1-(-))), A == '1-(-)'), true).
test(writeq_op_atom_word, (with_output_to(atom(A), writeq(a=(is))), A == 'a=(is)'), true).
test(writeq_op_atom_both, (with_output_to(atom(A), writeq((-)=(+))), A == '(-)=(+)'), true).
test(writeq_op_atom_arg, (with_output_to(atom(A), writeq(f(:-))), A == 'f(:-)'), true).
test(writeq_op_atom_list, (with_output_to(atom(A), writeq([-, :-])), A == '[-,:-]'), true).
test(writeq_prefix_prefix, (with_output_to(atom(A), writeq(- - a)), A == '- -a'), true).
% 書いた字面を読み戻すと同じ項になる（7.10.5 の往復）。
test(writeq_round_left, (T = (-)/1, with_output_to(atom(A), writeq(T)), atom_concat(A, ' .', B), open_string(B, S), read(S, R), R == T), true).
test(writeq_round_neck, (T = (:-)/2, with_output_to(atom(A), writeq(T)), atom_concat(A, ' .', B), open_string(B, S), read(S, R), R == T), true).
test(writeq_round_right, (T = 1-(-), with_output_to(atom(A), writeq(T)), atom_concat(A, ' .', B), open_string(B, S), read(S, R), R == T), true).
test(writeq_round_word, (T = (a=(is)), with_output_to(atom(A), writeq(T)), atom_concat(A, ' .', B), open_string(B, S), read(S, R), R == T), true).
test(writeq_round_arg, (T = f(:-), with_output_to(atom(A), writeq(T)), atom_concat(A, ' .', B), open_string(B, S), read(S, R), R == T), true).
test(writeq_round_list, (T = [-, :-], with_output_to(atom(A), writeq(T)), atom_concat(A, ' .', B), open_string(B, S), read(S, R), R == T), true).
test(writeq_round_prefix, (T = (- - a), with_output_to(atom(A), writeq(T)), atom_concat(A, ' .', B), open_string(B, S), read(S, R), R == T), true).
% レビュー M7: 途中から巡回するリスト。戻り先のセルに来たら |_ と書いて止める。
test(m7_write_lasso, (X = [a|X], with_output_to(atom(A), write([f|X])), A == '[f,a|_]'), true).
test(m7_write_lasso_long, (X = [a, b, c|X], with_output_to(atom(A), write([f, g|X])), A == '[f,g,a,b,c|_]'), true).
test(m7_write_lasso_mid, (X = [a, b|Y], Y = [c, d|Y], with_output_to(atom(A), write(X)), A == '[a,b,c,d|_]'), true).
test(m7_writeq_lasso, (X = [a|X], with_output_to(atom(A), writeq(['F'|X])), A == '[\'F\',a|_]'), true).
test(m7_print_lasso, (X = [a|X], with_output_to(atom(A), print([f|X])), A == '[f,a|_]'), true).
test(m7_write_lasso_arg, (X = [a|X], with_output_to(atom(A), write(g([f|X], b))), A == 'g([f,a|_],b)'), true).
test(m7_write_lasso_inner, (X = [a|X], with_output_to(atom(A), write([[f|X], b])), A == '[[f,a|_],b]'), true).
test(m7_write_cycle_kept, (X = [a, b|X], with_output_to(atom(A), write(X)), A == '[a,b|_]'), true).
% 要素が祖先のリストを尾に持つ。先読みはその尾で止まり、書く字面は前と同じ。
test(m7_write_elements_back, (L = [A, B], A = [x|L], B = [y, z|L], with_output_to(atom(T), write(L)), T == '[[x|_],[y,z|_]]'), true).
% レビュー L16。引用原子の中の '' は引用符 1 字なので、続く 2 つの引用原子の間には空白を置く。
% 演算子は後のテストに残さないよう、成功、失敗、例外のどれでも op(0, …) で外す。
quoted_op_round(Type, T, A) :-
    op(200, Type, 'x y'),
    catch((with_output_to(atom(A), writeq(T)), atom_concat(A, ' .', B), open_string(B, S), read(S, R) -> true ; R = none), E, R = error(E)),
    op(0, Type, 'x y'),
    R == T.
test(l16_infix_quoted, quoted_op_round(xfx, 'x y'('a b', 'c d'), '''a b'' ''x y'' ''c d'''), true).
test(l16_postfix_quoted, quoted_op_round(xf, 'x y'('a b'), '''a b'' ''x y'''), true).
test(l16_prefix_quoted, quoted_op_round(fy, 'x y'('a b'), '''x y'' ''a b'''), true).
test(l16_args_unchanged, (with_output_to(atom(A), writeq(f('A', ['B', 'C']))), A == 'f(''A'',[''B'',''C''])'), true).
% 0 の直後の ' は 0'c の文字コードになる（M8 の Codex レビュー 2 回目）。0 の後ろの引用原子の前には空白を置く。
test(l16_zero_quoted, quoted_op_round(xfx, 'x y'(0, a), '0 ''x y''a'), true).
% 0 だけでない数の後ろは前のまま詰めて書く。読み手は数と引用に分ける。
test(l16_number_quoted, quoted_op_round(xf, 'x y'(10), '10''x y'''), true).
test(l16_float_quoted, quoted_op_round(xf, 'x y'(1.0), '1.0''x y'''), true).
% 字面の 0 の前の . は小数点とは限らない。整数 0 を書いた場所で覚える（M8 の Codex レビュー 3 回目）。
test(l16_dots_zero_quoted, (op(100, xfx, '..'), catch((quoted_op_round(xfx, 'x y'('..'(a, 0), b), 'a..0 ''x y''b') -> R = true ; R = false), E, R = error(E)), op(0, xfx, '..'), R == true), true).
% レビュー L22（持ち主は B を選んだ、iso-notes 6.4.5）。NaN と無限大は std::to_chars の字面（macOS では符号の立った
% NaN が -nan(ind).0）でなく、SWI-Prolog と ECLiPSe の 1.5NaN、1.0Inf、-1.0Inf と書き、読み戻せる。
l22_text(Goal, T, A) :- call(Goal, T), with_output_to(atom(A), writeq(T)).
l22_nan(X) :- X is nan.
l22_neg_nan(X) :- X is -(nan).
l22_inf(X) :- X is inf.
l22_neg_inf(X) :- X is -inf.
l22_back(A, T) :- atom_concat(A, ' .', B), open_string(B, S), read(S, T).
test(l22_writeq_nan, l22_text(l22_nan, _, A), solutions([A = '1.5NaN'])).
test(l22_writeq_neg_nan, l22_text(l22_neg_nan, _, A), solutions([A = '1.5NaN'])).
test(l22_writeq_sign_neg_nan, (X is sign(-(nan)), with_output_to(atom(A), writeq(X))), solutions([A = '1.5NaN'])).
test(l22_writeq_inf, l22_text(l22_inf, _, A), solutions([A = '1.0Inf'])).
test(l22_writeq_neg_inf, l22_text(l22_neg_inf, _, A), solutions([A = '-1.0Inf'])).
test(l22_write_neg_nan, (X is -(nan), with_output_to(atom(A), write(X))), solutions([A = '1.5NaN'])).
test(l22_print_neg_nan, (X is -(nan), with_output_to(atom(A), print(X))), solutions([A = '1.5NaN'])).
test(l22_canonical_neg_inf, (X is -inf, with_output_to(atom(A), write_canonical(X))), solutions([A = '-1.0Inf'])).
test(l22_back_neg_nan, (l22_text(l22_neg_nan, _, A), l22_back(A, T), float(T), \+ T =:= T), true).
test(l22_back_inf, (l22_text(l22_inf, X, A), l22_back(A, T), T == X), true).
test(l22_back_neg_inf, (l22_text(l22_neg_inf, X, A), l22_back(A, T), T == X), true).
test(l22_back_same_term, (l22_text(l22_neg_nan, X, A), l22_back(A, T), T == X), true).
% 符号の立った NaN も - で始まらない字面なので、-(NaN) は前置演算子のまま括弧で包む。-1.5NaN は負の数と読まれる。
test(l22_minus_neg_nan, (X is -(nan), minus_round(-(X), A)), solutions([A = '- (1.5NaN)'])).
test(l22_minus_nan_back, (X is -(nan), with_output_to(atom(A), writeq(-(X))), l22_back(A, T), T = -(Y), float(Y), \+ Y =:= Y), true).
test(l22_minus_inf, (X is inf, minus_round(-(X), A)), solutions([A = '- (1.0Inf)'])).
test(l22_minus_neg_inf, (X is -inf, minus_round(-(X), A)), solutions([A = '- -1.0Inf'])).
test(l22_sub_neg_inf, (X is -inf, minus_round(1 - X, A)), solutions([A = '1- -1.0Inf'])).
test(l22_args, (X is -(nan), Y is -inf, with_output_to(atom(A), writeq(f(X, Y, [X|Y])))), solutions([A = 'f(1.5NaN,-1.0Inf,[1.5NaN|-1.0Inf])'])).
% 字面の最後が英字なので、英字の演算子や引用した名前の前でも読み手は別の字句に分ける。
test(l22_alpha_op, (X is inf, with_output_to(atom(A), writeq(X mod 2))), solutions([A = '1.0Inf mod 2'])).
test(l22_quoted_op, (X is inf, quoted_op_round(xf, 'x y'(X), A)), solutions([A = '1.0Inf''x y'''])).
% write_term の max_depth/1（iso-notes のデバッガの節の決定 A）。suite の write_term_3_123〜136 の 14 件の写し。
wd_deep(a(b(c(d(e))))).
wd_long([1,2,3,4,5]).
wd_text(T, Opts, A) :- with_output_to(atom(A), write_term(T, Opts)).
test(wd_inst, write_term(1, [max_depth(_)]), error(instantiation_error)).
test(wd_foo, write_term(1, [max_depth(foo)]), error(domain_error(write_option, max_depth(foo)))).
test(wd_neg, write_term(1, [max_depth(-1)]), error(domain_error(write_option, max_depth(-1)))).
test(wd_neg_big, write_term(1, [max_depth(-9223372036854775809)]), error(domain_error(write_option, max_depth(-9223372036854775809)))).
% 正の Big は 0 以上の整数なので、上限に切り詰めて受理する（切らないのと同じ結果になる）。
test(wd_big, (wd_deep(T), wd_text(T, [max_depth(9223372036854775808)], A)), solutions([A = 'a(b(c(d(e))))'])).
test(wd_foo_silent, with_output_to(atom(A), catch(write_term(1, [max_depth(foo)]), _, true)), solutions([A = ''])).
test(wd_zero, wd_text(1, [max_depth(0)], A), solutions([A = '1'])).
test(wd_ten, wd_text(1, [max_depth(10)], A), solutions([A = '1'])).
test(wd_deep6, (wd_deep(T), wd_text(T, [max_depth(6)], A)), solutions([A = 'a(b(c(d(e))))'])).
test(wd_list6, (wd_long(T), wd_text(T, [max_depth(6)], A)), solutions([A = '[1,2,3,4,5]'])).
test(wd_deep3, (wd_deep(T), wd_text(T, [max_depth(3)], A)), solutions([A = 'a(b(c(...)))'])).
test(wd_list3, (wd_long(T), wd_text(T, [max_depth(3)], A)), solutions([A = '[1,2,3|...]'])).
test(wd_deep1, (wd_deep(T), wd_text(T, [max_depth(1)], A)), solutions([A = 'a(...)'])).
test(wd_list1, (wd_long(T), wd_text(T, [max_depth(1)], A)), solutions([A = '[1|...]'])).
test(wd_zero_deep, (T = a(b(c(d(e(f(g(h(i(j(k(l(m)))))))))))), wd_text(T, [max_depth(0)], A)), solutions([A = 'a(b(c(d(e(f(g(h(i(j(k(l(m))))))))))))'])).
test(wd_zero_list, (T = [1,2,3,4,5,6,7,8,9,10,11,12,13], wd_text(T, [max_depth(0)], A)), solutions([A = '[1,2,3,4,5,6,7,8,9,10,11,12,13]'])).
test(wd_with_quoted, wd_text('A'(b(c)), [quoted(true), max_depth(2)], A), solutions([A = '\'A\'(b(...))'])).
% リストの要素 i は深さ d+i-1 と数えるので、先頭の要素に入れ子にしたリストは深さ 1 でも切れない。
test(wd_list_nested_first, wd_text([[[[a]]]], [max_depth(1)], A), solutions([A = '[[[[a]]]]'])).
% 循環と深さが両方当てはまるときは深さが勝つ（2026-11-18 の持ち主の決定 A）。深さの内なら循環の _ のまま。
test(wd_cyclic_list_cut, (X = [a,b|X], wd_text(X, [max_depth(2)], A)), solutions([A = '[a,b|...]'])).
test(wd_cyclic_list_within, (X = [a|X], wd_text(X, [max_depth(5)], A)), solutions([A = '[a|_]'])).
test(wd_cyclic_compound_cut, (X = f(X), wd_text(X, [max_depth(1)], A)), solutions([A = 'f(...)'])).
test(wd_cyclic_list_no_limit, (X = [a,b|X], wd_text(X, [max_depth(0)], A)), solutions([A = '[a,b|_]'])).
% 途中から巡回するリスト。巡回の始まりまで（4）と一周（3）の和が書く要素の数ちょうどなら、深さの内なので _ になる。
% spine_entry が先読みを限る数を 4 減らすと、深さ 8 の行が [p,q,r,s,a,b,c,a|...] に変わって落ちる（PR #4 の 2 度目の
% 敵対的レビュー）。
test(wd_cyclic_prefix_within, (Y = [a,b,c|Y], X = [p,q,r,s|Y], wd_text(X, [max_depth(8)], A)), solutions([A = '[p,q,r,s,a,b,c|_]'])).
test(wd_cyclic_prefix_cut, (Y = [a,b,c|Y], X = [p,q,r,s|Y], wd_text(X, [max_depth(7)], A)), solutions([A = '[p,q,r,s,a,b,c|...]'])).
% 深さで切った被演算子は ... で、数でも演算子の原子でもない。括弧の有無で隠した中身が分からないようにする
% （PR #4 の敵対的レビュー）。深さの内なら、前と同じく数と演算子の原子を括弧に入れる。
test(wd_minus_number_cut, wd_text(-(1), [max_depth(1)], A), solutions([A = '- ...'])).
test(wd_minus_atom_cut, wd_text(-(a), [max_depth(1)], A), solutions([A = '- ...'])).
test(wd_minus_number_shown, wd_text(-(1), [max_depth(2)], A), solutions([A = '- (1)'])).
test(wd_minus_left_number_cut, wd_text(-(1^2), [max_depth(2)], A), solutions([A = '- ... ^ ...'])).
test(wd_minus_left_number_shown, wd_text(-(1^2), [max_depth(3)], A), solutions([A = '- (1^2)'])).
test(wd_operator_atom_cut, wd_text(-(-), [max_depth(1)], A), solutions([A = '- ...'])).
test(wd_infix_operator_atom_cut, wd_text((-) = a, [max_depth(1)], A), solutions([A = '... = ...'])).
% ignore_ops(true) のリストも、i 番目の要素を深さ d+i-1 とみなす（演算子を使うときの [a,b|...] と同じ所で切る）。
test(wd_ignore_ops_list_cut, wd_text([a,b,c], [ignore_ops(true), max_depth(2)], A), solutions([A = '.(a,.(b,...))'])).
test(wd_ignore_ops_list_end, wd_text([a,b], [ignore_ops(true), max_depth(2)], A), solutions([A = '.(a,.(b,[]))'])).
test(wd_ignore_ops_list_tail, wd_text([a|b], [ignore_ops(true), max_depth(1)], A), solutions([A = '.(a,...)'])).
% quoted(true) と max_depth(N>0) では、原子 '...' を引用して、深さで切った字面と分ける。深さの制限が無ければ ISO の writeq。
test(wd_dots_atom_quoted, wd_text(f('...'), [quoted(true), max_depth(5)], A), solutions([A = 'f(\'...\')'])).
test(wd_dots_atom_no_limit, wd_text(f('...'), [quoted(true)], A), solutions([A = 'f(...)'])).
% max_depth(0) は制限なしなので、選択肢があっても引用しない（Muse のレビュー。選択肢の有無で決めると落ちる）。
test(wd_dots_atom_zero, wd_text(f('...'), [quoted(true), max_depth(0)], A), solutions([A = 'f(...)'])).
% レビュー H-16。同じ優先度の fy と xfy の項は右の被演算子に同じ優先度を許すので、右の端が開いている。yfx と yf の
% 左に裸で書くと、読み手が続く演算子を右の被演算子へ取り込み、別の項に読み戻した（6.3.4.2、7.10.5）。
% 書いた字面と、読み戻した項の両方を見る。演算子は行の中で定義し、cleanup で外す。
h16_ops(P) :- op(P, fy, h16fy), op(P, xfy, h16xfy), op(P, yfx, h16yfx), op(P, yf, h16yf).
h16_back(Ops, T, A, Back) :-
    setup_call_cleanup(call(Ops, 200),
                       ( with_output_to(atom(A), writeq(T)), atom_concat(A, ' .', Text),
                         open_string(Text, S), read(S, Back), close(S) ),
                       call(Ops, 0)).
test(h16_xfy_under_yfx, (h16_back(h16_ops, h16yfx(h16xfy(1, 2), 3), A, B), B == h16yfx(h16xfy(1, 2), 3)),
     solutions([A = '(1 h16xfy 2)h16yfx 3'])).
test(h16_fy_under_yf, (h16_back(h16_ops, h16yf(h16fy(a)), A, B), B == h16yf(h16fy(a))),
     solutions([A = '(h16fy a)h16yf'])).
test(h16_fy_under_yfx, (h16_back(h16_ops, h16yfx(h16fy(a), b), A, B), B == h16yfx(h16fy(a), b)),
     solutions([A = '(h16fy a)h16yfx b'])).
test(h16_xfy_under_yf, (h16_back(h16_ops, h16yf(h16xfy(a, b)), A, B), B == h16yf(h16xfy(a, b))),
     solutions([A = '(a h16xfy b)h16yf'])).
% fy が既定の + と同じ 500 のとき。h16_back が渡す 200 の代わりに 500 で定義する。
h16_ops500(P) :- ( P =:= 0 -> op(0, fy, h16fy) ; op(500, fy, h16fy) ).
test(h16_fy_under_plus, (h16_back(h16_ops500, h16fy(a) + b, A, B), B == h16fy(a) + b),
     solutions([A = '(h16fy a)+b'])).
% - の後ろが数で始まるかの判断も、括弧を付けた左の被演算子で止まる。前は括弧の無い 1 まで降りて -(...) で包んだ。
test(h16_minus_number, (h16_back(h16_ops, -(h16yfx(h16xfy(1, 2), 3)), A, B), B == -(h16yfx(h16xfy(1, 2), 3))),
     solutions([A = '- (1 h16xfy 2)h16yfx 3'])).
% 右の端が開いていない形は、今までどおり括弧を付けない。
test(h16_yf_under_xfy, (h16_back(h16_ops, h16xfy(a, h16yf(b)), A, B), B == h16xfy(a, h16yf(b))),
     solutions([A = 'a h16xfy b h16yf'])).
test(h16_yfx_under_fy, (h16_back(h16_ops, h16fy(h16yfx(a, b)), A, B), B == h16fy(h16yfx(a, b))),
     solutions([A = 'h16fy a h16yfx b'])).
test(h16_yfx_chain, (h16_back(h16_ops, h16yfx(h16yfx(a, b), c), A, B), B == h16yfx(h16yfx(a, b), c)),
     solutions([A = 'a h16yfx b h16yfx c'])).
test(h16_lower_prefix, (with_output_to(atom(A), writeq(-(a) + b))), solutions([A = '-a+b'])).
% レビュー H-19。前置と後置の演算子に定めた '.' も、quoted(true) なら引用する。裸の . は続く空白と終わりの字句に
% なるので、前は後置の a. や前置の . (-a) を書くと、読み戻すとそこで節が終わった（6.4.8、7.10.5）。
h19_back(Spec, T, A, B) :-
    setup_call_cleanup(op(100, Spec, '.'),
                       ( with_output_to(atom(A), writeq(T)), atom_concat(A, ' .', Text),
                         open_string(Text, S), read(S, B), close(S) ),
                       op(0, Spec, '.')).
test(h19_postfix_eq, (h19_back(xf, '.'(a) = b, A, B), B == ('.'(a) = b)), solutions([A = 'a\'.\'=b'])).
test(h19_postfix, (h19_back(xf, '.'(a), A, B), B == '.'(a)), solutions([A = 'a\'.\''])).
test(h19_prefix_minus, (h19_back(fy, '.'(-(a)), A, B), B == '.'(-(a))), solutions([A = '\'.\' (-a)'])).
test(h19_prefix_conj, (h19_back(fy, '.'((a, b)), A, B), B == '.'((a, b))), solutions([A = '\'.\' (a,b)'])).
test(h19_prefix_atom, (h19_back(fy, '.'(-), A, B), B == '.'(-)), solutions([A = '\'.\' (-)'])).
% quoted(false) の write は読み戻す字面ではないので、今までどおり引用しない。
test(h19_write_plain, setup_call_cleanup(op(100, xf, '.'), with_output_to(atom(A), write('.'(a))), op(0, xf, '.')),
     solutions([A = 'a.'])).
