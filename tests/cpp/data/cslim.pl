% ADR 0032 の単体テスト（tests/cpp/choice_slim_test.cpp）向けにビルド時 mosac emit --library で C++ 変換する単位。
:- module(cslim, [mem/2, right_of/3, next_to/3, mix1/3, tbl2/4, wrap0/2,
                  kint/3, kbig/3, kflt/3, kfun/4, ktbl_all/4, gflt/3, gmix/4, gtbl/4, skip2/3, kacc/3]).

mem(X, [X|_]).
mem(X, [_|T]) :- mem(X, T).

right_of(A, B, [B, A|_]).
right_of(A, B, [_|Hs]) :- right_of(A, B, Hs).

next_to(A, B, [A, B|_]).
next_to(A, B, [B, A|_]).
next_to(A, B, [_|Hs]) :- next_to(A, B, Hs).

mix1(_, a, 1).
mix1(_, _, R) :- R = 2.
mix1(_, b, 3).
mix1(_, a, 4).
mix1(_, _, R) :- R = 5.

tbl2(_, _, k0, 10).
tbl2(_, _, k1, 20).
tbl2(_, _, _, R) :- R = 30.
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

% 非第 1 引数（key_arg = 1, 2）での Int/IntBox・Big・Float（0.0 / -0.0 / NaN）・Fun・全種 8 キー超表。
kint(_, -7, small_neg).
kint(_, 42, small_pos).
kint(_, 4611686018427387903, box_pos).
kint(_, -4611686018427387904, box_neg).
kint(_, _, R) :- R = fallback.
kint(_, 4611686018427387903, box_pos2).

kbig(_, 100000000000000000000, big_pos).
kbig(_, _, R) :- R = fallback.
kbig(_, -100000000000000000000, big_neg).
kbig(_, 100000000000000000000, big_pos2).

kflt(_, 0.0, pos_zero).
kflt(_, -0.0, neg_zero).
kflt(_, _, R) :- R = fallback.
kflt(_, 1.5, one_half).
kflt(_, -0.0, neg_zero2).

kfun(_, _, f(1), f1_a).
kfun(_, _, f(a, b), f2).
kfun(_, _, _, R) :- R = fallback.
kfun(_, _, g(9), g1).
kfun(_, _, f(2), f1_b).

ktbl_all(_, _, alpha, atom_hit).
ktbl_all(_, _, 42, small_hit).
ktbl_all(_, _, 4611686018427387903, box_hit).
ktbl_all(_, _, 100000000000000000000, big_hit).
ktbl_all(_, _, _, R) :- R = any.
ktbl_all(_, _, 0.0, pos_zero_hit).
ktbl_all(_, _, -0.0, neg_zero_hit).
ktbl_all(_, _, [h], list_hit).
ktbl_all(_, _, f(1), fun1_hit).
ktbl_all(_, _, f(1, 2), fun2_hit).

% 鍵なし節を持たない非第 1 引数（ADR 0032 改訂）。どの鍵にも合わない値（NaN を含む）は選択点 0 で即失敗し、
% 合う値はインタプリタと同じく全節を候補にする。gflt・gmix・skip2 は < 8 キー直列 if、gtbl は 8 キー以上の表。
gflt(_, 0.0, pos_zero).
gflt(_, -0.0, neg_zero).
gflt(_, 1.5, one_half).

gmix(_, _, alpha, R) :- R = atom_hit.
gmix(_, _, -7, R) :- R = small_neg.
gmix(_, _, 4611686018427387903, R) :- R = box_pos.
gmix(_, _, 100000000000000000000, R) :- R = big_pos.
gmix(_, _, [h], R) :- R = list_hit.
gmix(_, _, f(1), R) :- R = fun1_hit.
gmix(_, _, f(1, 2), R) :- R = fun2_hit.

skip2(_, a, k1).
skip2(_, _, k2).
skip2(_, b, k3).

gtbl(_, _, alpha, atom_hit).
gtbl(_, _, 42, small_hit).
gtbl(_, _, 4611686018427387903, box_hit).
gtbl(_, _, 100000000000000000000, big_hit).
gtbl(_, _, 0.0, pos_zero_hit).
gtbl(_, _, -0.0, neg_zero_hit).
gtbl(_, _, [h], list_hit).
gtbl(_, _, f(1), fun1_hit).
gtbl(_, _, f(1, 2), fun2_hit).

% 第 2 引数が [] の節で成功しても、インタプリタと同じく選択点を残す（Stop::more が一致する）。
kacc(X, [], X).
kacc(X, [_|T], Y) :- kacc(X, T, Y).
