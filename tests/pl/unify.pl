test(unify_same, (1 = 1), true).
test(unify_bind, (X = 1), solutions([X = 1])).
% レビュー L-06。新しい Y を古い X へ束縛するので、Y の値が X になる。どちらが左でも同じ。前の向きでは X の値が Y だった。
% 変数の古さはゴールの中で先に出た順なので、2 つ目は var(X) で X を先に出してから Y を左に置く。
test(unify_alias, (X = Y), solutions([Y = X])).
test(unify_alias_back, (var(X), Y = X), solutions([Y = X])).
test(unify_anon, (_ = _), true).
test(unify_share, ((X = Y, X = abc)), solutions([(X = abc, Y = abc)])).
test(unify_struct, (f(X, def) = f(def, Y)), solutions([(X = def, Y = def)])).
test(unify_mismatch, (1 = 2), fail).
test(unify_int_float, (1 = 1.0), fail).
test(unify_diff_fun, (g(X) = f(f(X))), fail).
test(unify_arity, (f(X, 1) = f(a(X))), fail).
test(unify_cycle, (X = f(X)), true).
test(unify_list_cycle, (X = [X]), true).
test(cycle_tail, (X = [a|X]), solutions([X = [a|X]])).
test(named_tail, (X = [a|Y], Y = b), solutions([(X = [a|Y], Y = b)])).
test(not_unify, (1 \= 2), true).
test(not_unify_same, (1 \= 1), fail).
test(occurs_fail, unify_with_occurs_check(Y, f(Y)), fail).
test(occurs_ok, unify_with_occurs_check(Y, f(a)), solutions([Y = f(a)])).
% 8.2.2: 共有された部分項は循環ではない。
test(occurs_dag, (X = g(a), unify_with_occurs_check(_, f(X, X))), true).
test(missing, missing(1), error(existence_error(procedure, missing/1))).
test(iso_unify_both, ((X = Y, Y = 1)), solutions([(X = 1, Y = 1)])).
test(iso_unify_list, ([a, b] = [a, b]), true).
test(iso_unify_list_tail, ([a|T] = [a, b]), solutions([T = [b]])).
test(iso_not_unify_var, (X = 1, X \= 1), fail).
test(iso_occurs_list, unify_with_occurs_check(X, [X]), fail).
undo_clause :- X = f(A, b), X \= f(1, c), var(A).
test(unify_partial_undo, undo_clause, true).
occurs_local :- unify_with_occurs_check(X, f(X)).
test(occurs_local, occurs_local, fail).
occurs_pair :- unify_with_occurs_check(f(X, Y), f(Y, g(X))).
test(occurs_pair, occurs_pair, fail).

% レビュー L3。unify_with_occurs_check は、この単一化で束縛した変数の値が循環すれば失敗する（iso-notes 8.2.2 の決定 B）。
% 前から循環している項は、何も束縛せずに一致すれば成功する。前は結果が循環していれば失敗した。
test(l3_occurs_cyclic_equal, (X = f(X), Y = f(Y), unify_with_occurs_check(X, Y)), true).
test(l3_occurs_cyclic_unfolded, (X = f(X), Y = f(f(Y)), unify_with_occurs_check(X, Y)), true).
test(l3_occurs_cyclic_mismatch, (X = f(X), Y = f(g(Y)), unify_with_occurs_check(X, Y)), fail).
test(l3_occurs_bind_beside_old, (X = f(X), unify_with_occurs_check(g(X, A), g(X, B)), A == B), true).
test(l3_occurs_bind_inside_old, (X = f(X, A), unify_with_occurs_check(X, f(X, b)), A == b), true).
test(l3_occurs_bind_to_cyclic, (X = f(X), unify_with_occurs_check(A, X)), fail).
test(l3_occurs_bind_to_cyclic_list, (X = [a|X], unify_with_occurs_check(X, [a|Y])), fail).
test(l3_occurs_var_inside_cyclic, (X = f(X, A), unify_with_occurs_check(A, X)), fail).
test(l3_occurs_new_cycle_next_to_old, (X = f(X), unify_with_occurs_check(g(X, A), g(X, h(A)))), fail).
test(l3_occurs_through_earlier_binding, (X = f(X), unify_with_occurs_check(g(X, A, B), g(X, B, f(A)))), fail).
% 同じ方程式は、どの束縛を先に作っても同じ答えになる（L3 の敵対的レビュー A1）。
test(l3_occurs_order_left, (X = f(X), unify_with_occurs_check(g(A, A), g(X, f(A)))), fail).
test(l3_occurs_order_right, (X = f(X), unify_with_occurs_check(g(A, A), g(f(A), X))), fail).
% 8.2.4.4 subsumes_term/2（Cor.2）。Examples は tests/conformance/logtalk/prolog/predicates/subsumes_term_2 の
% iso_subsumes_term_2_01..06 にある規格の行を写した。
test(iso_subsumes_atom, subsumes_term(a, a), true).
test(iso_subsumes_general, subsumes_term(f(X, Y), f(Z, Z)), true).
test(iso_subsumes_specific, subsumes_term(f(Z, Z), f(X, Y)), fail).
test(iso_subsumes_occurs, subsumes_term(g(X), g(f(X))), fail).
test(iso_subsumes_var_occurs, subsumes_term(X, f(X)), fail).
test(iso_subsumes_chain, (subsumes_term(X, Y), subsumes_term(Y, f(X))), true).
test(subsumes_no_binding, (subsumes_term(f(X), f(Y)), var(X), var(Y), X \== Y), true).
test(subsumes_no_binding_general, (subsumes_term(X, a), var(X)), true).
% 変数が最後の選択点より新しい場合も、成功して束縛を残してはならない。
test(subsumes_no_binding_fresh, (copy_term(_, X), subsumes_term(X, a), var(X)), true).
test(subsumes_no_binding_fresh_pair, (copy_term(_-_, X-Y), subsumes_term(X, Y), X \== Y), true).
% レビュー L-06。単一化は新しい変数を古い変数へ束縛するので、General の変数が Specific の変数より古くても新しくても
% 答えは同じでなければならない。copy_term/2 で作る順を決める。
test(l06_subsumes_general_older, (copy_term(_, G), copy_term(_, S), subsumes_term(G, S), var(S)), true).
test(l06_subsumes_general_newer, (copy_term(_, S), copy_term(_, G), subsumes_term(G, S), var(S)), true).
test(l06_subsumes_query_order, subsumes_term(f(Z), f(X)), true).
test(l06_subsumes_shared_older, (copy_term(_, Z), copy_term(_-_, X-Y), subsumes_term(f(Z, Z), f(X, Y))), fail).
test(l06_subsumes_shared_newer, (copy_term(_-_, X-Y), copy_term(_, Z), subsumes_term(f(Z, Z), f(X, Y))), fail).
test(l06_subsumes_general_pair_older, (copy_term(_-_, X-Y), copy_term(_, Z), subsumes_term(f(X, Y), f(Z, Z))), true).
test(l06_subsumes_general_pair_newer, (copy_term(_, Z), copy_term(_-_, X-Y), subsumes_term(f(X, Y), f(Z, Z))), true).
% 循環した項は iso-notes 8.2.4 の決定 B（既定の単一化で判る）。
test(subsumes_cyclic_specific, (X = f(X), subsumes_term(_, X)), true).
test(subsumes_cyclic_in_arg, (X = f(X), subsumes_term(f(_), f(X))), true).
test(subsumes_cyclic_general, (X = f(X), subsumes_term(X, _)), fail).
test(subsumes_cyclic_both, (X = f(X), Y = f(Y), subsumes_term(X, Y)), true).
test(subsumes_alias_then_cycle, subsumes_term(f(V, V), f(W, g(W))), fail).

% Wave 3 Task 9（BUG-06 検証）。ISO 8.2.4.1 は Specific θ = Specific（Specific の変数を変えないこと）を要求する。
% General と Specific が変数を共有し位置が異なる場合は必ず失敗し、変数は未束縛・別個のまま残る。
test(subsumes_shared_swap, (\+ subsumes_term(f(X, Y), f(Y, X)), var(X), var(Y), X \== Y), true).
test(subsumes_shared_swap_compound, (\+ subsumes_term(f(X, Y), f(g(Y), X)), var(X), var(Y), X \== Y), true).
test(subsumes_shared_cycle3,
     (\+ subsumes_term(a(X, Y, Z), a(Z, X, Y)), var(X), var(Y), var(Z), X \== Y, Y \== Z, X \== Z), true).
test(subsumes_shared_diff_pos,
     (\+ subsumes_term(f(A, B), f(B, C)), var(A), var(B), var(C), A \== B, B \== C, A \== C), true).
test(subsumes_shared_expand, (\+ subsumes_term(f(X, X), f(X, Y)), var(X), var(Y), X \== Y), true).
% 共有変数が Specific 側を動かさずに General 側だけの代入で一致できる場合は成功し、束縛を残さない。
test(subsumes_shared_same_pos,
     (subsumes_term(f(A, B), f(C, B)), var(A), var(B), var(C), A \== B, B \== C, A \== C), true).
test(subsumes_shared_collapse_x_older,
     (copy_term(_, X), copy_term(_, Y), subsumes_term(f(X, Y), f(X, X)), var(X), var(Y), X \== Y), true).
test(subsumes_shared_collapse_y_older,
     (copy_term(_, Y), copy_term(_, X), subsumes_term(f(X, Y), f(X, X)), var(X), var(Y), X \== Y), true).
test(subsumes_shared_collapse_rev, (subsumes_term(f(Y, X), f(X, X)), var(X), var(Y), X \== Y), true).
test(subsumes_shared_nested, (subsumes_term(f(A, B), f(A, f(A))), var(A), var(B), A \== B), true).
test(subsumes_shared_nested_fail, (\+ subsumes_term(f(A, B), f(A, f(B))), var(A), var(B), A \== B), true).
% 循環項と共有変数の組み合わせ（iso-notes 8.2.4）。
test(subsumes_cyclic_shared_ok, (X = f(X, A), subsumes_term(f(B, A), X), var(A), var(B), A \== B), true).
test(subsumes_cyclic_shared_fail, (X = f(X, A), \+ subsumes_term(f(A, B), X), var(A), var(B), A \== B), true).
test(subsumes_cyclic_shared_unfold_fail, (X = f(X, A), \+ subsumes_term(X, f(X, b)), var(A)), true).
test(subsumes_cyclic_general_acyclic_fail,
     (A = f(A, B), \+ subsumes_term(A, f(C, D)), var(B), var(C), var(D)), true).
