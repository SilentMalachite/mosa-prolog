:- dynamic(cond_flag/0).
:- dynamic(cond_sub_ran/0).
:- assertz(cond_flag).
:- if(\+ cond_flag).
:- use_module('fixtures/cond_sub').
:- endif.
cond_root_ok(ok).
test(sub_not_loaded, \+ cond_sub_ran, true).
test(sub_module_missing, catch(cond_sub:sub_val(_), error(E, _), true), E = existence_error(module, cond_sub)).
test(root_ok, cond_root_ok(X), X = ok).
