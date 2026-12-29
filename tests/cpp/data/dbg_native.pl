% Review 0.5.9 M-10: インライン対象全述語と lists:append/3 を含むモジュールを mosac emit --library で変換する。
:- module(dbg_native, [calc/2, cmp_all/2, types_all/1, lib_call/2, two_step/2]).
:- use_module(library(lists)).

calc(X, R) :-
    true,
    Y is X + 1,
    R = Y.

cmp_all(A, B) :-
    A =:= A,
    A =\= B,
    A < B,
    B > A,
    A =< B,
    B >= A.

types_all(X) :-
    var(_),
    nonvar(X),
    atom(X),
    integer(1),
    float(1.5),
    number(2),
    atomic(X),
    compound(f(1)).

lib_call(A, R) :-
    lists:append(A, [z], R).

two_step(1, first).
two_step(2, R) :-
    Y is 1 + 2,
    lists:append([Y], [z], R).
