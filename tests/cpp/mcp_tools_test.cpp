// mosa-mcp の 4 ツール（check_kb / reason / diagnose / what_if）の統合テスト（ADR 0033）。
#include "harness.hpp"
#include "mcp/json.hpp"
#include "mcp/tools.hpp"
#include "mosa/path_text.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {

using mosa::McpServerConfig;
using mosa::mcp::dump_json;
using mosa::mcp::JsonValue;
using mosa::mcp::tool_check_kb;
using mosa::mcp::tool_diagnose;
using mosa::mcp::tool_reason;
using mosa::mcp::tool_what_if;

JsonValue make_kb_args(std::string_view kb, std::string_view query = {}) {
  JsonValue args = JsonValue::object();
  args.set("kb", kb);
  if (!query.empty()) args.set("query", query);
  return args;
}

bool contains_string(const JsonValue* arr, std::string_view needle) {
  if (arr == nullptr || !arr->is_array()) return false;
  for (const JsonValue& item : arr->as_array()) {
    if (item.is_string() && item.as_string().find(needle) != std::string::npos) return true;
  }
  return false;
}

void test_check_kb() {
  McpServerConfig cfg;
  const auto ok = tool_check_kb(
      make_kb_args("p(X, _Unused, W, _丁) :- q(X).\nq(a).\n"), cfg);
  mosa_test::check(!ok.invalid_params && ok.payload.get_bool("ok").value_or(false), "check_kb valid ok");
  const JsonValue* warns = ok.payload.find("warnings");
  mosa_test::check(warns != nullptr && warns->is_array(), "warnings array");
  bool saw_w = false;
  bool saw_jp = false;
  bool saw_unused = false;
  for (const JsonValue& w : warns->as_array()) {
    const auto v = w.get_string("variable").value_or("");
    if (v == "W") saw_w = true;
    if (v == "_丁") saw_jp = true;
    if (v == "_Unused") saw_unused = true;
  }
  mosa_test::check(saw_w && saw_jp && !saw_unused, "singleton warning rules (W, _丁 warned; _Unused suppressed)");
  const auto bad_syntax = tool_check_kb(make_kb_args("p(a.\n"), cfg);
  mosa_test::check(!bad_syntax.payload.get_bool("ok").value_or(true), "check_kb syntax error fails");
  const auto undef_call = tool_check_kb(make_kb_args("a :- missing_pred(1).\n"), cfg);
  mosa_test::check(dump_json(undef_call.payload).find("undefined_call") != std::string::npos, "undefined_call warned");
  const auto undef_export = tool_check_kb(make_kb_args(":- module(m, [ghost/1]).\n"), cfg);
  mosa_test::check(!undef_export.payload.get_bool("ok").value_or(true), "undefined export error");
}

void test_reason_article_and_proof() {
  McpServerConfig cfg;
  const std::string kb =
      "親(たろう, じろう).\n"
      "親(じろう, さぶろう).\n"
      "祖先(X, Y) :- 親(X, Y).\n"
      "祖先(X, Y) :- 親(X, Z), 祖先(Z, Y).\n";
  JsonValue args = make_kb_args(kb, "祖先(たろう, さぶろう)");
  args.set("message_language", "ja");
  const auto proved = tool_reason(args, cfg);
  mosa_test::check(proved.payload.get_string("status") == "proved", "ancestor proved");
  const JsonValue& sol0 = proved.payload.find("solutions")->as_array()[0];
  mosa_test::check(contains_string(sol0.find("facts_used"), "親(たろう,じろう)"), "facts_used contains first edge");
  mosa_test::check(contains_string(sol0.find("facts_used"), "親(じろう,さぶろう)"), "facts_used contains second edge");
  mosa_test::check(contains_string(sol0.find("rules_used"), "祖先/2#2"), "rules_used contains recursive rule");
  const auto disproved = tool_reason(make_kb_args(kb, "祖先(さぶろう, たろう)"), cfg);
  mosa_test::check(disproved.payload.get_string("status") == "false", "reverse ancestor false");
  JsonValue multi_args = make_kb_args("a(1). a(2). a(3).", "a(X)");
  multi_args.set("limit", std::int64_t{2});
  const auto limited = tool_reason(multi_args, cfg);
  mosa_test::check(limited.payload.get_int("solution_count") == 2 && limited.payload.get_bool("has_more").value_or(false),
                   "limit and has_more");
}

void test_reason_backtrack_cut_and_fullwidth() {
  McpServerConfig cfg;
  const std::string bt_kb =
      "a(1). b(2). c(3).\n"
      "p(X) :- (a(X), b(X) ; c(X)).\n";
  const auto bt = tool_reason(make_kb_args(bt_kb, "p(X)"), cfg);
  mosa_test::check(bt.payload.get_string("status") == "proved", "backtrack proved");
  const std::string proof_txt = dump_json(*bt.payload.find("solutions")->as_array()[0].find("proof"));
  mosa_test::check(proof_txt.find("a(1)") == std::string::npos && proof_txt.find("c(3)") != std::string::npos,
                   "failed branch undone in proof tree");
  JsonValue cut_args = make_kb_args("x(1). x(2). y(1). ok(X) :- (x(X) -> y(X) ; fail).\n", "ok(X)");
  const auto cut_res = tool_reason(cut_args, cfg);
  mosa_test::check(cut_res.payload.get_string("status") == "proved", "cut branch proved");
  JsonValue neg_args = make_kb_args("banned(bob). allowed(X) :- \\+ banned(X).\n", "allowed(alice)");
  const auto neg_res = tool_reason(neg_args, cfg);
  mosa_test::check(neg_res.payload.get_string("status") == "proved", "negation proved");
  JsonValue fw = make_kb_args("親（たろう、じろう）。\n", "親（たろう、じろう）");
  fw.set("japanese_punctuation", true);
  const auto fw_res = tool_reason(fw, cfg);
  mosa_test::check(fw_res.payload.get_string("status") == "proved", "fullwidth mode proved");
}

void test_sandbox_limits_and_library() {
  McpServerConfig cfg;
  const auto io = tool_reason(make_kb_args("p :- write('HELLO'), nl.", "p"), cfg);
  mosa_test::check(io.payload.get_string("status") == "proved" && io.payload.get_string("stdout") == "HELLO\n",
                   "stdout captured");
  const auto halted = tool_reason(make_kb_args("p :- halt(7).", "p"), cfg);
  mosa_test::check(halted.payload.get_string("status") == "halted", "halt caught safely");
  JsonValue loop_args = make_kb_args("loop :- repeat, fail.", "loop");
  loop_args.set("max_steps", std::int64_t{500});
  const auto loop = tool_reason(loop_args, cfg);
  mosa_test::check(loop.payload.get_string("status") == "step_limit_exceeded", "step limit triggered");
  JsonValue oom_args = make_kb_args("big(L) :- big([1,2,3,4,5|L]).", "big(L)");
  oom_args.set("heap_max_mib", std::int64_t{1});
  oom_args.set("max_steps", std::int64_t{5000000});
  const auto oom = tool_reason(oom_args, cfg);
  mosa_test::check(oom.payload.get_string("status") == "heap_limit_exceeded" &&
                       oom.payload.find("error") != nullptr &&
                       oom.payload.find("error")->get_string("kind") == "heap_limit_exceeded",
                   "heap limit triggered with unified error.kind");
  const auto open_deny = tool_reason(make_kb_args("p :- open('should_not_exist.txt', write, S), close(S).", "p"), cfg);
  mosa_test::check(open_deny.payload.get_string("status") == "exception" &&
                       dump_json(open_deny.payload).find("permission_error") != std::string::npos,
                   "open/3 denied in sandbox");
  const auto lib_ok = tool_reason(make_kb_args(":- use_module(library(lists)).\np(L) :- append([1], [2], L).", "p(L)"), cfg);
  mosa_test::check(lib_ok.payload.get_string("status") == "proved", "library(lists) works in sandbox");
  const auto tail_comment = tool_reason(make_kb_args("ok.", "ok % trailing comment"), cfg);
  mosa_test::check(tail_comment.payload.get_string("status") == "proved", "trailing comment handled");
  // ディレクティブ中の無限ループとヒープ枯渇も安全に構造化エラーで返す。
  JsonValue dir_loop = make_kb_args(":- repeat, fail.\n", "true");
  dir_loop.set("max_steps", std::int64_t{500});
  const auto dir_loop_res = tool_reason(dir_loop, cfg);
  mosa_test::check(dir_loop_res.payload.get_string("status") == "step_limit_exceeded",
                   "directive infinite loop hits step limit");
  JsonValue dir_oom = make_kb_args("big(L) :- big([1,2,3,4,5|L]).\n:- big(L).\n", "true");
  dir_oom.set("heap_max_mib", std::int64_t{1});
  dir_oom.set("max_steps", std::int64_t{5000000});
  const auto dir_oom_res = tool_reason(dir_oom, cfg);
  mosa_test::check(dir_oom_res.payload.get_string("status") == "heap_limit_exceeded",
                   "directive heap exhaustion caught");
}

void test_diagnose() {
  McpServerConfig cfg;
  const std::string kb =
      "fact(a).\n"
      "blocked(b).\n"
      "ok(X) :- fact(X), \\+ blocked(X).\n";
  const auto why = tool_diagnose(make_kb_args(kb, "ok(a)"), cfg);
  mosa_test::check(why.payload.get_string("status") == "proved" && why.payload.get_string("mode_used") == "why",
                   "diagnose why");
  JsonValue miss_args = make_kb_args(kb, "ok(z)");
  miss_args.set("mode", "what_needs");
  const auto miss = tool_diagnose(miss_args, cfg);
  mosa_test::check(miss.payload.get_string("status") == "disproved" &&
                       miss.payload.get_string("mode_used") == "what_needs" &&
                       contains_string(miss.payload.find("missing_facts"), "fact(z)"),
                   "diagnose what_needs missing fact");
  const auto neg = tool_diagnose(make_kb_args("blocked(b). ok(X) :- \\+ blocked(X).", "ok(b)"), cfg);
  mosa_test::check(contains_string(neg.payload.find("blocking_negations"), "blocked(b)"),
                   "diagnose blocking negation");
  const auto undef = tool_diagnose(make_kb_args("p :- nope(1).", "p"), cfg);
  mosa_test::check(dump_json(undef.payload).find("undefined_predicate") != std::string::npos,
                   "diagnose undefined predicate");
}

void test_what_if_clauses() {
  McpServerConfig cfg;
  const std::string stratigraphy =
      "直接上位(a層, b層).\n"
      "直接上位(b層, c層).\n"
      "より上(A, B) :- 直接上位(A, B).\n"
      "より上(A, B) :- 直接上位(A, C), より上(C, B).\n"
      "矛盾 :- より上(X, X).\n";
  JsonValue add_args = make_kb_args(stratigraphy, "矛盾");
  add_args.set("add_clauses", "直接上位(c層, a層).\n");
  const auto cycle = tool_what_if(add_args, cfg);
  mosa_test::check(cycle.payload.get_string("status") == "ok" && cycle.payload.get_bool("changed").value_or(false),
                   "what_if add_clauses changes result");
  mosa_test::check(cycle.payload.find("baseline")->get_string("status") == "false" &&
                       cycle.payload.find("hypothetical")->get_string("status") == "proved",
                   "stratigraphy contradiction detected via overlay add");
  JsonValue rem_clause = make_kb_args("p(1). p(2).", "p(X)");
  JsonValue rem_list = JsonValue::array();
  rem_list.push("p(1)");
  rem_clause.set("remove_clauses", std::move(rem_list));
  const auto removed = tool_what_if(rem_clause, cfg);
  mosa_test::check(removed.payload.get_int("removed_clause_count") == 1 &&
                       removed.payload.find("hypothetical")->get_int("solution_count") == 1,
                   "what_if remove_clauses");
  // 変数パターンは全マッチ節で独立に単一化され、p(1) と p(2) の両方を除去する。
  JsonValue rem_var = make_kb_args("p(1). p(2).", "p(X)");
  JsonValue rem_var_list = JsonValue::array();
  rem_var_list.push("p(_)");
  rem_var.set("remove_clauses", std::move(rem_var_list));
  const auto removed_var = tool_what_if(rem_var, cfg);
  mosa_test::check(removed_var.payload.get_int("removed_clause_count") == 2 &&
                       removed_var.payload.find("hypothetical")->get_string("status") == "false",
                   "what_if remove_clauses with variable pattern");
  JsonValue rep = make_kb_args("p(1).", "p(X)");
  rep.set("replace_clauses", "p(99).");
  const auto replaced = tool_what_if(rep, cfg);
  mosa_test::check(contains_string(replaced.payload.find("gained_answers"), "X = 99") &&
                       contains_string(replaced.payload.find("lost_answers"), "X = 1"),
                   "what_if replace_clauses");
}

void test_what_if_remove_predicates() {
  McpServerConfig cfg;
  JsonValue rem_pred = make_kb_args("p(1). p(2).", "p(X)");
  JsonValue pred_list = JsonValue::array();
  pred_list.push("p/1");
  rem_pred.set("remove_predicates", std::move(pred_list));
  const auto rpred = tool_what_if(rem_pred, cfg);
  mosa_test::check(rpred.payload.get_int("removed_clause_count") == 2 &&
                       rpred.payload.find("hypothetical")->get_string("status") == "exception" &&
                       dump_json(*rpred.payload.find("hypothetical")).find("existence_error") != std::string::npos,
                   "what_if remove_predicates abolishes static pred under unknown=error");
  JsonValue rem_pred_cur = make_kb_args("p(1). p(2).", "current_predicate(p/1)");
  JsonValue pred_list_cur = JsonValue::array();
  pred_list_cur.push("p/1");
  rem_pred_cur.set("remove_predicates", std::move(pred_list_cur));
  const auto rpred_cur = tool_what_if(rem_pred_cur, cfg);
  mosa_test::check(rpred_cur.payload.find("baseline")->get_string("status") == "proved" &&
                       rpred_cur.payload.find("hypothetical")->get_string("status") == "false",
                   "what_if remove_predicates removes pred from current_predicate/1");
  JsonValue rem_pred_fail = make_kb_args(":- set_prolog_flag(unknown, fail).\np(1). p(2).", "p(X)");
  JsonValue pred_list_fail = JsonValue::array();
  pred_list_fail.push("p/1");
  rem_pred_fail.set("remove_predicates", std::move(pred_list_fail));
  const auto rpred_fail = tool_what_if(rem_pred_fail, cfg);
  mosa_test::check(rpred_fail.payload.find("hypothetical")->get_string("status") == "false",
                   "what_if remove_predicates fails under unknown=fail");
}

void test_catch_and_cleanup_proof_rewind() {
  McpServerConfig cfg;
  const std::string kb =
      "pre_det(ok).\n"
      "pre_nd(n1). pre_nd(n2).\n"
      "a(1). b(2). s(setup_ok). c(clean_ok).\n"
      "p1(X) :- catch((a(X), throw(e)), e, b(X)).\n"
      "p2(P, X) :- pre_det(P), catch((a(X), throw(e)), e, b(X)).\n"
      "p3(P, X) :- pre_nd(P), catch((a(X), throw(e)), e, b(X)).\n"
      "p4(X) :- catch(setup_call_cleanup(s(_), (a(X), throw(e)), c(_)), e, b(X)).\n";
  const auto r1 = tool_reason(make_kb_args(kb, "p1(X)"), cfg);
  const JsonValue& sol1 = r1.payload.find("solutions")->as_array()[0];
  mosa_test::check(r1.payload.get_string("status") == "proved" &&
                       !contains_string(sol1.find("facts_used"), "a(1)") &&
                       contains_string(sol1.find("facts_used"), "b(2)") &&
                       dump_json(*sol1.find("proof")).find("a(1)") == std::string::npos,
                   "catch rewinds discarded proof nodes");
  const auto r2 = tool_reason(make_kb_args(kb, "p2(P, X)"), cfg);
  const JsonValue& sol2 = r2.payload.find("solutions")->as_array()[0];
  mosa_test::check(contains_string(sol2.find("facts_used"), "pre_det(ok)") &&
                       !contains_string(sol2.find("facts_used"), "a(1)") &&
                       contains_string(sol2.find("facts_used"), "b(2)"),
                   "catch rewind preserves deterministic sibling before catch");
  const auto r3 = tool_reason(make_kb_args(kb, "p3(P, X)"), cfg);
  const JsonValue& sol3 = r3.payload.find("solutions")->as_array()[0];
  mosa_test::check(contains_string(sol3.find("facts_used"), "pre_nd(n1)") &&
                       !contains_string(sol3.find("facts_used"), "a(1)") &&
                       contains_string(sol3.find("facts_used"), "b(2)"),
                   "catch rewind preserves nondeterministic sibling before catch");
  const auto r4 = tool_reason(make_kb_args(kb, "p4(X)"), cfg);
  const JsonValue& sol4 = r4.payload.find("solutions")->as_array()[0];
  mosa_test::check(!contains_string(sol4.find("facts_used"), "a(1)") &&
                       contains_string(sol4.find("facts_used"), "b(2)"),
                   "setup_call_cleanup throw rewinds discarded goal proof");
}

void test_diagnose_meta_builtins_and_deep_proof() {
  McpServerConfig cfg;
  const std::string meta_kb =
      "q(1). r(1).\n"
      "p_once(X) :- once(q(X)).\n"
      "p_if(X) :- if(q(X), r(X), fail).\n"
      "p_scc(X) :- setup_call_cleanup(true, q(X), true).\n"
      "p_wot(X) :- with_output_to(atom(_), q(X)).\n";
  for (const std::string_view goal : {"p_once(X)", "p_if(X)", "p_scc(X)", "p_wot(X)"}) {
    const auto res = tool_diagnose(make_kb_args(meta_kb, goal), cfg);
    mosa_test::check(res.payload.get_string("status") == "proved" &&
                         contains_string(res.payload.find("facts_used"), "q(1)") &&
                         dump_json(*res.payload.find("proof")).find("q(1)") != std::string::npos,
                     "diagnose keeps user proof inside hidden builtin meta-call");
  }
  const std::string rec_kb =
      "down(0) :- !.\n"
      "down(N) :- N > 0, N1 is N - 1, down(N1).\n"
      "branch(X) :- (down(20), fail ; ok(X)).\n"
      "ok(done).\n";
  const auto deep = tool_reason(make_kb_args(rec_kb, "down(200)"), cfg);
  mosa_test::check(deep.payload.get_string("status") == "proved" &&
                       dump_json(*deep.payload.find("solutions")->as_array()[0].find("proof")).find("down(0)") !=
                           std::string::npos,
                   "deterministic recursion moves and releases proof frames");
  // 失敗枝で max_proof_nodes に到達しても、バックトラック後の別解枝で node_count が正しく復元される。
  JsonValue trunc_bt = make_kb_args(rec_kb, "branch(X)");
  trunc_bt.set("max_proof_nodes", std::int64_t{5});
  const auto tb_res = tool_reason(trunc_bt, cfg);
  const JsonValue& tb_sol = tb_res.payload.find("solutions")->as_array()[0];
  mosa_test::check(tb_res.payload.get_string("status") == "proved" &&
                       contains_string(tb_sol.find("facts_used"), "ok(done)"),
                   "truncated failed branch restores proof node budget on backtrack");
}

void test_what_if_overlay_safety_and_indicators() {
  McpServerConfig cfg;
  // 複数の initialization/1 を含む add_clauses は GC ストレス下でも安全に動作する。
  JsonValue init_args = make_kb_args(":- dynamic(log/1).\np(1).\n", "findall(X, (p(X) ; log(X)), L)");
  init_args.set("add_clauses",
                "p(2).\n"
                ":- initialization(assertz(log(first))).\n"
                ":- initialization(assertz(log(second))).\n");
  const auto init_res = tool_what_if(init_args, cfg);
  mosa_test::check(init_res.payload.get_string("status") == "ok" &&
                       init_res.payload.get_int("added_clause_count") == 1 &&
                       dump_json(*init_res.payload.find("hypothetical")).find("second") != std::string::npos,
                   "what_if add_clauses supports multiple initializations safely");
  // 組込再定義・モジュール付ディレクティブ・非 callable 数値葉は拒否される。
  for (const std::string_view bad : {"true :- fail.\n", "user:(:- true).\n", "foo :- 1.\n"}) {
    JsonValue bad_args = make_kb_args("p(1).", "p(X)");
    bad_args.set("add_clauses", bad);
    const auto bad_res = tool_what_if(bad_args, cfg);
    mosa_test::check(bad_res.payload.get_string("status") == "overlay_error",
                     "what_if add_clauses rejects invalid or builtin-redefining clause");
  }
  // p/65537（uint16 切り詰めで p/1 に化ける値）や範囲外・BigInt・組込指示子は拒否される。
  for (const std::string_view bad_pi : {"p/65537", "p/1025", "p/-1", "p/999999999999999999999999", "true/0"}) {
    JsonValue bad_rem = make_kb_args("p(1).", "p(X)");
    JsonValue list = JsonValue::array();
    list.push(bad_pi);
    bad_rem.set("remove_predicates", std::move(list));
    const auto res = tool_what_if(bad_rem, cfg);
    mosa_test::check(res.payload.get_string("status") == "overlay_error",
                     "what_if remove_predicates rejects invalid/overflow/builtin indicator");
  }
  // DCG 指示子 g//0 で g/2 を削除できる。
  JsonValue dcg_rem = make_kb_args("g --> [a].\n", "phrase(g, [a])");
  JsonValue dcg_list = JsonValue::array();
  dcg_list.push("g//0");
  dcg_rem.set("remove_predicates", std::move(dcg_list));
  const auto dcg_res = tool_what_if(dcg_rem, cfg);
  mosa_test::check(dcg_res.payload.get_string("status") == "ok" &&
                       dcg_res.payload.get_int("removed_clause_count") == 1 &&
                       dcg_res.payload.find("hypothetical")->get_string("status") == "exception",
                   "what_if remove_predicates supports Name//Arity");
}

void test_heap_schemas_and_overlay_limits() {
  McpServerConfig cfg;
  // diagnose ロード時ヒープ枯渇でも diagnose スキーマと途中 stdout が維持される。
  JsonValue diag_oom = make_kb_args("big(L) :- big([1,2,3,4,5|L]).\n:- write('BEFORE_OOM'), big(L).\n", "true");
  diag_oom.set("heap_max_mib", std::int64_t{1});
  diag_oom.set("max_steps", std::int64_t{5000000});
  const auto d_oom = tool_diagnose(diag_oom, cfg);
  mosa_test::check(d_oom.payload.get_string("status") == "heap_limit_exceeded" &&
                       d_oom.payload.find("failed_attempts") != nullptr &&
                       d_oom.payload.find("error")->get_string("kind") == "heap_limit_exceeded" &&
                       d_oom.payload.get_string("stdout") == "BEFORE_OOM",
                   "diagnose load OOM keeps diagnose schema and stdout");
  // what_if オーバーレイ時ヒープ枯渇・ステップ上限・halt が適切なステータスを返す。
  JsonValue wi_oom = make_kb_args("ok.", "ok");
  wi_oom.set("add_clauses", "big(L) :- big([1,2,3,4,5|L]).\n:- write('WI_OOM'), big(L).\n");
  wi_oom.set("heap_max_mib", std::int64_t{1});
  wi_oom.set("max_steps", std::int64_t{5000000});
  const auto w_oom = tool_what_if(wi_oom, cfg);
  mosa_test::check(w_oom.payload.get_string("status") == "heap_limit_exceeded" &&
                       w_oom.payload.get_string("query") == "ok" &&
                       w_oom.payload.find("error")->get_string("kind") == "heap_limit_exceeded" &&
                       w_oom.payload.get_string("stdout") == "WI_OOM",
                   "what_if overlay OOM keeps what_if schema and stdout");
  JsonValue wi_loop = make_kb_args("ok.", "ok");
  wi_loop.set("add_clauses", ":- repeat, fail.\n");
  wi_loop.set("max_steps", std::int64_t{500});
  mosa_test::check(tool_what_if(wi_loop, cfg).payload.get_string("status") == "step_limit_exceeded",
                   "what_if add_clauses loop reports step_limit_exceeded");
  JsonValue wi_halt = make_kb_args("ok.", "ok");
  wi_halt.set("add_clauses", ":- halt(2).\n");
  mosa_test::check(tool_what_if(wi_halt, cfg).payload.get_string("status") == "halted",
                   "what_if add_clauses halt reports halted");
}

void test_whole_doubles_and_include_singleton() {
  McpServerConfig cfg;
  // 整数値の浮動小数点数（2.0, 1e5）を受理し、非整数（2.5）と範囲外（1e30）を拒否する。
  JsonValue dbl_ok = make_kb_args("a(1). a(2). a(3).", "a(X)");
  dbl_ok.set("limit", 2.0);
  dbl_ok.set("max_steps", 1e5);
  const auto dbl_res = tool_reason(dbl_ok, cfg);
  mosa_test::check(!dbl_res.invalid_params && dbl_res.payload.get_int("solution_count") == 2,
                   "whole double accepted for integer options");
  JsonValue dbl_bad = make_kb_args("a(1).", "a(X)");
  dbl_bad.set("limit", 2.5);
  mosa_test::check(tool_reason(dbl_bad, cfg).invalid_params, "fractional double rejected for integer option");
  JsonValue dbl_big = make_kb_args("a(1).", "a(X)");
  dbl_big.set("max_steps", 1e30);
  mosa_test::check(tool_reason(dbl_big, cfg).invalid_params, "out-of-range double rejected for integer option");
  // kb_file + include 先のシングルトン警告に file フィールドが付く。
  namespace fs = std::filesystem;
  const fs::path base = fs::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "mcp_singleton_file";
  fs::remove_all(base);
  fs::create_directories(base);
  {
    std::ofstream f(base / "sub.pl");
    f << "sub_p(LoneVar).\n";
  }
  {
    std::ofstream f(base / "main.pl");
    f << ":- include('sub.pl').\nmain_p :- sub_p(1).\n";
  }
  McpServerConfig dir_cfg;
  dir_cfg.allowed_dirs.push_back(fs::weakly_canonical(base));
  JsonValue check_args = JsonValue::object();
  check_args.set("kb_file", mosa::utf8_from_path(base / "main.pl"));
  const auto chk = tool_check_kb(check_args, dir_cfg);
  const JsonValue* warns = chk.payload.find("warnings");
  bool saw_sub_file = false;
  if (warns != nullptr && warns->is_array()) {
    for (const JsonValue& w : warns->as_array()) {
      const auto file = w.get_string("file").value_or("");
      if (w.get_string("variable") == "LoneVar" && file.find("sub.pl") != std::string_view::npos) saw_sub_file = true;
    }
  }
  mosa_test::check(saw_sub_file, "check_kb attaches file path to singleton warning from included file");
  fs::remove_all(base);
}

void test_check_kb_strict_validation() {
  McpServerConfig cfg;
  // 組込再定義・非 callable 本体・失敗ディレクティブは reason と同様に check_kb でも ok=false になる。
  for (const std::string_view bad_kb : {"true :- fail.\n", "foo :- 1.\n", ":- fail.\n"}) {
    const auto res = tool_check_kb(make_kb_args(bad_kb), cfg);
    mosa_test::check(!res.payload.get_bool("ok").value_or(true), "check_kb rejects invalid clause or failed directive");
  }
  // 正常な一般ディレクティブがあっても未定義 export は warning へ降格せず error (ok=false) になる。
  const auto mod_undef = tool_check_kb(make_kb_args(":- module(m, [ghost/1]).\n:- true.\n"), cfg);
  mosa_test::check(!mod_undef.payload.get_bool("ok").value_or(true) &&
                       dump_json(*mod_undef.payload.find("errors")).find("undefined_export") != std::string::npos,
                   "check_kb reports undefined_export as error even with directive");
  // ディレクティブで動的に定義された export 述語は ok=true になる。
  const auto mod_dyn = tool_check_kb(make_kb_args(":- module(m, [p/1]).\n:- dynamic(p/1).\n:- assertz(p(1)).\n"), cfg);
  mosa_test::check(mod_dyn.payload.get_bool("ok").value_or(false),
                   "check_kb accepts exported predicate defined by directive");
}

void test_diagnose_empty_dynamic_and_char_conv() {
  McpServerConfig cfg;
  // 生きた節が 0 件の動的述語も missing_facts に含まれる。
  JsonValue dyn_args = make_kb_args(":- dynamic(fact/1).\nok(X) :- fact(X).\n", "ok(z)");
  dyn_args.set("mode", "what_needs");
  const auto dyn_res = tool_diagnose(dyn_args, cfg);
  mosa_test::check(dyn_res.payload.get_string("status") == "disproved" &&
                       contains_string(dyn_res.payload.find("missing_facts"), "fact(z)"),
                   "diagnose empty dynamic predicate reports missing_facts");
  // char_conversion が有効なときも終止符判定が Reader と一致する。
  const auto cc_res = tool_reason(
      make_kb_args(":- set_prolog_flag(char_conversion, on), char_conversion('!', '.').\nok.\n", "ok!"), cfg);
  mosa_test::check(cc_res.payload.get_string("status") == "proved",
                   "prepare_query respects char_conversion for full stop detection");
}

void test_what_if_modules_multifile_and_diff_dedup() {
  McpServerConfig cfg;
  const std::string mod_kb = ":- module(m, [p/1]).\np(1). p(2).\n";
  // user に自動取り込みされたモジュール述語を remove_predicates（ピリオド付き含む）で削除できる。
  JsonValue rem_mod = make_kb_args(mod_kb, "p(X)");
  JsonValue rem_mod_list = JsonValue::array();
  rem_mod_list.push("p/1.");
  rem_mod.set("remove_predicates", std::move(rem_mod_list));
  const auto rem_mod_res = tool_what_if(rem_mod, cfg);
  mosa_test::check(rem_mod_res.payload.get_string("status") == "ok" &&
                       rem_mod_res.payload.get_int("removed_clause_count") == 2 &&
                       rem_mod_res.payload.find("hypothetical")->get_string("status") == "exception",
                   "what_if remove_predicates resolves imported module predicate and accepts trailing period");
  // 同モジュール述語から remove_clauses で 1 節だけ削除できる。
  JsonValue rem_mod_c = make_kb_args(mod_kb, "p(X)");
  JsonValue rem_mod_c_list = JsonValue::array();
  rem_mod_c_list.push("p(1)");
  rem_mod_c.set("remove_clauses", std::move(rem_mod_c_list));
  const auto rem_mod_c_res = tool_what_if(rem_mod_c, cfg);
  mosa_test::check(rem_mod_c_res.payload.get_int("removed_clause_count") == 1 &&
                       rem_mod_c_res.payload.find("hypothetical")->get_int("solution_count") == 1,
                   "what_if remove_clauses resolves imported module predicate");
  // 組込述語に対する remove_clauses はエラーとして拒否する。
  JsonValue rem_bi = make_kb_args("p(1).", "p(X)");
  JsonValue rem_bi_list = JsonValue::array();
  rem_bi_list.push("true");
  rem_bi.set("remove_clauses", std::move(rem_bi_list));
  mosa_test::check(tool_what_if(rem_bi, cfg).payload.get_string("status") == "overlay_error",
                   "what_if remove_clauses rejects built-in predicate");
  // multifile 述語も replace_clauses で既存節が置換される。
  JsonValue mf_rep = make_kb_args(":- multifile(p/1).\np(1).\n", "p(X)");
  mf_rep.set("replace_clauses", "p(99).\n");
  const auto mf_res = tool_what_if(mf_rep, cfg);
  mosa_test::check(mf_res.payload.find("hypothetical")->get_int("solution_count") == 1 &&
                       contains_string(mf_res.payload.find("lost_answers"), "X = 1") &&
                       contains_string(mf_res.payload.find("gained_answers"), "X = 99"),
                   "what_if replace_clauses replaces multifile predicate");
  // DCG 規則も remove_clauses で削除できる。
  JsonValue dcg_rem = make_kb_args("g --> [a].\ng --> [b].\n", "phrase(g, X)");
  JsonValue dcg_list = JsonValue::array();
  dcg_list.push("g --> [a]");
  dcg_rem.set("remove_clauses", std::move(dcg_list));
  const auto dcg_res = tool_what_if(dcg_rem, cfg);
  mosa_test::check(dcg_res.payload.get_int("removed_clause_count") == 1 &&
                       dcg_res.payload.find("hypothetical")->get_int("solution_count") == 1,
                   "what_if remove_clauses supports DCG rules");
  // 同一解が複数回得られても gained_answers は重複排除される。
  JsonValue dup = make_kb_args(":- dynamic(a/0).\n:- dynamic(b/0).\np :- a.\np :- b.\n", "p");
  dup.set("add_clauses", "a. b.\n");
  const auto dup_res = tool_what_if(dup, cfg);
  const JsonValue* gained = dup_res.payload.find("gained_answers");
  mosa_test::check(dup_res.payload.get_string("status") == "ok" &&
                       dup_res.payload.find("hypothetical")->get_int("solution_count") == 2 &&
                       gained != nullptr && gained->as_array().size() == 1,
                   "what_if gained_answers deduplicates repeated identical answers");
}

void test_bindings_large_terms_and_var_names() {
  McpServerConfig cfg;
  // bindings はクエリ変数名を保持し、別々の未束縛変数に同一 _G1 を衝突させない。
  const auto vars = tool_reason(make_kb_args("ok.", "X = f(A, _), Y = g(_)"), cfg);
  mosa_test::check(vars.payload.get_string("status") == "proved", "var binding query proved");
  if (const JsonValue* sols = vars.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    const JsonValue* b = sols->as_array()[0].find("bindings");
    mosa_test::check(b != nullptr && b->get_string("A") == "A" && b->get_string("X") == "f(A,_G1)" &&
                         b->get_string("Y") == "g(_G2)",
                     "bindings keep query var name A and distinct _G1/_G2");
  }
  // 64 KiB 超のアトムでも偽 OOM にならず bindings と exception.term を整形できる。
  const std::string big_kb =
      "dup(0, S, S) :- !.\n"
      "dup(N, S, Out) :- N > 0, N1 is N - 1, atom_concat(S, S, S2), dup(N1, S2, Out).\n"
      "big_atom(A) :- dup(13, 'aaaaaaaaaa', A).\n"
      "big_throw :- big_atom(A), throw(A).\n";
  const auto big_ok = tool_reason(make_kb_args(big_kb, "big_atom(X)"), cfg);
  mosa_test::check(big_ok.payload.get_string("status") == "proved", "80 KiB atom binding succeeds without fake OOM");
  if (const JsonValue* sols = big_ok.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    const auto x_val = sols->as_array()[0].find("bindings")->get_string("X").value_or("");
    mosa_test::check(x_val.size() >= 81920, "80 KiB atom preserved in bindings");
  }
  const auto big_ex = tool_reason(make_kb_args(big_kb, "big_throw"), cfg);
  mosa_test::check(big_ex.payload.get_string("status") == "exception" &&
                       big_ex.payload.find("error")->get_string("term").value_or("").size() >= 81920,
                   "80 KiB atom exception succeeds without fake OOM");
}

void test_limit_cutoff_cleanup_and_char_conv_dot() {
  McpServerConfig cfg;
  // limit 打ち切り時も setup_call_cleanup/3 の後始末（出力・例外）が確実に実行される。
  const std::string scc_kb =
      "gen(1). gen(2).\n"
      "run_out(X) :- setup_call_cleanup(true, gen(X), write('CLEANED')).\n"
      "run_err(X) :- setup_call_cleanup(true, gen(X), throw(cleanup_boom)).\n";
  JsonValue lim_out = make_kb_args(scc_kb, "run_out(X)");
  lim_out.set("limit", std::int64_t{1});
  const auto r_out = tool_reason(lim_out, cfg);
  mosa_test::check(r_out.payload.get_string("status") == "proved" && r_out.payload.get_string("stdout") == "CLEANED",
                   "reason limit cutoff runs setup_call_cleanup output");
  const auto d_out = tool_diagnose(make_kb_args(scc_kb, "run_out(X)"), cfg);
  mosa_test::check(d_out.payload.get_string("status") == "proved" && d_out.payload.get_string("stdout") == "CLEANED",
                   "diagnose runs setup_call_cleanup output");
  JsonValue lim_err = make_kb_args(scc_kb, "run_err(X)");
  lim_err.set("limit", std::int64_t{1});
  const auto r_err = tool_reason(lim_err, cfg);
  mosa_test::check(r_err.payload.get_string("status") == "exception" &&
                       dump_json(*r_err.payload.find("error")).find("cleanup_boom") != std::string::npos,
                   "reason limit cutoff propagates setup_call_cleanup exception");

  // char_conversion('.', 'a') 下でも合成終止符が誤変換されず reason / what_if が通る。
  const std::string cc_kb = "ok.\np(1).\n:- set_prolog_flag(char_conversion, on), char_conversion('.', 'a').\n";
  mosa_test::check(tool_reason(make_kb_args(cc_kb, "ok"), cfg).payload.get_string("status") == "proved",
                   "reason works when char_conversion remaps '.'");
  JsonValue cc_rp = make_kb_args(cc_kb, "p(X)");
  JsonValue rp_list = JsonValue::array();
  rp_list.push("p/1");
  cc_rp.set("remove_predicates", std::move(rp_list));
  mosa_test::check(tool_what_if(cc_rp, cfg).payload.get_int("removed_clause_count") == 1,
                   "what_if remove_predicates works when char_conversion remaps '.'");
  JsonValue cc_rc = make_kb_args(cc_kb, "p(X)");
  JsonValue rc_list = JsonValue::array();
  rc_list.push("p(1)");
  cc_rc.set("remove_clauses", std::move(rc_list));
  mosa_test::check(tool_what_if(cc_rc, cfg).payload.get_int("removed_clause_count") == 1,
                   "what_if remove_clauses works when char_conversion remaps '.'");
}

void test_what_if_lib_count_and_declared_only_remove() {
  McpServerConfig cfg;
  // add_clauses 内の use_module(library(...)) の節は added_clause_count に混入しない。
  JsonValue lib_add = make_kb_args("base(1).\n", "p(X)");
  lib_add.set("add_clauses", ":- use_module(library(lists)).\np(X) :- member(X, [1, 2]).\n");
  const auto lib_res = tool_what_if(lib_add, cfg);
  mosa_test::check(lib_res.payload.get_string("status") == "ok" &&
                       lib_res.payload.get_int("added_clause_count") == 1 &&
                       lib_res.payload.find("hypothetical")->get_int("solution_count") == 2,
                   "what_if added_clause_count excludes imported library clauses");
  // multifile 宣言のみの空述語も remove_predicates で未定義（existence_error）へ戻せる。
  JsonValue decl_rem = make_kb_args(":- multifile(empty_mf/1).\n", "empty_mf(1)");
  JsonValue decl_list = JsonValue::array();
  decl_list.push("empty_mf/1");
  decl_rem.set("remove_predicates", std::move(decl_list));
  const auto decl_res = tool_what_if(decl_rem, cfg);
  mosa_test::check(decl_res.payload.get_string("status") == "ok" &&
                       decl_res.payload.find("baseline")->get_string("status") == "false" &&
                       decl_res.payload.find("hypothetical")->get_string("status") == "exception",
                   "what_if remove_predicates clears declared-only empty predicate");
}

void test_what_if_module_kb_and_local_ops() {
  McpServerConfig cfg;
  const std::string mod_kb =
      ":- module(m, [p/1]).\n"
      ":- op(500, xfx, rel).\n"
      "p(X) :- h(X).\n"
      "h(a rel 1).\n"
      "h(b rel 2).\n";
  // 公開述語の replace_clauses / add_clauses が user との import_into 衝突を起こさない。
  JsonValue rep = make_kb_args(mod_kb, "p(X)");
  rep.set("replace_clauses", "p(99).\n");
  const auto rep_res = tool_what_if(rep, cfg);
  mosa_test::check(rep_res.payload.get_string("status") == "ok" &&
                       contains_string(rep_res.payload.find("gained_answers"), "X = 99"),
                   "what_if replace_clauses works on module-defining KB");
  JsonValue add_pub = make_kb_args(mod_kb, "p(X)");
  add_pub.set("add_clauses", "p(77).\n");
  const auto add_pub_res = tool_what_if(add_pub, cfg);
  mosa_test::check(add_pub_res.payload.get_string("status") == "ok" &&
                       add_pub_res.payload.get_int("added_clause_count") == 1 &&
                       contains_string(add_pub_res.payload.find("gained_answers"), "X = 77"),
                   "what_if add_clauses works on module-defining KB");
  // 非公開述語・モジュールローカル演算子に対する add/replace/remove がモジュール文脈で動く。
  JsonValue add_priv = make_kb_args(mod_kb, "p(X)");
  add_priv.set("add_clauses", "h(c rel 3).\n");
  const auto add_priv_res = tool_what_if(add_priv, cfg);
  mosa_test::check(add_priv_res.payload.get_string("status") == "ok" &&
                       add_priv_res.payload.find("hypothetical")->get_int("solution_count") == 3,
                   "what_if add_clauses targets private predicate with module-local op");
  JsonValue rem_priv = make_kb_args(mod_kb, "p(X)");
  JsonValue rem_c = JsonValue::array();
  rem_c.push("h(a rel 1)");
  rem_priv.set("remove_clauses", std::move(rem_c));
  const auto rem_priv_res = tool_what_if(rem_priv, cfg);
  mosa_test::check(rem_priv_res.payload.get_string("status") == "ok" &&
                       rem_priv_res.payload.get_int("removed_clause_count") == 1 &&
                       rem_priv_res.payload.find("hypothetical")->get_int("solution_count") == 1,
                   "what_if remove_clauses resolves private predicate with module-local op");
  JsonValue rem_p = make_kb_args(mod_kb, "p(X)");
  JsonValue rem_pl = JsonValue::array();
  rem_pl.push("h/1");
  rem_p.set("remove_predicates", std::move(rem_pl));
  const auto rem_p_res = tool_what_if(rem_p, cfg);
  mosa_test::check(rem_p_res.payload.get_string("status") == "ok" &&
                       rem_p_res.payload.get_int("removed_clause_count") == 2 &&
                       rem_p_res.payload.find("hypothetical")->get_string("status") == "exception",
                   "what_if remove_predicates resolves private predicate in module KB");
  // add_clauses 内で export/1 した新規述語が user クエリから見える。
  JsonValue exp_add = make_kb_args(mod_kb, "q(X)");
  exp_add.set("add_clauses", ":- export(q/1).\nq(42).\n");
  const auto exp_res = tool_what_if(exp_add, cfg);
  mosa_test::check(exp_res.payload.get_string("status") == "ok" &&
                       exp_res.payload.find("hypothetical")->get_string("status") == "proved",
                   "what_if add_clauses re-imports newly exported predicate into user");
}

void test_diagnose_abort_summaries() {
  McpServerConfig cfg;
  const auto check_not_disproved = [](const JsonValue& payload, std::string_view expected_status, const char* label) {
    const auto st = payload.get_string("status").value_or("");
    const auto sum = payload.get_string("summary").value_or("");
    mosa_test::check(st == expected_status && !sum.empty() && sum.find("不成立") == std::string_view::npos &&
                         sum.find("was disproved") == std::string_view::npos,
                     label);
  };
  for (const std::string_view lang : {"ja", "en"}) {
    JsonValue d_step = make_kb_args("loop :- repeat, fail.\n", "loop");
    d_step.set("max_steps", std::int64_t{300});
    d_step.set("message_language", lang);
    check_not_disproved(tool_diagnose(d_step, cfg).payload, "step_limit_exceeded", "diagnose step_limit summary");
    JsonValue d_ex = make_kb_args("boom :- throw(err).\n", "boom");
    d_ex.set("message_language", lang);
    check_not_disproved(tool_diagnose(d_ex, cfg).payload, "exception", "diagnose exception summary");
    JsonValue d_halt = make_kb_args("stop :- halt(3).\n", "stop");
    d_halt.set("message_language", lang);
    check_not_disproved(tool_diagnose(d_halt, cfg).payload, "halted", "diagnose halted summary");
    JsonValue d_oom = make_kb_args("big(L) :- big([1,2,3,4,5|L]).\n", "big(L)");
    d_oom.set("heap_max_mib", std::int64_t{1});
    d_oom.set("max_steps", std::int64_t{5000000});
    d_oom.set("message_language", lang);
    check_not_disproved(tool_diagnose(d_oom, cfg).payload, "heap_limit_exceeded", "diagnose heap_limit summary");
  }
}

void test_disable_stdin_and_oom_has_more() {
  McpServerConfig cfg;
  {
    std::istringstream empty_in;
    std::streambuf* const orig_buf = std::cin.rdbuf(empty_in.rdbuf());
    const auto orig_state = std::cin.rdstate();
    struct CinRestore {
      std::streambuf* buf;
      std::ios::iostate st;
      ~CinRestore() {
        std::cin.rdbuf(buf);
        std::cin.clear(st);
      }
    } restore{orig_buf, orig_state};
    std::cin.clear();
    (void)std::cin.get();
    mosa_test::check(std::cin.eof(), "precondition: std::cin is at eof");
    const auto io_res = tool_reason(
        make_kb_args("ok.",
                     "stream_property(user_input, end_of_stream(E0)), at_end_of_stream(user_input), "
                     "get_char(A), get_char(B), read(C), read(D), stream_property(user_input, end_of_stream(E1))"),
        cfg);
    mosa_test::check(io_res.payload.get_string("status") == "proved", "disable_stdin repeated reads succeed");
    if (const JsonValue* sols = io_res.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
      const JsonValue* b = sols->as_array()[0].find("bindings");
      mosa_test::check(b != nullptr && b->get_string("E0") == "at" && b->get_string("A") == "end_of_file" &&
                           b->get_string("B") == "end_of_file" && b->get_string("C") == "end_of_file" &&
                           b->get_string("D") == "end_of_file" && b->get_string("E1") == "past",
                       "disable_stdin reports end_of_stream=at initially and end_of_file repeatedly");
    }
    mosa_test::check(std::cin.eof(), "disable_stdin does not call standard_input_clear on host std::cin");
  }
  JsonValue oom2 = make_kb_args("p(ok).\np(L) :- big(L).\nbig(L) :- big([1,2,3,4,5|L]).\n", "p(X)");
  oom2.set("limit", std::int64_t{2});
  oom2.set("heap_max_mib", std::int64_t{1});
  oom2.set("max_steps", std::int64_t{5000000});
  const auto oom2_res = tool_reason(oom2, cfg);
  mosa_test::check(oom2_res.payload.get_string("status") == "heap_limit_exceeded" &&
                       oom2_res.payload.get_int("solution_count") == 1 &&
                       !oom2_res.payload.get_bool("has_more").value_or(true),
                   "reason clears has_more when ResourceLimit occurs after first solution");
}

}  // namespace

int main() {
  test_check_kb();
  test_reason_article_and_proof();
  test_reason_backtrack_cut_and_fullwidth();
  test_sandbox_limits_and_library();
  test_diagnose();
  test_what_if_clauses();
  test_what_if_remove_predicates();
  test_catch_and_cleanup_proof_rewind();
  test_diagnose_meta_builtins_and_deep_proof();
  test_what_if_overlay_safety_and_indicators();
  test_heap_schemas_and_overlay_limits();
  test_whole_doubles_and_include_singleton();
  test_check_kb_strict_validation();
  test_diagnose_empty_dynamic_and_char_conv();
  test_what_if_modules_multifile_and_diff_dedup();
  test_bindings_large_terms_and_var_names();
  test_limit_cutoff_cleanup_and_char_conv_dot();
  test_what_if_lib_count_and_declared_only_remove();
  test_what_if_module_kb_and_local_ops();
  test_diagnose_abort_summaries();
  test_disable_stdin_and_oom_has_more();
  return mosa_test::failures();
}
