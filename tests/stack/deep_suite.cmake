# 1 MiB のスタックで、50,000 要素のリスト・30,000 段の左右連言・20,000 段の入れ子リストを含む
# .lgt スイートを mosatest --suite で動かす（ADR 0011、BUG-12C）。
# 大きな原文は tests に置かず、ここで WORK に作ってから small_stack.cmake に渡す。
# 使い方: cmake -DMOSATEST=<mosatest> -DWORK=<作業ディレクトリ> -DSMALL_STACK=<small_stack.cmake> -P deep_suite.cmake

file(MAKE_DIRECTORY "${WORK}/suite/logtalk/prolog/predicates/atom_1")
string(REPEAT "1," 49999 list_head)
set(list50k "${list_head}1")
string(REPEAT "true," 29999 rconj_head)
set(rconj30k "${rconj_head}true")
string(REPEAT "(" 29999 lconj_open)
string(REPEAT ",true)" 29999 lconj_close)
set(lconj30k "${lconj_open}true${lconj_close}")
string(REPEAT "[" 20000 nest_open)
string(REPEAT "]" 20000 nest_close)
set(nest20k "${nest_open}1.0${nest_close}")
string(REPEAT "assertion(true)," 14999 aconj_head)
set(aconj15k "${aconj_head}assertion(true)")
string(REPEAT "fail;" 9999 disj_head)
set(disj10k "${disj_head}assertion(true)")
string(REPEAT "true->" 9999 if_head)
set(if10k "${if_head}assertion(true)")
string(REPEAT "(true->" 4999 ifelse_open)
string(REPEAT ";fail)" 4999 ifelse_close)
set(ifelse5k "${ifelse_open}assertion(true)${ifelse_close}")

file(WRITE "${WORK}/suite/logtalk/prolog/predicates/atom_1/tests.lgt"
":- object(tests, extends(lgtunit)).
\t:- uses(lgtunit, [op(700, xfx, =~=)]).
\tbig_data([${list50k}]).
\ttest(deep_load_list, true) :- big_data(L), length(L, 50000), {user::true}.
\ttest(deep_copy_list, true) :- member(_M, [1, 2]), L = [${list50k}], assertion(true), L == [${list50k}].
\ttest(deep_error_list, error(my_err([${list50k}]))) :- assertion(true), throw(error(my_err([${list50k}]), _)).
\ttest(deep_right_conj, true) :- (${rconj30k}), {user::true}, assertion(true).
\ttest(deep_left_conj, true) :- (${lconj30k}), assertion(true).
\ttest(deep_check, true((${rconj30k}, X == 1))) :- X = 1.
\ttest(deep_check_if, true((${if10k}))) :- true.
\ttest(deep_check_if_else, true(${ifelse5k})) :- true.
\ttest(deep_cond, true, [condition((${rconj30k}, predicate_property(atom(_), built_in)))]) :- true.
\ttest(deep_approx, true(L =~= L)) :- L = ${nest20k}.
\ttest(deep_assert_conj, true) :- ${aconj15k}.
\ttest(deep_assert_disj, true) :- ${disj10k}.
\ttest(deep_assert_disj_after_note, true) :- (assertion(old_note, fail) ; true), (${disj10k}).
\ttest(deep_assert_if, true) :- ${if10k}.
:- end_object.
")
file(WRITE "${WORK}/expected" "")
set(COMMAND "${MOSATEST};--suite;${WORK}/suite;--report;${WORK}/report.md")
set(EXPECTED "${WORK}/expected")
include("${SMALL_STACK}")

file(READ "${WORK}/report.md" report)
string(REPLACE "\r\n" "\n" report "${report}")
if(NOT report MATCHES "合格数: 14\n" OR NOT report MATCHES "不合格:\n別欄:\n")
  message(FATAL_ERROR "deep_suite: unexpected report:\n${report}")
endif()
