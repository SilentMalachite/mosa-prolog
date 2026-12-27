:- module(local_override_postfix, [p/1]).
:- op(450, xfx, +).
:- op(0, xfx, +).
:- op(300, xf, +).
p(a +).
