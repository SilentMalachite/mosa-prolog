:- use_module(goal_clobber_lists).
:- initialization((main, halt)).
never_called :- use_module(library(format)).
main :- my_pred(A), member(B, [only_user]), write(A-B), nl.
