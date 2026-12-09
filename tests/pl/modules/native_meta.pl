% native.pl が meta_predicate を生成コードで試すためのモジュール。限定する引数は呼び手の文脈モジュールで M: に包まれる。
:- module(native_meta, [keep_goal/2, kept_inside/1, call_kept/1, keep_caret/2, h13_bagof/3, h13_setof/3,
                        tail_meta/3, tail_meta_inside/2, tail_meta_rebind/3, tail_sum/3]).
:- meta_predicate keep_goal(0, -), tail_meta(+, 0, -), tail_meta_rebind(+, 0, -).
% レビュー H-13。^ の引数は ^ の鎖の内側のゴールを包む。外を包むと bagof/3 と setof/3 が鎖を外せない
:- meta_predicate keep_caret(^, -), h13_bagof(?, ^, -), h13_setof(?, ^, -).

% 包んだゴールをそのまま返す。文脈モジュールが答えに出る
keep_goal(G, G).

% このモジュールの中から呼ぶと、文脈は native_meta
kept_inside(Q) :- keep_goal(foo, Q).

% 包んだゴールを呼ぶ。color/1 は native_meta:color(X) として引かれ、既定の取り込みで user のものに届く
call_kept(G) :- keep_goal(G, Q), call(Q).

keep_caret(G, G).
h13_bagof(T, G, L) :- bagof(T, G, L).
h13_setof(T, G, L) :- setof(T, G, L).

% 非 user モジュール内での meta_predicate 自己末尾再帰と通常の自己末尾再帰（ADR 0031）。
tail_meta(0, G, G) :- !.
tail_meta(N, G, R) :- N > 0, N1 is N - 1, tail_meta(N1, G, R).

tail_meta_inside(N, R) :- tail_meta(N, inner_goal, R).

tail_meta_rebind(0, G, G) :- !.
tail_meta_rebind(N, _, R) :- N > 0, N1 is N - 1, tail_meta_rebind(N1, inner_step(N1), R).

tail_sum(0, Acc, Acc) :- !.
tail_sum(N, Acc, R) :- N > 0, N1 is N - 1, Acc1 is Acc + N, tail_sum(N1, Acc1, R).
