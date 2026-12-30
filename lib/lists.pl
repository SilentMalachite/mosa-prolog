% library(lists)（SPEC 第5節のライブラリ表）。テストは tests/pl/lib_lists.pl。
% length/2 は ISO の核なので system にあり、ここでは公開し直すだけである。
:- module(lists, [append/3, member/2, memberchk/2, length/2, nth0/3, nth1/3, last/2,
                  reverse/2, msort/2, sum_list/2, max_list/2, list_to_set/2]).

append([], L, L).
append([H|T], L, [H|R]) :- append(T, L, R).

member(X, [X|_]).
member(X, [_|T]) :- member(X, T).

memberchk(X, L) :- member(X, L), !.

nth0(I, L, E) :- integer(I), !, I >= 0, nth_fixed(I, L, E).
nth0(I, L, E) :- var(I), !, nth_enum(L, E, 0, I).
nth0(I, _, _) :- throw(error(type_error(integer, I), context(nth0/3, _))).

nth1(I, L, E) :- integer(I), !, I >= 1, I0 is I - 1, nth_fixed(I0, L, E).
nth1(I, L, E) :- var(I), !, nth_enum(L, E, 1, I).
nth1(I, _, _) :- throw(error(type_error(integer, I), context(nth1/3, _))).

% 0 を頭の照合で選ぶと、頭が合わないとき次の節が負の添字で尾を辿り続ける。
nth_fixed(I, [H|T], E) :-
    (   I =:= 0
    ->  E = H
    ;   I1 is I - 1,
        nth_fixed(I1, T, E)
    ).

% 尾が空リストと確定しているときは最後の要素で選択点を残さない。部分リストの末尾（var(T)）は生成を続ける（レビュー L-2）。
nth_enum([H|T], E, I0, I) :-
    (   T == []
    ->  I = I0,
        E = H
    ;   (   I = I0,
            E = H
        ;   I1 is I0 + 1,
            nth_enum(T, E, I1, I)
        )
    ).

last([X|Xs], Last) :- last_(Xs, X, Last).

last_([], Last, Last).
last_([X|Xs], _, Last) :- last_(Xs, X, Last).

% 4 つ目の引数は R と同じリストを 1 歩ずつ減らし、歩みの数を R の長さで抑える。1 つ目のリストだけで歩むと、L が
% 未束縛のとき後戻りで限りなく長いリストを作り、reverse(L, [1,2,3]) も reverse(L, foo) も止まらなかった（レビュー M-36）。
% 逆にする関係は対称なので、L が未束縛で R が束縛されていれば R の側から歩む。1 つ目の引数で節が決まり、選択点を
% 残さない。前は L の側から歩み、最後の解の後に選択点が 1 つ残った（レビュー R-L08）。
reverse(L, R) :-
    (   var(L), nonvar(R)
    ->  reverse_(R, [], L, L)
    ;   reverse_(L, [], R, R)
    ).

reverse_([], R, R, []).
reverse_([X|Xs], A, R, [_|Bound]) :- reverse_(Xs, [X|A], R, Bound).

% 計画の Task 12 により keysort/2 に頼らない。並べた後で単一化するので、Sorted が
% 部分リストでも、合わない要素があっても、sort/2 と同じく失敗で済む。
msort(List, Sorted) :-
    must_be_list(List, msort/2),
    must_be_list_or_partial(Sorted, msort/2),
    merge_sort(List, Sorted0),
    Sorted = Sorted0.

% 巡回するリストを Prolog で辿ると止まらない。length/2 は巡回を type_error にする。
must_be_list(List, _) :- is_list(List), !.
must_be_list(List, PI) :-
    must_be_list_or_partial(List, PI),
    throw(error(instantiation_error, context(PI, _))).

% 部分リストなら length/2 は成功する。\+ \+ で末尾の束縛を戻す。
must_be_list_or_partial(List, PI) :-
    catch(\+ \+ length(List, _), error(Formal, _), throw(error(Formal, context(PI, _)))).

merge_sort([], []) :- !.
merge_sort([X], [X]) :- !.
merge_sort(List, Sorted) :-
    halve(List, Left, Right),
    merge_sort(Left, SortedLeft),
    merge_sort(Right, SortedRight),
    merge(SortedLeft, SortedRight, Sorted).

halve([], [], []).
halve([X|Xs], [X|Left], Right) :- halve(Xs, Right, Left).

merge([], Right, Right) :- !.
merge(Left, [], Left) :- !.
merge([X|Xs], [Y|Ys], [Z|Zs]) :-
    (   X @=< Y
    ->  Z = X,
        merge(Xs, [Y|Ys], Zs)
    ;   Z = Y,
        merge([X|Xs], Ys, Zs)
    ).

sum_list(List, Sum) :- sum_list_(List, 0, Sum).

sum_list_([], Sum, Sum).
sum_list_([X|Xs], Sum0, Sum) :- Sum1 is Sum0 + X, sum_list_(Xs, Sum1, Sum).

max_list([X|Xs], Max) :- max_list_(Xs, X, Max).

max_list_([], Max, Max).
max_list_([X|Xs], Max0, Max) :- Max1 is max(Max0, X), max_list_(Xs, Max1, Max).

% 重複は == で見る。単一化で見ると、変数が後の要素と同じものとして消える。
% 部分リストを辿ると長い集合を無限に生成するので、msort/2 と同じく先に確かめる。
list_to_set(List, Set) :-
    must_be_list(List, list_to_set/2),
    list_to_set_(List, [], Result),
    Set = Result.

list_to_set_([], _, []).
list_to_set_([X|Xs], Seen, Set) :-
    (   seen(X, Seen)
    ->  Set = Set1
    ;   Set = [X|Set1]
    ),
    list_to_set_(Xs, [X|Seen], Set1).

seen(X, [Y|Ys]) :-
    (   X == Y
    ->  true
    ;   seen(X, Ys)
    ).
