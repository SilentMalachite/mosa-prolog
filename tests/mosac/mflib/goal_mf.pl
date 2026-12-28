:- module(goal_mf, [touch/0]).
:- multifile(user:mf_hook/1).
user:mf_hook(from_lib).
touch.
