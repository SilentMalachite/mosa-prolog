% フェーズ6 Task 4。mosac が頭部と連言を C++ に訳す述語の素材。今はインタプリタで流す。
% Task 11 から mosatest --diff でも流し、生成コードとインタプリタの答えを比べる。
% 変数どうしの標準順序は番地で決まるので、節の変数を作る順と束ねる向きも答えに出る（計画の Review Focus 1）。
:- use_module(library(lists)).

% 事実
color(red).
color(green).
color(blue).

% 規則（頭部の変数どうしの単一化を含む）
app([], L, L).
app([H|T], L, [H|R]) :- app(T, L, R).

% 深さのある構造
shape(box(size(2, 3), at(point(0, 0), [corner(a), corner(b)]))).

% 浮動小数
ratio(half, 0.5).
ratio(quarter, 0.25).

% 負の整数。2 つ目は即値の範囲（61 ビット）の外で、箱の整数になる
offset(left, -3).
offset(far, -1152921504606846977).

% 日本語の原子の頭部
親(太郎, 花子).
親(花子, 次郎).
祖父母(X, Z) :- 親(X, Y), 親(Y, Z).

% 節の変数はスロットの順に作る。スロットは本体から振るので L、B、A の順で、B が A より古い
mk(L) :- L = [B, A], g(A), g(B).
% 頭部だけに出る変数もスロットは本体の後。A が 0、B が 1 なので A が古い
mk_head([B, A]) :- g(A), g(B).
g(_).
% CR-05。同じ引数なら最初の照合で作った変数より、次の照合の Z が古い。
shared_head(f(_, X), f(Z, _)) :- Z @< X.

% レビュー L20。生成コードは is/2 と比較を rt::arith_is と rt::arith_compare で評価する。循環する式はどちらも
% resource_error(cyclic_term) を投げる。
l20_eval(X, Y) :- Y is X.
l20_less(X) :- X < 0.

test(native_fact, color(green), true).
test(native_fact_all, color(C), solutions([C = red, C = green, C = blue])).
test(native_fact_none, color(black), fail).
test(native_rule, app([1, 2], [3], L), solutions([L = [1, 2, 3]])).
test(native_rule_split, app(X, Y, [1, 2]),
     solutions([(X = [], Y = [1, 2]), (X = [1], Y = [2]), (X = [1, 2], Y = [])])).
test(native_deep, shape(box(size(W, H), at(point(0, Y), [_, corner(C)]))),
     solutions([(W = 2, H = 3, Y = 0, C = b)])).
test(native_deep_build, (shape(S), S == box(size(2, 3), at(point(0, 0), [corner(a), corner(b)]))), true).
test(native_deep_mismatch, shape(box(size(2, 4), _)), fail).
test(native_float, ratio(half, R), solutions([R = 0.5])).
test(native_float_match, ratio(N, 0.25), solutions([N = quarter])).
test(native_float_int, ratio(_, 1), fail).
test(native_negative, offset(left, V), solutions([V = -3])).
test(native_negative_box, offset(D, -1152921504606846977), solutions([D = far])).
test(native_japanese, 親(太郎, Who), solutions([Who = 花子])).
test(native_japanese_rule, 祖父母(G, 次郎), solutions([G = 太郎])).
% フェーズ6 Task 7。制御構文を生成コードで動かす。構文ごとに 1 件。
% カット。節の境界まで切るので、2 つ目の節の ! は 3 つ目の節の候補を捨てる
cutc(first).
cutc(X) :- !, X = second.
cutc(third).
% 呼び出しのあとのカット。再開の状態では境界が継続枠から来る
first_color(C) :- color(C), !.

test(native_cut, cutc(X), solutions([X = first, X = second])).
test(native_cut_third, cutc(third), fail).
test(native_cut_after_call, first_color(C), solutions([C = red])).

% 選言。両方の枝が節の変数を使い、枝のあとのゴールへ続く
either(X, Y) :- (X = a ; X = b), Y = X.
% 枝の中のカットは節の境界まで切る（透明）。else の枝も 2 つ目の節も捨てる
or_cut(X) :- (X = 1, ! ; X = 2).
or_cut(3).
% 呼び出しで終わらない枝（true）は、構文のあとのゴールへ直に続く
or_true(X) :- (X = 1 ; true), X = 2.

test(native_or, either(X, Y), solutions([(X = a, Y = a), (X = b, Y = b)])).
test(native_or_cut, or_cut(X), solutions([X = 1])).
test(native_or_true, or_true(X), solutions([X = 2])).

% if-then-else。入れ子の else も 1 つの状態の列になる
sign(X, S) :- (X > 0 -> S = positive ; X < 0 -> S = negative ; S = zero).
% 条件は最初の解で確定し、条件の選択点は捨てる
pick_first(X) :- (color(X) -> true ; X = none).
% 条件の中のカットは条件に閉じる。外の選択点（X の選言）は残る
ite_local(X, Y) :- (X = 1 ; X = 2), ((Y = a, ! ; Y = b) -> true ; true).
% then の中のカットは節の境界まで切る。2 つ目の節を捨てる
then_cut(X) :- (true -> X = 1, ! ; true).
then_cut(2).
% else の無い -> は条件が失敗すれば失敗する
only_then(X, Y) :- (X = 1 -> Y = one).

test(native_ite, sign(5, S), solutions([S = positive])).
test(native_ite_nested, sign(-5, S), solutions([S = negative])).
test(native_ite_else, sign(0, S), solutions([S = zero])).
test(native_ite_commit, findall(X, pick_first(X), L), solutions([L = [red]])).
test(native_ite_cond_cut, findall(X-Y, ite_local(X, Y), L), solutions([L = [1-a, 2-a]])).
test(native_ite_then_cut, findall(X, then_cut(X), L), solutions([L = [1]])).
test(native_if_then, only_then(1, Y), solutions([Y = one])).
test(native_if_then_fail, only_then(2, _), fail).

% ソフトカット。条件の解をすべて残し、else は条件が一度も成功しなかったときだけ動く
soft_all(X) :- (color(X) *-> true ; X = none).
soft_none(X) :- (fail *-> X = yes ; X = none).
% else の無い *->
soft_only(X) :- (color(X) *-> X \== green).

test(native_soft, findall(X, soft_all(X), L), solutions([L = [red, green, blue]])).
test(native_soft_else, soft_none(X), solutions([X = none])).
test(native_soft_bare, findall(X, soft_only(X), L), solutions([L = [red, blue]])).

% 否定。中のゴールが成功すれば失敗し、失敗すれば束縛を残さず続く
not_color(X) :- \+ color(X).
not_bound(Y) :- \+ (X = 1, X = 2), Y = ok.
% 中のカットは否定に閉じる。外の選択点（X の選言）は残る
not_cut(X) :- (X = 1 ; X = 2), \+ (color(_), !, fail).
% 二重否定は束縛を残さない
not_twice(X) :- \+ \+ color(X).
% 中が変数なら呼び出しのときに決まる。組み込みの \+/1 に任せる
not_var(G) :- \+ G.

test(native_not, not_color(black), true).
test(native_not_fail, not_color(red), fail).
test(native_not_unbind, not_bound(Y), solutions([Y = ok])).
test(native_not_cut, findall(X, not_cut(X), L), solutions([L = [1, 2]])).
test(native_not_twice, (not_twice(X), var(X)), true).
test(native_not_var, not_var(color(black)), true).
test(native_not_var_fail, not_var(color(red)), fail).
test(native_not_var_inst, not_var(_), error(instantiation_error)).

% 変数のゴール。call/1 と同じで、中のカットは呼び出しに閉じ、外の選択点は残る（7.8.3）
apply_goal(G) :- G.
apply_cut(X, G) :- (X = 1 ; X = 2), G.
apply_then(G, Y) :- G, Y = done.
% call/N は余分の引数を足して呼ぶ組み込み
call_extra(X) :- call(color, X).
% リストのゴールは '.'/2。定義が無いので存在エラー
load_list(F) :- [F].

test(native_var_goal, apply_goal(color(C)), solutions([C = red, C = green, C = blue])).
test(native_var_goal_cut, findall(X, apply_cut(X, !), L), solutions([L = [1, 2]])).
test(native_var_goal_then, apply_then(true, Y), solutions([Y = done])).
test(native_var_goal_inst, apply_goal(_), error(instantiation_error)).
test(native_var_goal_type, apply_goal(3), error(type_error(callable, 3))).
test(native_call_extra, call_extra(X), solutions([X = red, X = green, X = blue])).
test(native_list_goal, load_list(x), error(existence_error(procedure, '.'/2))).

% throw/1。ボールは投げるときの項。変数なら instantiation_error
throw_ball(B) :- throw(B).
throw_after(X) :- X = 1, throw(got(X)).
% 条件が呼び出し無しに throw で終わる構文は、その throw と同じ
throw_cond(X) :- (throw(cond) -> X = 1 ; X = 2).

test(native_throw, throw_ball(oops), ball(oops)).
test(native_throw_inst, throw_ball(_), error(instantiation_error)).
test(native_throw_after, throw_after(_), ball(got(1))).
test(native_throw_cond, throw_cond(_), ball(cond)).

% catch/3。ゴールの例外を捕らえ、ボールが合えば回復ゴールへ、合わなければ外へ
catch_it(G, R) :- catch(G, E, R = caught(E)).
catch_pass(X) :- catch(throw(inner), outer, X = no).
% 抜けた catch は例外を捕らえない。ゴールの選択点へ戻ればまた有効になる
catch_after(X) :- catch(color(X), _, X = recovered), throw(late).
catch_rearm(X) :- catch((color(X) ; throw(exhausted)), exhausted, X = none), X \== red, X \== green, X \== blue.
% 回復ゴールの中のカットは回復ゴールに閉じる。外の選択点（X の選言）は残る
catch_recover_cut(X) :- (X = 1 ; X = 2), catch(throw(t), t, !), X = 2.
% ボールは投げるときに写され、ゴールの束縛は戻る
catch_copy(X, Z) :- catch((X = 1, throw(b(X))), b(Z), true).
% ゴールの中のカットは catch に閉じる
catch_goal_cut(X) :- (X = 1 ; X = 2), catch(!, _, true).

test(native_catch, catch_it(throw(oops), R), solutions([R = caught(oops)])).
test(native_catch_ok, findall(C, catch_it(color(C), _), L), solutions([L = [red, green, blue]])).
test(native_catch_pass, catch_pass(_), ball(inner)).
test(native_catch_after, catch_after(_), ball(late)).
test(native_catch_rearm, catch_rearm(X), solutions([X = none])).
test(native_catch_recover_cut, findall(X, catch_recover_cut(X), L), solutions([L = [2]])).
test(native_catch_copy, (catch_copy(X, Z), var(X)), solutions([Z = 1])).
test(native_catch_goal_cut, findall(X, catch_goal_cut(X), L), solutions([L = [1, 2]])).

% M:G。M が読み込み済みなら G をその文脈で並べる。公開していない述語も呼べ、カットは透明
:- consult('modules/native_mod.pl').
qualified(X) :- native_mod:hidden(X).
qualified_export(X) :- native_mod:exported_color(X).
qualified_cut(X) :- (native_mod:(hidden(X), !) ; X = other).
% M か G が変数なら呼び出しのときに決まる。組み込みの :/2 に任せる
qualified_var(M, G) :- M:G.
% 無いモジュールは呼び出しのときの存在エラー。M を字面で書くと mosac が未定義の呼び出しとして止めるので、変数で渡す
qualified_missing(X) :- M = no_such_module, M:hidden(X).

test(native_qualified, qualified(X), solutions([X = secret])).
test(native_qualified_export, qualified_export(X), solutions([X = red, X = green, X = blue])).
test(native_qualified_cut, findall(X, qualified_cut(X), L), solutions([L = [secret]])).
test(native_qualified_var, qualified_var(native_mod, hidden(X)), solutions([X = secret])).
test(native_qualified_var_inst, qualified_var(_, true), error(instantiation_error)).
test(native_qualified_missing, qualified_missing(_), error(existence_error(module, no_such_module))).

% meta_predicate。限定する引数は呼び手の文脈モジュールで M: に包んでから頭部に渡す（enter_clause と同じ）
:- use_module('modules/native_meta.pl').

test(native_meta_user, keep_goal(foo, Q), solutions([Q = user:foo])).
test(native_meta_inside, kept_inside(Q), solutions([Q = native_meta:foo])).
test(native_meta_already, keep_goal(other:foo, Q), solutions([Q = other:foo])).
test(native_meta_qualified_call, native_meta:keep_goal(foo, Q), solutions([Q = native_meta:foo])).
test(native_meta_call, call_kept(color(C)), solutions([C = red, C = green, C = blue])).
% レビュー H-13。^ の引数は鎖の内側のゴールだけを包むので、包む述語から呼ぶ bagof/3 と setof/3 も鎖を外せる。前は
% user:(Y^G) と外を包み、bagof/3 が ^/2 を呼んで existence_error(procedure, (^)/2) になった。
test(native_meta_caret, (keep_caret(Y^foo(Y), Q), Q = (V^(M:G)), V == Y, M == user, G == foo(Y)), true).
test(native_meta_caret_two,
     (keep_caret(A^B^foo(A, B), Q), Q = (A1^(B1^(user:G))), A1 == A, B1 == B, G == foo(A, B)), true).
test(native_meta_caret_already, (keep_caret(Y^other:foo(Y), Q), Q == Y^other:foo(Y)), true).
test(native_meta_caret_plain, keep_caret(foo, Q), solutions([Q = user:foo])).
test(native_meta_bagof, h13_bagof(C, Y^(color(C), Y = 1), L), solutions([L = [red, green, blue]])).
test(native_meta_setof, h13_setof(C, Y^(color(C), Y = 1), L), solutions([L = [blue, green, red]])).
test(native_meta_bagof_free, h13_bagof(C, (color(C), Y = 1), L), solutions([(Y = 1, L = [red, green, blue])])).
% 巡回する ^ の鎖は包まずに渡し、bagof/3 がふつうと同じく resource_error(cyclic_term) を出す（iso-notes 7.3.3）。
test(native_meta_caret_cycle,
     (G = _^G, catch(h13_bagof(_, G, _), error(E, _), true), E == resource_error(cyclic_term)), true).

% is/2 と算術比較。組み込みの C++ を直に呼び、同じ関数で続きを進める。誤りは組み込みと同じ文脈で投げる
inc(X, Y) :- Y is X + 1.
between3(X) :- X >= 1, X =< 3, X =\= 2.
cmp(lt, X, Y) :- X < Y.
cmp(le, X, Y) :- X =< Y.
cmp(gt, X, Y) :- X > Y.
cmp(ge, X, Y) :- X >= Y.
cmp(eq, X, Y) :- X =:= Y.
cmp(ne, X, Y) :- X =\= Y.
% 非末尾の再帰。1 段は節の変数のセル（3 語）、継続枠（5 + 変数 2 語）、len の呼び出し枠（4 + 2 語）、M + 1 の項（3 語）
% で 19 語、length/2 のリストが要素ごとに 3 語。深さ 1<<15 なら 22 * 32768 = 720896 語で、ヒープの初期の確保 1<<20 語に収まる
len([], 0).
len([_|T], N) :- len(T, M), N is M + 1.
deep_len(N) :- length(L, 32768), len(L, N).

test(native_is, inc(1, Y), solutions([Y = 2])).
test(native_is_float, inc(1.5, Y), solutions([Y = 2.5])).
test(native_is_inst, inc(_, _), error(instantiation_error)).
test(native_is_evaluable, inc(foo, _), error(type_error(evaluable, foo/0))).
test(native_is_mismatch, inc(1, 3), fail).
test(native_compare, between3(3), true).
test(native_compare_ne, between3(2), fail).
test(native_compare_lt, between3(0), fail).
test(native_compare_inst, between3(_), error(instantiation_error)).
test(native_compare_ops, findall(Op, cmp(Op, 1, 2), L), solutions([L = [lt, le, ne]])).
test(native_compare_ops_eq, findall(Op, cmp(Op, 2, 2.0), L), solutions([L = [le, ge, eq]])).
test(native_deep_recursion, deep_len(N), solutions([N = 32768])).

test(native_var_order, (mk(L), msort(L, S), S == L), true).
test(native_var_order_head, (mk_head(L), msort(L, S), S == L), fail).
% 両方が未束縛なら、どちらが左でも新しい変数を古い変数へ束縛する（レビュー L-06）。代表は X で、間にある W より古い。
% 前は頭部の 2 つ目の H で節の側（第1引数から得た X）が左なので X が Y を指し、代表は Y で W より新しかった。
test(native_var_head, (T = t(X, W, Y), app([X], [], [Y]), X @< W, T = t(_, _, _)), true).
test(native_var_head_back, (T = t(X, W, Y), app([Y], [], [X]), X @< W, T = t(_, _, _)), true).
test(native_var_shared_head, shared_head(A, A), true).
test(native_l20_is_cyclic, (X = X+1, l20_eval(X, _)), error(resource_error(cyclic_term))).
test(native_l20_compare_cyclic, (X = 1+X, l20_less(X)), error(resource_error(cyclic_term))).
test(native_l20_is_plain, l20_eval(1+2, Y), solutions([Y = 3])).

% レビュー H-05。指令の中の読み直し（:- consult(F), true. は外の走査を脇に置いて動く）は、脇に置いた生成関数の
% 選択点がまだ試す古い節を残す（7.5.4、レビュー M19）。本体に halt のある節は、生成コードが rt::interpret_clause で
% インタプリタの節に入る。前は古い節を消し、やり直しが新しい定義の同じ位置の節を動かすか（[1, 20, 3]、[1, 30, 4]）、
% その位置に節が無くて黙って失敗した（[1, 2]、[1, 2, 3]）。読み込みが失敗して戻した定義の節は、元の節として入る。
h05_write(Path, Text) :- open(Path, write, S), write(S, Text), close(S).
h05_reload(Name, Text) :-
    atom_concat('tests/tmp/h05_', Name, Base),
    atom_concat(Base, '_new.pl', New),
    atom_concat(Base, '_dir.pl', Dir),
    h05_write(New, Text),
    atom_concat(':- consult(\'', New, Head),
    atom_concat(Head, '\'), true.\n', Directive),
    h05_write(Dir, Directive),
    consult(Dir).
% 1 で読み直し、残りの答えを集める。読み込みの失敗は L2 が示すので、ここでは答えを落とさない。
h05_run(Goal, X, Name, Text, L) :-
    findall(X, (call(Goal), (X =:= 1 -> (h05_reload(Name, Text) -> true ; true) ; true)), L).
h05_mid(1).
h05_mid(2) :- ( fail -> halt ; true ).
h05_mid(3).
h05_last(1).
h05_last(2).
h05_last(3) :- ( fail -> halt ; true ).
h05_key(a, 1).
h05_key(b, 2).
h05_key(a, 3) :- ( fail -> halt ; true ).
h05_key(a, 4).
h05_two(1).
h05_two(2).
h05_two(3).
h05_two(4) :- ( fail -> halt ; true ).
h05_back(1).
h05_back(2) :- ( fail -> halt ; true ).
h05_back(3).

test(native_h05_middle,
     (h05_run(h05_mid(X), X, mid, 'h05_mid(10).\nh05_mid(20).\nh05_mid(30).\n', L), findall(Y, h05_mid(Y), L2)),
     solutions([(L = [1, 2, 3], L2 = [10, 20, 30])])).
test(native_h05_fewer,
     (h05_run(h05_last(X), X, last, 'h05_last(10).\n', L), findall(Y, h05_last(Y), L2)),
     solutions([(L = [1, 2, 3], L2 = [10])])).
test(native_h05_key,
     (h05_run(h05_key(a, X), X, key, 'h05_key(a, 10).\nh05_key(a, 20).\nh05_key(a, 30).\nh05_key(a, 40).\n', L),
      findall(Y, h05_key(a, Y), L2)),
     solutions([(L = [1, 3, 4], L2 = [10, 20, 30, 40])])).
% 2 で 2 度目を読み直す。2 度目の置き換えも、1 度目の前からの選択点が試す節を残す。
test(native_h05_twice,
     (findall(X, (h05_two(X), (X =:= 1 -> h05_reload(two_a, 'h05_two(10).\n')
                              ; X =:= 2 -> h05_reload(two_b, 'h05_two(20).\nh05_two(30).\n')
                              ; true)), L),
      findall(Y, h05_two(Y), L2)),
     solutions([(L = [1, 2, 3, 4], L2 = [20, 30])])).
% 組込の述語の節で読み込みが失敗し、置き換えた定義を戻す。
test(native_h05_rollback,
     (h05_run(h05_back(X), X, back, 'h05_back(10).\natom_length(_, 9).\n', L), findall(Y, h05_back(Y), L2)),
     solutions([(L = [1, 2, 3], L2 = [1, 2, 3])])).
% 読み直した直後に、外の選択点が開いたまま新しい定義を呼ぶ。インタプリタの呼び出しは、記録した選択点がまだ届く
% 古い節を消さない（purge_static）。
h05_live(1).
h05_live(2) :- ( fail -> halt ; true ).
h05_live(3).
test(native_h05_call_new,
     (findall(X-N, (h05_live(X),
                    (X =:= 1 -> (h05_reload(live, 'h05_live(10).\nh05_live(20).\nh05_live(30).\n') -> true ; true),
                                findall(Z, h05_live(Z), N)
                    ; N = [])), L)),
     solutions([L = [1-[10, 20, 30], 2-[], 3-[]]])).

% 別名を持たない native_meta の文脈から user の別名 ha_alias を既定の取り込みの連鎖で呼び、選択点を開いたまま
% h05_alias:ha/1 を読み直す。選択点のゴール枠の名前が ha_alias でも古い節を残す（ADR 0031 の clause_alternative）。
:- use_module('modules/h05_alias.pl', [ha/1 as ha_alias]).
test(native_h05_alias_chain,
     (h05_run((M = native_meta, M:ha_alias(X)), X, alias, 'h05_alias:ha(10).\n', L), findall(Y, h05_alias:ha(Y), L2)),
     solutions([(L = [1, 2, 3], L2 = [10])])).
% 選択点作成後に default_import を assertz でシャドーイングしても、再読み込み時に古い節を残す（7.5.4、ADR 0031）。
h05_shad(1).
h05_shad(2) :- ( fail -> halt ; true ).
h05_shad(3).
test(native_h05_shadow_assert,
     (findall(X, ((M = native_meta, M:h05_shad(X)),
                  (X =:= 1 -> assertz(native_meta:h05_shad(99)),
                              (h05_reload(shad, 'h05_shad(10).\n') -> true ; true)
                  ; true)), L),
      findall(Y, h05_shad(Y), L2),
      findall(Z, native_meta:h05_shad(Z), L3)),
     solutions([(L = [1, 2, 3], L2 = [10], L3 = [99])])).

% 算術 61bit ファストパスとフォールバック、および基本組み込み述語インライン化の検査
nat_add(A, B, R) :- R is A + B.
nat_sub(A, B, R) :- R is A - B.
nat_mul(A, B, R) :- R is A * B.
nat_quot(A, B, R) :- R is A // B.
nat_mod(A, B, R) :- R is A mod B.
nat_rem(A, B, R) :- R is A rem B.
nat_uplus(A, R) :- R is +A.
nat_neg(A, R) :- R is -A.
nat_lit_cmp_ok :- 1 < 2.
nat_lit_cmp_fail :- 2 < 1.
nat_mixed_float(A, R) :- R is A + 0.5.
nat_eq_float(A) :- A =:= 1.0.
nat_left_lit(A) :- 3 is A + 1.
nat_left_atom(A) :- foo is A + 1.
nat_left_anon(A) :- _ is A + 1.
nat_div0_then_inst(B, R) :- R is (1 // 0) + B.
nat_inst_then_div0(A, R) :- R is A + (1 // 0).
nat_inline_eq(X, Y) :- X = Y.
nat_inline_true :- true.
nat_var(X) :- var(X).
nat_nonvar(X) :- nonvar(X).
nat_atom(X) :- atom(X).
nat_integer(X) :- integer(X).
nat_float(X) :- float(X).
nat_number(X) :- number(X).
nat_atomic(X) :- atomic(X).
nat_compound(X) :- compound(X).
nat_scc_note(Key, X) :- ( var(X) -> nb_setval(Key, unbound) ; nb_setval(Key, X) ).
nat_scc_cut_eq(X) :- setup_call_cleanup(true, (Z = 1 ; Z = 2), nat_scc_note(nat_scc_u, X)), !, X = Z.
nat_scc_commit_eq(X) :- ( setup_call_cleanup(true, (Z = 1 ; Z = 2), nat_scc_note(nat_scc_cu, X)) -> X = Z ; X = none ).
nat_scc_cut_type(X, R) :- setup_call_cleanup(true, (true ; true), X = clean), !, ( nat_nonvar(X) -> R = bound ; R = var ).
nat_scc_commit_type(X, R) :- ( setup_call_cleanup(true, (true ; true), X = clean) -> ( nat_var(X) -> R = var ; R = bound ) ; R = else ).
nat_scc_cut_arith(X, Y) :- setup_call_cleanup(true, (true ; true), X = 10), !, Y is X + 1.
nat_scc_commit_arith(X, Y) :- ( setup_call_cleanup(true, (true ; true), X = 10) -> Y is X + 1 ; Y = 0 ).

% 61bit 境界値（kSmallMin = -1152921504606846976, kSmallMax = 1152921504606846975）
test(nat_fast_add_max_0, nat_add(1152921504606846975, 0, R), solutions([R = 1152921504606846975])).
test(nat_fast_add_max_1, (nat_add(1152921504606846975, 1, R), R == 1152921504606846976), true).
test(nat_fast_sub_min_0, nat_sub(-1152921504606846976, 0, R), solutions([R = -1152921504606846976])).
test(nat_fast_sub_min_1, (nat_sub(-1152921504606846976, 1, R), R == -1152921504606846977), true).
test(nat_fast_neg_min, (nat_neg(-1152921504606846976, R), R == 1152921504606846976), true).
test(nat_fast_neg_max, nat_neg(1152921504606846975, R), solutions([R = -1152921504606846975])).
test(nat_fast_uplus, nat_uplus(42, R), solutions([R = 42])).
test(nat_fast_quot_min_neg1, (nat_quot(-1152921504606846976, -1, R), R == 1152921504606846976), true).
test(nat_fast_mul_30_ok, nat_mul(1073741823, 1073741823, R), solutions([R = 1152921502459363329])).
test(nat_fast_mul_30_over, (nat_mul(1073741824, 1073741824, R), R == 1152921504606846976), true).
test(nat_fast_mul_min_exact, nat_mul(-1073741824, 1073741824, R), solutions([R = -1152921504606846976])).
test(nat_fast_mul_61_over, (nat_mul(-1073741824, 1073741825, R), R == -1152921505680588800), true).
test(nat_fast_mul_big, (nat_mul(1152921504606846975, 1152921504606846975, R), R == 1329227995784915870597964051066650625), true).
test(nat_fast_mul_zero_min, nat_mul(0, -1152921504606846976, R), solutions([R = 0])).

% 負数 4 象限の //, mod, rem
test(nat_fast_quot_4q, (nat_quot(7, 3, A), nat_quot(-7, 3, B), nat_quot(7, -3, C), nat_quot(-7, -3, D)),
     solutions([(A = 2, B = -2, C = -2, D = 2)])).
test(nat_fast_mod_4q, (nat_mod(7, 3, A), nat_mod(-7, 3, B), nat_mod(7, -3, C), nat_mod(-7, -3, D)),
     solutions([(A = 1, B = 2, C = -2, D = -1)])).
test(nat_fast_rem_4q, (nat_rem(7, 3, A), nat_rem(-7, 3, B), nat_rem(7, -3, C), nat_rem(-7, -3, D)),
     solutions([(A = 1, B = -1, C = 1, D = -1)])).
test(nat_fast_mod_rem_exact, (nat_mod(-6, 3, A), nat_mod(6, -3, B), nat_rem(-6, 3, C), nat_rem(6, -3, D)),
     solutions([(A = 0, B = 0, C = 0, D = 0)])).
test(nat_fast_mod_rem_min_neg1, (nat_mod(-1152921504606846976, -1, A), nat_rem(-1152921504606846976, -1, B)),
     solutions([(A = 0, B = 0)])).

% フォールバック一致（エラー・浮動小数・複合式変数・左辺形状・定数比較）
test(nat_fast_quot_zero, nat_quot(1, 0, _), error(evaluation_error(zero_divisor))).
test(nat_fast_mod_zero, nat_mod(1, 0, _), error(evaluation_error(zero_divisor))).
test(nat_fast_rem_zero, nat_rem(1, 0, _), error(evaluation_error(zero_divisor))).
test(nat_fast_add_inst, nat_add(_, 1, _), error(instantiation_error)).
test(nat_fast_div0_before_inst, nat_div0_then_inst(_, _), error(evaluation_error(zero_divisor))).
test(nat_fast_inst_before_div0, nat_inst_then_div0(_, _), error(instantiation_error)).
test(nat_fast_float_var, nat_add(1, 1.5, R), solutions([R = 2.5])).
test(nat_fast_float_expr, nat_mixed_float(1, R), solutions([R = 1.5])).
test(nat_fast_eq_float, nat_eq_float(1), true).
test(nat_fast_expr_in_var, nat_mul(1+1, 3, R), solutions([R = 6])).
test(nat_fast_left_lit_ok, nat_left_lit(2), true).
test(nat_fast_left_lit_fail, nat_left_lit(1), fail).
test(nat_fast_left_atom_fail, nat_left_atom(1), fail).
test(nat_fast_left_anon_ok, nat_left_anon(1), true).
test(nat_fast_lit_cmp_ok, nat_lit_cmp_ok, true).
test(nat_fast_lit_cmp_fail, nat_lit_cmp_fail, fail).
test(nat_fast_cmp_float_var, (cmp(lt, 1, 1.5), cmp(eq, 2, 2.0), cmp(gt, 1152921504606846976, 1152921504606846975)), true).

% インライン =/2・true/0・単項型判定 8 種
test(nat_inline_true, nat_inline_true, true).
test(nat_inline_eq_var, (nat_inline_eq(X, Y), X == Y), true).
test(nat_inline_eq_struct, (nat_inline_eq(f(A, 1), f(a, B)), A == a, B == 1), true).
test(nat_inline_eq_fail, nat_inline_eq(1, 2), fail).
test(nat_inline_eq_signed_zero_fail, nat_inline_eq(0.0, -0.0), fail).
test(nat_inline_eq_zero_ok, nat_inline_eq(0.0, 0.0), true).
test(nat_inline_var, (nat_var(_), \+ nat_var(1)), true).
test(nat_inline_nonvar, (nat_nonvar([]), \+ nat_nonvar(_)), true).
test(nat_inline_atom, (nat_atom(foo), nat_atom([]), \+ nat_atom(1), \+ nat_atom(_)), true).
test(nat_inline_integer, (nat_integer(1), nat_integer(1152921504606846976), nat_integer(1267650600228229401496703205376), \+ nat_integer(1.0)), true).
test(nat_inline_float, (nat_float(1.5), \+ nat_float(1)), true).
test(nat_inline_number, (nat_number(1), nat_number(1.5), nat_number(1267650600228229401496703205376), \+ nat_number(a)), true).
test(nat_inline_atomic, (nat_atomic(a), nat_atomic([]), nat_atomic(1), nat_atomic(1.5), \+ nat_atomic(f(1)), \+ nat_atomic(_)), true).
test(nat_inline_compound, (nat_compound([1]), nat_compound(f(1)), \+ nat_compound([]), \+ nat_compound(a)), true).

% setup_call_cleanup/3 + カット直後のインライン述語譲歩（ADR 0016）
test(nat_scc_cut_eq, (nat_scc_cut_eq(X), nb_getval(nat_scc_u, V)), solutions([(X = 1, V = unbound)])).
test(nat_scc_commit_eq, (nat_scc_commit_eq(X), nb_getval(nat_scc_cu, V)), solutions([(X = 1, V = unbound)])).
test(nat_scc_cut_type, nat_scc_cut_type(_, R), solutions([R = bound])).
test(nat_scc_commit_type, nat_scc_commit_type(_, R), solutions([R = bound])).
test(nat_scc_cut_arith, nat_scc_cut_arith(_, Y), solutions([Y = 11])).
test(nat_scc_commit_arith, nat_scc_commit_arith(_, Y), solutions([Y = 11])).

% インライン条件が fail/throw で終わる制御構文（到達不能な継続枠スキップの検証）
nat_uc_catch(R) :- catch((X = ok, throw(b(X))), b(R), true).
nat_uc_not(X) :- \+ (X = 1, fail).
nat_uc_ite(Z) :- ( (X = 1, fail) -> Z = 2 ; Z = 3 ).
nat_uc_ite_err(Z) :- ( (Y is foo, fail) -> Z = 2 ; Z = 3 ).
nat_uc_soft_else(Z) :- ( (_ = 1, fail) *-> Z = 2 ; Z = 3 ).
nat_uc_if(Z) :- ( (_ = 1, fail) -> Z = 2 ), Z = 3.
nat_uc_soft(Z) :- ( (_ = 1, fail) *-> Z = 2 ), Z = 3.

test(nat_uc_catch, nat_uc_catch(R), solutions([R = ok])).
test(nat_uc_not, (nat_uc_not(X), var(X)), true).
test(nat_uc_ite, nat_uc_ite(Z), solutions([Z = 3])).
test(nat_uc_ite_err, nat_uc_ite_err(_), error(type_error(evaluable, foo/0))).
test(nat_uc_soft_else, nat_uc_soft_else(Z), solutions([Z = 3])).
test(nat_uc_if, nat_uc_if(_), fail).
test(nat_uc_soft, nat_uc_soft(_), fail).

% Phase B Task 3。16 引数（レジスタ渡し）・17/20 引数（ヒープ枠）・バックトラック・meta_predicate・setup_call_cleanup カット直後
nat_p16(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, R) :-
    nat_q16(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, R).
nat_q16(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15,
        r16(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15)).

nat_p17(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, A16, R) :-
    nat_q17(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, A16, R).
nat_q17(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, A16,
        r17(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, A16)).

nat_p20(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, A16, A17, A18, A19, R) :-
    nat_q20(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, A16, A17, A18, A19, R).
nat_q20(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, A16, A17, A18, A19,
        r20(A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, A16, A17, A18, A19)).

nat_nd16(X, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, r1(X, A2, A15)).
nat_nd16(X, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, r2(X, A3, A14)) :-
    nat_nd16_tail(A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15).
nat_nd16_tail(_, _, _, _, _, _, _, _, _, _, _, _, _, _).
nat_nd16_call(X, R) :- nat_nd16(X, b, c, d, e, f, g, h, i, j, k, l, m, n, o, R).

:- meta_predicate nat_meta16(0, -, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?).
nat_meta16(G, G, _, _, _, _, _, _, _, _, _, _, _, _, _, _).
nat_meta16(G, alt(G), _, _, _, _, _, _, _, _, _, _, _, _, _, _).
nat_meta16_call(G, Q) :- nat_meta16(G, Q, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14).

nat_scc16_clean :- nat_p16(x1,x2,x3,x4,x5,x6,x7,x8,x9,x10,x11,x12,x13,x14,x15, _).
nat_scc16_after(X, R) :-
    setup_call_cleanup(true, (Z = 1 ; Z = 2), nat_scc16_clean),
    !,
    nat_p16(X, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, Z, R).

test(nat_reg16_det, nat_p16(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15, R),
     solutions([R = r16(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15)])).
test(nat_heap17_det, nat_p17(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16, R),
     solutions([R = r17(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16)])).
test(nat_heap20_det, nat_p20(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19, R),
     solutions([R = r20(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19)])).
test(nat_reg16_backtrack, findall(R, nat_nd16_call(a, R), L),
     solutions([L = [r1(a, b, o), r2(a, c, n)]])).
test(nat_reg16_meta, findall(Q, nat_meta16_call(foo, Q), L),
     solutions([L = [user:foo, alt(user:foo)]])).
test(nat_reg16_scc_cut, nat_scc16_after(hello, R),
     solutions([R = r16(hello, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 1)])).

% Phase B Task 4。有界自己末尾再帰ループ（2 周目以降 Spill・カット境界・setup_call_cleanup/3・再 consult detach）
nat_tail_cut_keep(1, kept) :- !.
nat_tail_cut_keep(1, dropped).
nat_tail_cut_keep(N, R) :-
    N > 1,
    (   N1 is N - 1,
        nat_tail_cut_keep(N1, R)
    ;   R = outer(N)
    ).

nat_tail_scc_nat(0) :- !.
nat_tail_scc_nat(N) :-
    N > 0,
    setup_call_cleanup(true, true, (nb_getval(nat_tl_n, C), C1 is C + 1, nb_setval(nat_tl_n, C1))),
    N1 is N - 1,
    nat_tail_scc_nat(N1).

nat_tail_scc_direct(0) :- !.
nat_tail_scc_direct(N) :-
    N > 0,
    N1 is N - 1,
    setup_call_cleanup(true, (X = 1 ; X = 2), (nb_getval(nat_tl_d, C), C1 is C + X, nb_setval(nat_tl_d, C1))),
    !,
    nat_tail_scc_direct(N1).

nat_tail_throw_loop(0) :- throw(nat_tl_boom).
nat_tail_throw_loop(N) :- N > 0, N1 is N - 1, nat_tail_throw_loop(N1).

nat_tail_reload(0, []) :- !.
nat_tail_reload(2, [2|Rest]) :- !,
    h05_reload(tail_rel, 'nat_tail_reload(_, [reloaded]).\n'),
    nat_tail_reload(1, Rest).
nat_tail_reload(N, [N|Rest]) :-
    N > 0,
    N1 is N - 1,
    nat_tail_reload(N1, Rest).

nat_tail_reload_cp(0, []) :- !.
nat_tail_reload_cp(2, [2|Rest]) :-
    h05_reload(tail_rel_cp, 'nat_tail_reload_cp(_, [reloaded]).\n'),
    nat_tail_reload_cp(1, Rest).
nat_tail_reload_cp(2, [alt2]).
nat_tail_reload_cp(N, [N|Rest]) :-
    N > 0, N =\= 2,
    N1 is N - 1,
    nat_tail_reload_cp(N1, Rest).

test(nat_tail_spill_all, findall(X-Y, app([1, 2|X], Y, [1, 2, 3, 4]), L),
     solutions([L = [[]-[3, 4], [3]-[4], [3, 4]-[]]])).
test(nat_tail_spill_3, app([1, 2|X], [3], [1, 2, 3, 4]), fail).
test(nat_tail_spill_4, findall(X, app([1, 2|X], [4], [1, 2, 3, 4]), L), solutions([L = [[3]]])).
test(nat_tail_cut_keep, findall(R, nat_tail_cut_keep(4, R), L),
     solutions([L = [kept, outer(2), outer(3), outer(4)]])).
test(nat_tail_cut_keep_over_budget,
     (findall(R, nat_tail_cut_keep(70, R), L), length(L, Len), L = [First|_], last(L, Last)),
     solutions([(Len = 70, First = kept, Last = outer(70))])).
test(nat_tail_scc_natural, (nb_setval(nat_tl_n, 0), nat_tail_scc_nat(5), nb_getval(nat_tl_n, V)),
     solutions([V = 5])).
test(nat_tail_scc_cut_direct, (nb_setval(nat_tl_d, 0), nat_tail_scc_direct(5), nb_getval(nat_tl_d, V)),
     solutions([V = 5])).
test(nat_tail_scc_throw,
     (nb_setval(nat_tl_th, init),
      catch(setup_call_cleanup(true, nat_tail_throw_loop(70), nb_setval(nat_tl_th, cleaned)), nat_tl_boom,
            nb_getval(nat_tl_th, R))),
     solutions([R = cleaned])).
test(nat_tail_reload, nat_tail_reload(5, R), solutions([R = [5, 4, 3, 2, reloaded]])).
test(nat_tail_reload_cp, findall(R, nat_tail_reload_cp(4, R), L),
     solutions([L = [[4, 3, 2, reloaded], [4, 3, alt2]]])).
test(nat_tail_meta_user, tail_meta(70, foo, R), solutions([R = user:foo])).
test(nat_tail_meta_inside, tail_meta_inside(70, R), solutions([R = native_meta:inner_goal])).
test(nat_tail_meta_rebind, tail_meta_rebind(70, foo, R), solutions([R = native_meta:inner_step(0)])).
test(nat_tail_module_sum, tail_sum(70, 0, S), solutions([S = 2485])).

% レビュー AB3-I01。with_output_to/2 や print/1（portray/1）の入れ子実行で再読み込みが走っても、
% Barrier より下の開いた Pick::Native 選択点の hold_native_scans 刻印や Catch の armed 状態が壊れないこと。
h05_with(first).
h05_with(X) :- ( fail -> halt ; X = second ).
h05_portray_p(first).
h05_portray_p(X) :- ( fail -> halt ; X = second ).
portray(h05_portray_trigger) :-
    h05_reload(portray, 'h05_portray_p(replaced).\n'),
    write(ok).
:- dynamic(ab3_dyn/1).
ab3_dyn(1).
ab3_dyn(2).
ab3_catch_with(R) :-
    catch((catch((X = 1 ; X = 2), ab3_boom(_), R = inner),
           with_output_to(atom(_), throw(ab3_boom(X)))),
          ab3_boom(V),
          R = outer(V)).

test(native_h05_with_output_to,
     findall(X-After,
             (h05_with(X),
              (X == first -> with_output_to(atom(_), h05_reload(with, 'h05_with(replaced).\n')), h05_with(After)
                           ; After = second_ok)),
             L),
     solutions([L = [first-replaced, second-second_ok]])).
test(native_h05_portray,
     findall(X-After-Out,
             (h05_portray_p(X),
              (X == first -> with_output_to(atom(Out), print(h05_portray_trigger)), h05_portray_p(After)
                           ; Out = none, After = second_ok)),
             L),
     solutions([L = [first-replaced-ok, second-second_ok-none]])).
test(native_ab3_with_output_to_catch, ab3_catch_with(R), solutions([R = outer(1)])).
% ADR 0032 改訂（所有者の決定 A）。第 2 引数以降の鍵では節を絞らず、0 候補のときだけ即失敗する。第 1 引数でしか
% 絞らないインタプリタと選択点の残り方が揃い、setup_call_cleanup/3 の後始末の時点が一致する。
nat_k2(X, [], X).
nat_k2(X, [_|T], Y) :- nat_k2(X, T, Y).
nat_k2_det(V) :-
    nb_setval(nat_k2_s, open),
    setup_call_cleanup(true, nat_k2(1, [], _), nb_setval(nat_k2_s, clean)),
    nb_getval(nat_k2_s, V).
test(nat_k2_cleanup_timing, nat_k2_det(V), solutions([V = open])).
test(nat_k2_mismatch_fails, nat_k2(1, foo, _), fail).
% 入れ子の abolish + 再 assertz で下層の開いた走査と後続クエリが壊れないことを見るスモークテスト（AB3-I01 の再現ではない。
% 動的述語は Pick::Native にならず、開いた走査がある述語は erase_predicate されない一方、retract/1 等で消えても再作成節は
% born > generation で弾かれるため、修正前のコードと結果が変わる abolish 単独の例は存在しない）。
test(native_ab3_with_output_to_abolish,
     (findall(X,
              (ab3_dyn(X),
               (X =:= 1 -> with_output_to(atom(_), (abolish(ab3_dyn/1), assertz(ab3_dyn(10)), assertz(ab3_dyn(20))))
                         ; true)),
              L),
      findall(Y, ab3_dyn(Y), L2)),
     solutions([(L = [1, 2], L2 = [10, 20])])).
