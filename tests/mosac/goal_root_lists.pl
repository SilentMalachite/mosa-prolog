:- module(lists, [main/0]).
:- initialization(main, main).
never_called :- use_module(library(format)).
main :- write(root_lists_ok), nl.
