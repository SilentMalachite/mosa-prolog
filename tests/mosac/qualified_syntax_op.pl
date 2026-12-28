:- use_module(qualified_op_a).
:- true, op(200, fx, @).
qualified_op_a:p(@ x).
:- initialization(main, main).
main :- p(@ X), write(X), nl.
