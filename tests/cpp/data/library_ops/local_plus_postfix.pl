:- module(local_plus_postfix, [p/1]).
:- op(0, yfx, +).
:- op(500, xf, +).
p(a +).
