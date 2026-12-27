% BUG-08: モジュール局所の op(0, Spec, Name) は指定子が一致する演算子のみを削除・隠蔽する。
:- module(mod_op_zero, [
    mod_op_plus_val/1,
    mod_op_neg_val/2,
    mod_op_local_keep/1,
    mod_op_redef_val/1,
    mod_op_postfix_after_hide/1,
    mod_op_writeq_star/1
]).

:- op(0, xfx, +).
:- op(0, fx, -).
mod_op_plus_val(1 + 2 + 3).
mod_op_neg_val(- a, - - b).

:- op(400, yfx, moz_foo).
:- op(0, xfx, moz_foo).
mod_op_local_keep(a moz_foo b moz_foo c).

:- op(0, yfx, /).
:- op(450, xfx, /).
mod_op_redef_val(a / b).

:- op(450, xfx, *).
:- op(0, xfx, *).
:- op(300, xf, *).
mod_op_postfix_after_hide(a *).
mod_op_writeq_star(S) :- with_output_to(atom(S), writeq('*'(a))).

:- op(0, yfx, //).
