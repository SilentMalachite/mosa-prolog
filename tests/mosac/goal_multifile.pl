:- multifile(mf_hook/1).
mf_hook(base).
:- initialization(main, main).
main :-
    findall(X, mf_hook(X), Before), write(Before), nl,
    use_module(library(goal_mf)),
    findall(Y, mf_hook(Y), After), write(After), nl.
