% AB5-I03。Debug + ASan/UBSan（CI の linux-asan 含む）で生成コード経路のインライン・非インライン防御 assert を評価する小規模差分テスト。

:- meta_predicate(sm_meta(0, -)).
:- meta_predicate(sm_meta_choice(0, -)).

sm_ok.

sm_meta(G, G) :- call(G).

sm_meta_choice(G, first(G)) :- call(G).
sm_meta_choice(G, second(G)) :- call(G).

% 有界自己末尾再帰ループ（can_tail_loop・set_reg_arg・set_reg_cont・kTailLoopBudget 超過フォールバック）
sm_sum(0, Acc, Acc) :- !.
sm_sum(N, Acc, Out) :-
    N > 0,
    Acc1 is Acc + N,
    N1 is N - 1,
    sm_sum(N1, Acc1, Out).

% 途中ゴール呼び出し後の Ctrl::Native 再開枠（resume_frame・var・frame_cut・heap_cont・再開状態からの set_reg_cont）
sm_step(X, Y) :- Y is X + 1.

sm_loop_after_call(0, Acc, Acc) :- !.
sm_loop_after_call(N, Acc, Out) :-
    N > 0,
    sm_step(Acc, Acc1),
    !,
    N1 is N - 1,
    sm_loop_after_call(N1, Acc1, Out).

% prefers_heap と push_alternative（ヒープ上のゴール枠に対する arg・frame_cont・frame_module、および kRegFrame からの Spill）
sm_choice(X, a(X)).
sm_choice(X, b(X)).

sm_keyed(a, 1).
sm_keyed(b, 2).

% 制御構文の非インライン境界（push_negation・push_catch・throw_term・push_soft・soft_commit）
% findall/3 に複合ゴールを直渡しするとデータ項になり生成 C++ の制御構文を通らないため、独立述語として翻訳させる（AB6-m01）。
sm_neg(X) :- \+ (X = bad).
sm_catch(X, R) :-
    catch((X == boom -> throw(sm_ball(X)) ; R = ok(X)), sm_ball(V), R = caught(V)).
sm_soft(Mode, X) :-
    ((Mode == hit, (X = 1 ; X = 2)) *-> true ; X = 3).

test(sm_tail_sum, sm_sum(70, 0, S), solutions([S = 2485])).
test(sm_resume_tail, sm_loop_after_call(70, 0, S), solutions([S = 70])).
test(sm_heap_choice, sm_choice(7, R), solutions([R = a(7), R = b(7)])).
test(sm_reg_spill_choice, sm_keyed(K, V), solutions([(K = a, V = 1), (K = b, V = 2)])).
test(sm_meta_reg, sm_meta(sm_ok, M), solutions([M = user:sm_ok])).
test(sm_meta_heap, sm_meta_choice(sm_ok, R),
     solutions([R = first(user:sm_ok), R = second(user:sm_ok)])).
test(sm_neg_ok, sm_neg(good), true).
test(sm_neg_fail, sm_neg(bad), fail).
test(sm_catch_ok, sm_catch(go, R), solutions([R = ok(go)])).
test(sm_catch_throw, sm_catch(boom, R), solutions([R = caught(boom)])).
test(sm_soft_hit, sm_soft(hit, X), solutions([X = 1, X = 2])).
test(sm_soft_miss, sm_soft(miss, X), solutions([X = 3])).
