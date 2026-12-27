:- module(local_custom_postfix, [p/1]).
:- op(500, xf, ~~~).
p(a ~~~).
