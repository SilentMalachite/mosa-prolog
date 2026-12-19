% ADR 0032 の単体テスト（tests/cpp/choice_slim_test.cpp）向けにビルド時 mosac emit --library で C++ 変換する単位。
:- module(cslim, [mem/2, right_of/3, next_to/3, mix1/3, tbl2/4, wrap0/2]).

mem(X, [X|_]).
mem(X, [_|T]) :- mem(X, T).

right_of(A, B, [B, A|_]).
right_of(A, B, [_|Hs]) :- right_of(A, B, Hs).

next_to(A, B, [A, B|_]).
next_to(A, B, [B, A|_]).
next_to(A, B, [_|Hs]) :- next_to(A, B, Hs).

mix1(_, a, 1).
mix1(_, _, 2).
mix1(_, b, 3).
mix1(_, a, 4).
mix1(_, _, 5).

tbl2(_, _, k0, 10).
tbl2(_, _, k1, 20).
tbl2(_, _, _, 30).
tbl2(_, _, k2, 40).
tbl2(_, _, k3, 50).
tbl2(_, _, k4, 60).
tbl2(_, _, k5, 70).
tbl2(_, _, k6, 80).
tbl2(_, _, k0, 90).
tbl2(_, _, k7, 100).

:- meta_predicate wrap0(0, +).
wrap0(G, a) :- call(G).
wrap0(G, b) :- \+ call(G).
