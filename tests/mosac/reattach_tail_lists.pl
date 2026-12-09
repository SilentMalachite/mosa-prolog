:- module(lists, [append/3]).
append([swap], Y, R) :- !, user:(L = lists, use_module(library(L), [])), append([], Y, R).
append([], Y, old_custom(Y)).
