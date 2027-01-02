// ProofRecorder の上限切り詰め・フレーム解放・深い証明木の単体／回帰テスト（ADR 0033）。
#include "harness.hpp"
#include "mcp/json.hpp"
#include "mcp/proof.hpp"
#include "mcp/sandbox.hpp"
#include "mcp/tools.hpp"
#include "machine/internal.hpp"
#include "mosa/path_text.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

using mosa::McpServerConfig;
using mosa::mcp::CommonOptions;
using mosa::mcp::dump_json;
using mosa::mcp::JsonValue;
using mosa::mcp::McpMachine;
using mosa::mcp::ProofRecorder;
using mosa::mcp::tool_diagnose;
using mosa::mcp::tool_reason;

bool contains_str(const JsonValue* arr, std::string_view needle) {
  if (arr == nullptr || !arr->is_array()) return false;
  for (const JsonValue& item : arr->as_array()) {
    if (item.is_string() && item.as_string().find(needle) != std::string::npos) return true;
  }
  return false;
}

std::string utf8_slash_path(const std::filesystem::path& path) {
  std::string text = mosa::utf8_from_path(path);
  std::replace(text.begin(), text.end(), '\\', '/');
  return text;
}

JsonValue make_args(std::string_view kb, std::string_view query) {
  JsonValue args = JsonValue::object();
  args.set("kb", kb);
  args.set("query", query);
  return args;
}

std::size_t count_proof_nodes(const JsonValue& node) {
  std::size_t count = 1;
  if (const JsonValue* kids = node.find("children"); kids != nullptr && kids->is_array()) {
    for (const JsonValue& child : kids->as_array()) count += count_proof_nodes(child);
  }
  return count;
}

void test_truncation_keeps_root_and_rewinds_flag() {
  McpServerConfig cfg;
  // 非決定的再帰（カットなし）で max_proof_nodes を超えても根側の先祖ノードが残り、空木にならない。
  const std::string anc_kb =
      "edge(a, b). edge(b, c). edge(c, d). edge(d, e). edge(e, f).\n"
      "reach(X, Y) :- edge(X, Y).\n"
      "reach(X, Y) :- edge(X, Z), reach(Z, Y).\n";
  JsonValue anc_args = make_args(anc_kb, "reach(a, f)");
  anc_args.set("max_proof_nodes", std::int64_t{4});
  const auto anc_res = tool_reason(anc_args, cfg);
  mosa_test::check(anc_res.payload.get_string("status") == "proved", "nondet reach proved");
  const JsonValue& anc_sol = anc_res.payload.find("solutions")->as_array()[0];
  const JsonValue* anc_proof = anc_sol.find("proof");
  mosa_test::check(anc_proof != nullptr && anc_proof->find("children") != nullptr &&
                       !anc_proof->find("children")->as_array().empty(),
                   "nondet truncated proof keeps root children");
  mosa_test::check(anc_proof != nullptr && count_proof_nodes(*anc_proof) <= 5,  // query 根 + 最大 4 ノード
                   "nondet truncated proof stays within max_proof_nodes");
  mosa_test::check(anc_proof != nullptr && dump_json(*anc_proof).find("\"truncated\":true") != std::string::npos,
                   "nondet truncated proof marks truncation");
  mosa_test::check(anc_sol.find("rules_used") != nullptr && !anc_sol.find("rules_used")->as_array().empty(),
                   "nondet truncated proof keeps rules_used");

  // 決定的再帰でトップレベル Exit がちょうど max_proof_nodes に重なる深さでも空木にならない。
  const std::string det_kb =
      "down(0) :- !.\n"
      "down(N) :- N > 0, N1 is N - 1, down(N1).\n"
      "branch(X) :- (down(20), fail ; ok(X)).\n"
      "ok(done).\n";
  JsonValue det_args = make_args(det_kb, "down(5)");
  det_args.set("max_proof_nodes", std::int64_t{5});
  const auto det_res = tool_reason(det_args, cfg);
  const JsonValue* det_proof = det_res.payload.find("solutions")->as_array()[0].find("proof");
  mosa_test::check(det_proof != nullptr && !det_proof->find("children")->as_array().empty() &&
                       dump_json(*det_proof).find("down(5)") != std::string::npos,
                   "det truncated proof keeps root down(5)");

  // 失敗枝で切り詰めが発生しても、バックトラック後の短い成功枝には truncated が残らない。
  const std::string bt_kb =
      "edge(a, b). edge(b, c). edge(c, d). edge(d, e). edge(e, f).\n"
      "reach(X, Y) :- edge(X, Y).\n"
      "reach(X, Y) :- edge(X, Z), reach(Z, Y).\n"
      "branch(X) :- (reach(a, f), fail ; ok(X)).\n"
      "ok(done).\n";
  JsonValue bt_args = make_args(bt_kb, "branch(X)");
  bt_args.set("max_proof_nodes", std::int64_t{3});
  const auto bt_res = tool_reason(bt_args, cfg);
  const JsonValue* bt_proof = bt_res.payload.find("solutions")->as_array()[0].find("proof");
  mosa_test::check(bt_proof != nullptr && dump_json(*bt_proof).find("truncated") == std::string::npos,
                   "backtrack after truncated branch clears frame truncated flag");

  JsonValue root_bt = make_args(bt_kb, "(reach(a, f), fail ; ok(X))");
  root_bt.set("max_proof_nodes", std::int64_t{3});
  const auto root_res = tool_reason(root_bt, cfg);
  const JsonValue* root_proof = root_res.payload.find("solutions")->as_array()[0].find("proof");
  mosa_test::check(root_proof != nullptr && dump_json(*root_proof).find("truncated") == std::string::npos,
                   "backtrack after truncated top-level branch clears root truncated flag");
}

void test_no_frame_leak_on_cut_and_throw() {
  McpServerConfig cfg;
  CommonOptions opts;
  opts.kb =
      "sub(1). sub(2).\n"
      "loop(0) :- !.\n"
      "loop(N) :- once(sub(_)), N1 is N - 1, loop(N1).\n"
      "th :- catch((sub(_), throw(e)), e, true).\n";
  opts.max_steps = 100000;
  McpMachine machine(opts, cfg);
  mosa_test::check(machine.load_kb(opts).ok, "load leak-test kb");

  {
    ProofRecorder recorder(500, false, false);
    machine.impl().trace_observer = &recorder;
    const auto stop = machine.machine().query("loop(200).");
    machine.impl().trace_observer = nullptr;
    mosa_test::check(stop.kind == mosa::StopKind::Success, "loop(200) succeeds");
    mosa_test::check(recorder.active_frame_count() == 0, "once/cut loop leaves zero leaked active frames");
  }
  {
    ProofRecorder recorder(500, false, false);
    machine.impl().trace_observer = &recorder;
    const auto stop = machine.machine().query("th.");
    machine.impl().trace_observer = nullptr;
    mosa_test::check(stop.kind == mosa::StopKind::Success, "catch/throw succeeds");
    mosa_test::check(recorder.active_frame_count() == 0, "catch/throw leaves zero leaked active frames");
  }
}

void test_deep_proof_iterative_roundtrip() {
  McpServerConfig cfg;
  const std::string kb =
      "down(0) :- !.\n"
      "down(N) :- N > 0, N1 is N - 1, down(N1).\n";
  JsonValue args = make_args(kb, "down(2500)");
  args.set("max_proof_nodes", std::int64_t{3000});
  args.set("max_steps", std::int64_t{500000});
  const auto res = tool_reason(args, cfg);
  mosa_test::check(res.payload.get_string("status") == "proved", "deep proof 2500 proved");
  const JsonValue* proof = res.payload.find("solutions")->as_array()[0].find("proof");
  mosa_test::check(proof != nullptr, "deep proof present");
  if (proof == nullptr) return;
  const JsonValue copied = *proof;
  const std::string json = dump_json(copied);
  mosa_test::check(json.find("down(0)") != std::string::npos, "deep proof contains leaf down(0)");
}

void test_nested_run_parked_and_portray_isolation() {
  // consult/1 の initialization/1 が run_parked で走っても外側の証明木フレームが破壊・汚染されない。
  namespace fs = std::filesystem;
  const fs::path base = fs::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "mcp_nested_parked";
  fs::remove_all(base);
  fs::create_directories(base);
  const fs::path helper_path = base / "helper.pl";
  {
    std::ofstream f(helper_path);
    f << "init_step.\n:- initialization(init_step).\nloaded_ok.\n";
  }
  McpServerConfig dir_cfg;
  dir_cfg.allowed_dirs.push_back(fs::weakly_canonical(base));
  const std::string kb =
      "after_ok.\n"
      "outer :- consult('" + utf8_slash_path(helper_path) + "'), after_ok.\n";
  const auto parked_res = tool_reason(make_args(kb, "outer"), dir_cfg);
  mosa_test::check(parked_res.payload.get_string("status") == "proved", "consult inside query proved");
  if (const JsonValue* sols = parked_res.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    const JsonValue& sol = sols->as_array()[0];
    const std::string proof_txt = dump_json(*sol.find("proof"));
    mosa_test::check(contains_str(sol.find("rules_used"), "outer/0#1") &&
                         contains_str(sol.find("facts_used"), "after_ok") &&
                         proof_txt.find("init_step") == std::string::npos,
                     "run_parked does not clobber or pollute outer proof");
  }
  fs::remove_all(base);

  // 非決定的 portray/1 の呼び出しが証明木を汚染せず、active_frame_count もリークしない。
  McpServerConfig cfg;
  const std::string pkb =
      "portray_helper.\nportray_helper.\n"
      "portray(foo) :- portray_helper, write('CUSTOM').\n"
      "done.\n"
      "main :- print(foo), done.\n";
  const auto pres = tool_reason(make_args(pkb, "main"), cfg);
  mosa_test::check(pres.payload.get_string("status") == "proved" && pres.payload.get_string("stdout") == "CUSTOM",
                   "print/1 with portray runs");
  if (const JsonValue* sols = pres.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    const JsonValue& sol = sols->as_array()[0];
    const std::string proof_txt = dump_json(*sol.find("proof"));
    mosa_test::check(contains_str(sol.find("facts_used"), "done") &&
                         contains_str(sol.find("rules_used"), "main/0#1") &&
                         proof_txt.find("portray_helper") == std::string::npos,
                     "portray/1 does not pollute proof tree");
  }
  CommonOptions opts;
  opts.kb = pkb;
  McpMachine mach(opts, cfg);
  mosa_test::check(mach.load_kb(opts).ok, "load portray leak kb");
  ProofRecorder recorder(500, false, false);
  mach.impl().trace_observer = &recorder;
  const auto stop = mach.machine().query("print(foo).");
  mach.impl().trace_observer = nullptr;
  mosa_test::check(stop.kind == mosa::StopKind::Success && recorder.active_frame_count() == 0,
                   "nondet portray/1 leaks zero active frames");
}

void test_diagnose_negation_polarity_and_unboxed_clause() {
  McpServerConfig cfg;
  // 単一否定内（奇数深さ）の失敗は否定成功の原因であり missing_facts に誤計上しない。二重否定（偶数深さ）は計上する。
  const std::string neg_kb =
      "blocked(b).\n"
      "fact(a).\n"
      "ok(X) :- \\+ blocked(X), fact(X).\n"
      "dbl(X) :- \\+ \\+ fact(X).\n";
  JsonValue w_args = make_args(neg_kb, "ok(z)");
  w_args.set("mode", "what_needs");
  const auto w_res = tool_diagnose(w_args, cfg);
  mosa_test::check(w_res.payload.get_string("status") == "disproved" &&
                       contains_str(w_res.payload.find("missing_facts"), "fact(z)") &&
                       !contains_str(w_res.payload.find("missing_facts"), "blocked(z)") &&
                       dump_json(*w_res.payload.find("failed_attempts")).find("blocked(z)") == std::string::npos,
                   "diagnose excludes failed goal inside odd negation");
  JsonValue d_args = make_args(neg_kb, "dbl(z)");
  d_args.set("mode", "what_needs");
  const auto d_res = tool_diagnose(d_args, cfg);
  mosa_test::check(d_res.payload.get_string("status") == "disproved" &&
                       contains_str(d_res.payload.find("missing_facts"), "fact(z)"),
                   "diagnose keeps failed goal inside double negation");
  const auto b_res = tool_diagnose(make_args(neg_kb, "ok(b)"), cfg);
  mosa_test::check(b_res.payload.get_string("status") == "disproved" &&
                       contains_str(b_res.payload.find("blocking_negations"), "blocked(b)"),
                   "diagnose still records blocking negation when negated goal succeeds");

  // 箱が開かない Lib:(G1, G2) の内側節が外側フレーム（p/2）のメタ情報を上書きしない。
  const std::string lib_kb =
      ":- use_module(library(lists)).\n"
      "p(X, Y) :- lists:(member(X, [1]), member(Y, [2])).\n"
      "q(L) :- findall(X, lists:(member(X, [1, 2])), L).\n";
  const auto lib_res = tool_reason(make_args(lib_kb, "p(X, Y)"), cfg);
  mosa_test::check(lib_res.payload.get_string("status") == "proved", "qualified compound lib call proved");
  if (const JsonValue* sols = lib_res.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    const JsonValue& sol = sols->as_array()[0];
    const JsonValue& p_node = sol.find("proof")->find("children")->as_array()[0];
    mosa_test::check(contains_str(sol.find("rules_used"), "p/2#1") && p_node.get_string("predicate") == "p/2" &&
                         p_node.get_string("kind") == "rule",
                     "unboxed inner library clause does not overwrite outer p/2 frame");
  }
  JsonValue bi_args = make_args(lib_kb, "q(L)");
  bi_args.set("include_builtins", true);
  const auto bi_res = tool_reason(bi_args, cfg);
  mosa_test::check(bi_res.payload.get_string("status") == "proved", "findall with qualified lib call proved");
  if (const JsonValue* sols = bi_res.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    const JsonValue& q_node = sols->as_array()[0].find("proof")->find("children")->as_array()[0];
    const JsonValue* q_kids = q_node.find("children");
    mosa_test::check(q_kids != nullptr && !q_kids->as_array().empty() &&
                         q_kids->as_array()[0].get_string("kind") == "builtin",
                     "unboxed inner clause inside findall does not overwrite builtin frame");
  }
}

void test_findall_proof_preservation() {
  McpServerConfig cfg;
  const std::string fa_kb =
      "a(1). a(2).\n"
      "b(1, x). b(1, y). b(2, z).\n"
      "p(L) :- findall(X, a(X), L).\n"
      "p4(L) :- findall(X, a(X), L, [tail]).\n"
      "nested(All) :- findall(X-Ys, (a(X), findall(Y, b(X, Y), Ys)), All).\n"
      "empty(L) :- findall(X, b(99, X), L).\n";
  const auto fa = tool_reason(make_args(fa_kb, "p(L)"), cfg);
  mosa_test::check(fa.payload.get_string("status") == "proved", "findall/3 proved");
  if (const JsonValue* sols = fa.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    const JsonValue& s = sols->as_array()[0];
    const std::string ptxt = dump_json(*s.find("proof"));
    mosa_test::check(contains_str(s.find("facts_used"), "a(1)") && contains_str(s.find("facts_used"), "a(2)") &&
                         ptxt.find("a(1)") != std::string::npos && ptxt.find("a(2)") != std::string::npos,
                     "findall/3 preserves inner facts in proof and facts_used");
  }
  JsonValue fa_bi = make_args(fa_kb, "p(L)");
  fa_bi.set("include_builtins", true);
  const auto fa_bi_res = tool_reason(fa_bi, cfg);
  if (const JsonValue* sols = fa_bi_res.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    const JsonValue& p_node = sols->as_array()[0].find("proof")->find("children")->as_array()[0];
    const JsonValue* p_kids = p_node.find("children");
    const std::string kid0 = (p_kids != nullptr && !p_kids->as_array().empty()) ? dump_json(p_kids->as_array()[0]) : "";
    mosa_test::check(kid0.find("findall") != std::string::npos && kid0.find("a(1)") != std::string::npos &&
                         kid0.find("a(2)") != std::string::npos,
                     "findall/3 with include_builtins attaches inner proof under builtin node");
  }
  const auto fa_diag = tool_diagnose(make_args(fa_kb, "p(L)"), cfg);
  mosa_test::check(fa_diag.payload.get_string("status") == "proved" &&
                       contains_str(fa_diag.payload.find("facts_used"), "a(1)") &&
                       contains_str(fa_diag.payload.find("facts_used"), "a(2)"),
                   "diagnose why mode preserves findall/3 facts_used");
  const auto fa4 = tool_reason(make_args(fa_kb, "p4(L)"), cfg);
  if (const JsonValue* sols = fa4.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    mosa_test::check(contains_str(sols->as_array()[0].find("facts_used"), "a(1)") &&
                         contains_str(sols->as_array()[0].find("facts_used"), "a(2)"),
                     "findall/4 preserves inner facts");
  }
  const auto nest = tool_reason(make_args(fa_kb, "nested(All)"), cfg);
  if (const JsonValue* sols = nest.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    const JsonValue* fu = sols->as_array()[0].find("facts_used");
    mosa_test::check(contains_str(fu, "a(1)") && contains_str(fu, "a(2)") && contains_str(fu, "b(1,x)") &&
                         contains_str(fu, "b(1,y)") && contains_str(fu, "b(2,z)"),
                     "nested findall preserves both outer and inner derivations");
  }
  const auto emp = tool_reason(make_args(fa_kb, "empty(L)"), cfg);
  mosa_test::check(emp.payload.get_string("status") == "proved", "empty findall/3 succeeds cleanly");
}

void test_bagof_setof_proof_and_limits() {
  McpServerConfig cfg;
  const std::string bs_kb =
      "e(b, 2). e(a, 1). e(b, 1). e(a, 1).\n"
      "pb(K, L) :- bagof(V, e(K, V), L).\n"
      "ps(K, L) :- setof(V, e(K, V), L).\n"
      "pb_match(K) :- bagof(V, e(K, V), [1]).\n";
  const auto set_res = tool_reason(make_args(bs_kb, "ps(K, L)"), cfg);
  mosa_test::check(set_res.payload.get_string("status") == "proved" &&
                       set_res.payload.get_int("solution_count") == 2,
                   "setof/3 returns 2 witness groups");
  if (const JsonValue* sols = set_res.payload.find("solutions"); sols != nullptr && sols->as_array().size() == 2) {
    const JsonValue& s0 = sols->as_array()[0];  // K = a, L = [1]
    const JsonValue& s1 = sols->as_array()[1];  // K = b, L = [1, 2]
    mosa_test::check(s0.find("bindings")->get_string("K") == "a" &&
                         contains_str(s0.find("facts_used"), "e(a,1)") &&
                         !contains_str(s0.find("facts_used"), "e(b,2)") &&
                         !contains_str(s0.find("facts_used"), "e(b,1)"),
                     "setof/3 group K=a contains only K=a derivations");
    mosa_test::check(s1.find("bindings")->get_string("K") == "b" &&
                         contains_str(s1.find("facts_used"), "e(b,2)") &&
                         contains_str(s1.find("facts_used"), "e(b,1)") &&
                         !contains_str(s1.find("facts_used"), "e(a,1)"),
                     "setof/3 group K=b contains only K=b derivations");
  }
  JsonValue bag_bi = make_args(bs_kb, "pb(K, L)");
  bag_bi.set("include_builtins", true);
  const auto bag_res = tool_reason(bag_bi, cfg);
  if (const JsonValue* sols = bag_res.payload.find("solutions"); sols != nullptr && sols->as_array().size() == 2) {
    const JsonValue& s0 = sols->as_array()[0];  // K = b
    const JsonValue& s1 = sols->as_array()[1];  // K = a
    mosa_test::check(contains_str(s0.find("facts_used"), "e(b,2)") &&
                         !contains_str(s0.find("facts_used"), "e(a,1)") &&
                         contains_str(s1.find("facts_used"), "e(a,1)") &&
                         !contains_str(s1.find("facts_used"), "e(b,2)"),
                     "bagof/3 with include_builtins separates witness proofs cleanly");
  }
  const auto skip_res = tool_reason(make_args(bs_kb, "pb_match(K)"), cfg);
  if (const JsonValue* sols = skip_res.payload.find("solutions"); sols != nullptr && sols->as_array().size() == 1) {
    const JsonValue& s = sols->as_array()[0];
    mosa_test::check(s.find("bindings")->get_string("K") == "a" &&
                         contains_str(s.find("facts_used"), "e(a,1)") &&
                         !contains_str(s.find("facts_used"), "e(b,2)"),
                     "bagof/3 skips mismatched witness group cleanly");
  }
  JsonValue cap_args = make_args("n(1). n(2). n(3). n(4). n(5). n(6).\np(L) :- findall(X, n(X), L).\n", "p(L)");
  cap_args.set("max_proof_nodes", std::int64_t{3});
  const auto cap_res = tool_reason(cap_args, cfg);
  if (const JsonValue* sols = cap_res.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    const JsonValue* pr = sols->as_array()[0].find("proof");
    mosa_test::check(pr != nullptr && count_proof_nodes(*pr) <= 4 &&
                         dump_json(*pr).find("\"truncated\":true") != std::string::npos,
                     "findall/3 respects max_proof_nodes and marks truncation");
  }
}

void test_collect_session_no_leak() {
  McpServerConfig cfg;
  CommonOptions opts;
  opts.kb =
      "e(b, 2). e(a, 1). e(b, 1).\n"
      "cut_bag(K, L) :- bagof(V, e(K, V), L), !.\n"
      "throw_fa :- catch(findall(_, throw(boom), _), boom, true).\n"
      "fail_fa :- (findall(V, e(_, V), [never]) ; true).\n";
  McpMachine mach(opts, cfg);
  mosa_test::check(mach.load_kb(opts).ok, "load collect leak kb");
  for (const std::string_view q : {"cut_bag(K, L).", "throw_fa.", "fail_fa."}) {
    ProofRecorder recorder(500, false, false);
    mach.impl().trace_observer = &recorder;
    const auto stop = mach.machine().query(q);
    mach.impl().trace_observer = nullptr;
    mosa_test::check(stop.kind == mosa::StopKind::Success && recorder.active_frame_count() == 0 &&
                         recorder.active_collect_count() == 0,
                     "collect session leaks zero frames or sessions on cut/throw/fail");
  }
}

const JsonValue* find_attempt(const JsonValue& payload, std::string_view goal_prefix) {
  const JsonValue* arr = payload.find("failed_attempts");
  if (arr == nullptr || !arr->is_array()) return nullptr;
  for (const JsonValue& item : arr->as_array()) {
    const auto g = item.get_string("goal").value_or("");
    if (g.starts_with(goal_prefix)) return &item;
  }
  return nullptr;
}

void test_diagnose_undefined_propagation_and_negation_exception() {
  McpServerConfig cfg;
  // 未定義述語例外が先祖フレームへ伝播しても、未定義述語自身のみ undefined_predicate / missing_facts に入る。
  const auto prop = tool_diagnose(make_args("top :- mid.\nmid :- leaf_undef(42).\n", "top"), cfg);
  const JsonValue* leaf = find_attempt(prop.payload, "leaf_undef(42)");
  const JsonValue* mid = find_attempt(prop.payload, "mid");
  const JsonValue* top = find_attempt(prop.payload, "top");
  mosa_test::check(prop.payload.get_string("status") == "exception" &&
                       contains_str(prop.payload.find("missing_facts"), "leaf_undef(42)") &&
                       !contains_str(prop.payload.find("missing_facts"), "mid") &&
                       !contains_str(prop.payload.find("missing_facts"), "top"),
                   "undefined exception propagation keeps only leaf in missing_facts");
  mosa_test::check(leaf != nullptr && leaf->get_string("reason") == "undefined_predicate" &&
                       leaf->find("clause_tried") == nullptr && mid != nullptr &&
                       mid->get_string("reason") == "exception" && mid->get_int("clause_tried") == 1 &&
                       top != nullptr && top->get_string("reason") == "exception" && top->get_int("clause_tried") == 1,
                   "undefined exception propagation classifies callers as exception with clause_tried");

  // モジュール内の未定義述語伝播と、定義済み規則からの手動 existence_error 送出。
  const auto mod_p = tool_diagnose(make_args(":- module(m, [go/0]).\ngo :- m_missing(7).\n", "go"), cfg);
  mosa_test::check(contains_str(mod_p.payload.find("missing_facts"), "m_missing(7)") &&
                       !contains_str(mod_p.payload.find("missing_facts"), "go"),
                   "module undefined exception marks only missing leaf");
  const auto manual = tool_diagnose(
      make_args("fake :- throw(error(existence_error(procedure, ghost/0), context(fake/0, ''))).\n", "fake"), cfg);
  const JsonValue* fake = find_attempt(manual.payload, "fake");
  mosa_test::check(manual.payload.find("missing_facts")->as_array().empty() && fake != nullptr &&
                       fake->get_string("reason") == "exception",
                   "manual existence_error in defined rule is not misclassified as undefined_predicate");

  // 奇数重の否定内で catch された未定義例外は missing_facts に混入しない。
  const auto neg_ex = tool_diagnose(make_args("p :- \\+ catch(undef_in_neg, _, true).\n", "p"), cfg);
  mosa_test::check(neg_ex.payload.get_string("status") == "disproved" &&
                       !contains_str(neg_ex.payload.find("missing_facts"), "undef_in_neg") &&
                       !neg_ex.payload.find("blocking_negations")->as_array().empty(),
                   "caught undefined exception inside odd negation excluded from missing_facts");

  // findall 内で未捕捉の未定義例外が外へ抜けた場合は葉の未定義述語を保持する。
  const auto fa_ex = tool_diagnose(make_args("p(L) :- findall(X, undef_in_fa(X), L).\n", "p(L)"), cfg);
  mosa_test::check(fa_ex.payload.get_string("status") == "exception" &&
                       contains_str(fa_ex.payload.find("missing_facts"), "undef_in_fa(") &&
                       !contains_str(fa_ex.payload.find("missing_facts"), "p(") &&
                       !contains_str(fa_ex.payload.find("missing_facts"), "findall("),
                   "uncaught undefined exception escaping findall keeps leaf in missing_facts");
}

void test_diagnose_subgoal_failed_and_clause_tried() {
  McpServerConfig cfg;
  const auto r1 = tool_diagnose(make_args("q(1) :- r(1).\nr(2).\n", "q(1)"), cfg);
  const JsonValue* q1 = find_attempt(r1.payload, "q(1)");
  const JsonValue* r1a = find_attempt(r1.payload, "r(1)");
  mosa_test::check(q1 != nullptr && q1->get_string("reason") == "subgoal_failed" && q1->get_int("clause_tried") == 1 &&
                       r1a != nullptr && r1a->get_string("reason") == "no_matching_fact" &&
                       r1a->find("clause_tried") == nullptr,
                   "single-clause rule reports subgoal_failed and clause_tried=1");

  const auto r2 = tool_diagnose(make_args("m(1) :- r(1).\nm(2) :- r(2).\nr(9).\n", "m(1)"), cfg);
  const JsonValue* m1 = find_attempt(r2.payload, "m(1)");
  mosa_test::check(m1 != nullptr && m1->get_string("reason") == "subgoal_failed" && m1->get_int("clause_tried") == 1,
                   "first-clause subgoal fail followed by second-clause head miss keeps clause_tried=1");

  const auto r3 = tool_diagnose(make_args("m(X) :- a(X).\nm(X) :- b(X).\na(2). b(2).\n", "m(1)"), cfg);
  const JsonValue* m2 = find_attempt(r3.payload, "m(1)");
  mosa_test::check(m2 != nullptr && m2->get_string("reason") == "subgoal_failed" && m2->get_int("clause_tried") == 2,
                   "multi-clause subgoal fail records last tried clause ordinal");

  const auto r4 = tool_diagnose(make_args("q(1) :- r(1).\nr(1).\n", "q(2)"), cfg);
  const JsonValue* q2 = find_attempt(r4.payload, "q(2)");
  mosa_test::check(q2 != nullptr && q2->get_string("reason") == "no_matching_clause_head" &&
                       q2->find("clause_tried") == nullptr,
                   "rule head mismatch keeps no_matching_clause_head without clause_tried");

  // max_proof_nodes 超過で suppressed なフレームでも診断用 subgoal_failed / clause_tried を失わない。
  JsonValue r5_args = make_args("a :- b.\nb :- c.\nc :- d(1).\nd(2).\n", "a");
  r5_args.set("max_proof_nodes", std::int64_t{1});
  const auto r5 = tool_diagnose(r5_args, cfg);
  const JsonValue* cb = find_attempt(r5.payload, "b");
  const JsonValue* cc = find_attempt(r5.payload, "c");
  mosa_test::check(cb != nullptr && cb->get_string("reason") == "subgoal_failed" && cb->get_int("clause_tried") == 1 &&
                       cc != nullptr && cc->get_string("reason") == "subgoal_failed" && cc->get_int("clause_tried") == 1,
                   "suppressed frames still record subgoal_failed and clause_tried in diagnose");
}

void test_diagnose_forall_polarity() {
  McpServerConfig cfg;
  // 空真・非空成功の forall/2 は Cond 側の失敗を missing_facts / failed_attempts に混入させず、Action 失敗時は報告する。
  const auto fa_vac = tool_diagnose(
      make_args(":- dynamic(item/1).\n:- dynamic(ok/1).\n:- dynamic(need_goal/0).\np :- forall(item(X), ok(X)), need_goal.\n",
                "p"),
      cfg);
  mosa_test::check(contains_str(fa_vac.payload.find("missing_facts"), "need_goal") &&
                       !contains_str(fa_vac.payload.find("missing_facts"), "item(") &&
                       find_attempt(fa_vac.payload, "item(") == nullptr,
                   "vacuous forall/2 does not pollute missing_facts or failed_attempts with Cond");
  const auto fa_ok = tool_diagnose(
      make_args("item(1). ok(1).\n:- dynamic(need_goal/0).\np :- forall(item(X), ok(X)), need_goal.\n", "p"), cfg);
  mosa_test::check(contains_str(fa_ok.payload.find("missing_facts"), "need_goal") &&
                       !contains_str(fa_ok.payload.find("missing_facts"), "item(") &&
                       find_attempt(fa_ok.payload, "item(") == nullptr,
                   "succeeding forall/2 does not pollute missing_facts or failed_attempts with Cond exhaustion");
  const auto fa_fail =
      tool_diagnose(make_args("item(1). item(2). ok(1).\np :- forall(item(X), ok(X)).\n", "p"), cfg);
  mosa_test::check(contains_str(fa_fail.payload.find("missing_facts"), "ok(2)") &&
                       !contains_str(fa_fail.payload.find("missing_facts"), "item(") &&
                       find_attempt(fa_fail.payload, "item(") == nullptr,
                   "failing forall/2 reports missing Action fact without Cond noise");
}

void test_diagnose_all_solutions_failures() {
  McpServerConfig cfg;
  // 成功した findall/3,4・bagof/3・setof/3 の探索終端は混入させず、0 解失敗の bagof/setof のみ昇格する。
  const std::string sol_kb =
      "a(1). a(2). e(a, 1). e(b, 2). b(2, ok).\n"
      ":- dynamic(empty_pred/1).\n:- dynamic(b_empty/2).\n:- dynamic(need_goal/0).\n:- dynamic(need_k/1).\n"
      "p_fa :- findall(X, a(X), _), need_goal.\n"
      "p_fa0 :- findall(X, empty_pred(X), _), need_goal.\n"
      "p_fa4 :- findall(X, a(X), _, []), need_goal.\n"
      "p_fa_c :- findall(X, (catch(undef_in_fa_caught, _, fail), X = 1), _), need_goal.\n"
      "p_bag_ok :- bagof(V, e(K, V), _), need_k(K).\n"
      "p_set_ok :- setof(V, e(K, V), _), need_k(K).\n"
      "p_bag_0 :- bagof(V, b_empty(k, V), _).\n"
      "p_set_0 :- setof(V, b_empty(k, V), _).\n"
      "p_nest_0 :- bagof(X-Ys, (a(X), bagof(Y, b_empty(X, Y), Ys)), _).\n"
      "p_nest_ok :- bagof(X-Ys, (a(X), bagof(Y, b(X, Y), Ys)), _), need_goal.\n";
  for (const std::string_view q : {"p_fa", "p_fa0", "p_fa4", "p_fa_c"}) {
    const auto r = tool_diagnose(make_args(sol_kb, q), cfg);
    mosa_test::check(contains_str(r.payload.find("missing_facts"), "need_goal") &&
                         r.payload.find("missing_facts")->as_array().size() == 1 &&
                         find_attempt(r.payload, "a(") == nullptr &&
                         find_attempt(r.payload, "empty_pred(") == nullptr &&
                         find_attempt(r.payload, "undef_in_fa_caught") == nullptr,
                     "succeeding findall/3,4 excludes internal exploration failures");
  }
  for (const std::string_view q : {"p_bag_ok", "p_set_ok"}) {
    const auto r = tool_diagnose(make_args(sol_kb, q), cfg);
    mosa_test::check(contains_str(r.payload.find("missing_facts"), "need_k(a)") &&
                         !contains_str(r.payload.find("missing_facts"), "e(") &&
                         find_attempt(r.payload, "e(") == nullptr,
                     "succeeding bagof/setof excludes internal exhaustion and keeps post-goal failure");
  }
  for (const std::string_view q : {"p_bag_0", "p_set_0", "p_nest_0"}) {
    const auto r = tool_diagnose(make_args(sol_kb, q), cfg);
    mosa_test::check(contains_str(r.payload.find("missing_facts"), "b_empty("),
                     "zero-solution bagof/setof promotes inner missing facts");
  }
  const auto nest_ok = tool_diagnose(make_args(sol_kb, "p_nest_ok"), cfg);
  mosa_test::check(contains_str(nest_ok.payload.find("missing_facts"), "need_goal") &&
                       !contains_str(nest_ok.payload.find("missing_facts"), "b(") &&
                       !contains_str(nest_ok.payload.find("missing_facts"), "a(") &&
                       find_attempt(nest_ok.payload, "b(") == nullptr &&
                       find_attempt(nest_ok.payload, "a(") == nullptr,
                   "succeeding nested bagof discards inner failure from earlier witness");
}

void test_cleanup_proof_isolation() {
  McpServerConfig cfg;
  // 1. カットで走った Cleanup が親の証明木・facts_used に混入せず、本来の兄弟だけが残る。
  const std::string cut_kb =
      "g(1). g(2). c_side. after_ok.\n"
      "inner(X) :- setup_call_cleanup(true, g(X), c_side).\n"
      "outer(X) :- inner(X), !, after_ok.\n";
  const auto cut_res = tool_reason(make_args(cut_kb, "outer(X)"), cfg);
  mosa_test::check(cut_res.payload.get_string("status") == "proved", "cut cleanup query proved");
  if (const JsonValue* sols = cut_res.payload.find("solutions"); sols != nullptr && !sols->as_array().empty()) {
    const JsonValue& sol = sols->as_array()[0];
    const std::string ptxt = dump_json(*sol.find("proof"));
    mosa_test::check(contains_str(sol.find("facts_used"), "g(1)") &&
                         contains_str(sol.find("facts_used"), "after_ok") &&
                         !contains_str(sol.find("facts_used"), "c_side") &&
                         ptxt.find("c_side") == std::string::npos,
                     "cut-triggered Cleanup is isolated from proof tree and facts_used");
  }
  // 2. 非決定的 Goal の最後の解でも Cleanup が証明木に混入しない（1 解目と対称）。
  const std::string sym_kb =
      "g(1). g(2). c_side.\n"
      "p(X) :- setup_call_cleanup(true, g(X), c_side).\n";
  const auto sym_res = tool_reason(make_args(sym_kb, "p(X)"), cfg);
  if (const JsonValue* sols = sym_res.payload.find("solutions"); sols != nullptr && sols->as_array().size() == 2) {
    for (const JsonValue& sol : sols->as_array()) {
      mosa_test::check(!contains_str(sol.find("facts_used"), "c_side") &&
                           dump_json(*sol.find("proof")).find("c_side") == std::string::npos,
                       "deterministic-exit Cleanup does not leak into last solution proof");
    }
  }
}

void test_cleanup_diagnose_and_leak_isolation() {
  McpServerConfig cfg;
  // 3. Cleanup 内の失敗（Goal 失敗時および Goal 例外時）が diagnose の missing_facts / failed_attempts を汚染しない。
  const std::string diag_kb =
      "s_fact. c_side.\n"
      ":- dynamic(g_need/0).\n:- dynamic(c_fail/0).\n:- dynamic(c_miss/0).\n"
      "p_fail :- setup_call_cleanup(s_fact, g_need, (c_fail ; true)).\n"
      "p_ex :- setup_call_cleanup(s_fact, throw(goal_err), (c_miss ; c_side)).\n"
      "p_fa :- setup_call_cleanup(true, true, findall(X, g_need, _)), g_need.\n"
      "p_nest :- setup_call_cleanup(true, g_need, setup_call_cleanup(true, c_fail, c_miss)).\n";
  const auto df = tool_diagnose(make_args(diag_kb, "p_fail"), cfg);
  mosa_test::check(contains_str(df.payload.find("missing_facts"), "g_need") &&
                       !contains_str(df.payload.find("missing_facts"), "c_fail") &&
                       find_attempt(df.payload, "c_fail") == nullptr,
                   "failing Cleanup does not pollute diagnose missing_facts or failed_attempts");
  const auto de = tool_diagnose(make_args(diag_kb, "p_ex"), cfg);
  mosa_test::check(de.payload.get_string("status") == "exception" &&
                       !contains_str(de.payload.find("missing_facts"), "c_miss") &&
                       find_attempt(de.payload, "c_miss") == nullptr,
                   "exception-triggered Cleanup does not pollute diagnose missing_facts");
  const auto dfa = tool_diagnose(make_args(diag_kb, "p_fa"), cfg);
  mosa_test::check(contains_str(dfa.payload.find("missing_facts"), "g_need") &&
                       dfa.payload.find("failed_attempts")->as_array().size() == 2,
                   "Cleanup containing findall does not leak or corrupt diagnose");
  const auto dn = tool_diagnose(make_args(diag_kb, "p_nest"), cfg);
  mosa_test::check(contains_str(dn.payload.find("missing_facts"), "g_need") &&
                       !contains_str(dn.payload.find("missing_facts"), "c_fail") &&
                       !contains_str(dn.payload.find("missing_facts"), "c_miss"),
                   "nested setup_call_cleanup inside Cleanup stays isolated");
  // 4. Cleanup 自身の例外は通常通り status=exception として返り、フレーム／収集リークも無い。
  const auto cex = tool_reason(make_args("p :- setup_call_cleanup(true, true, throw(c_boom)).\n", "p"), cfg);
  mosa_test::check(cex.payload.get_string("status") == "exception" &&
                       dump_json(*cex.payload.find("error")).find("c_boom") != std::string::npos,
                   "Cleanup own uncaught exception still propagates");
  CommonOptions opts;
  opts.kb =
      "g(1). g(2). c_side. after_ok.\n"
      "inner(X) :- setup_call_cleanup(true, g(X), c_side).\n"
      "outer(X) :- inner(X), !, after_ok.\n"
      "p_fa :- setup_call_cleanup(true, true, findall(X, g(X), _)).\n";
  McpMachine mach(opts, cfg);
  mosa_test::check(mach.load_kb(opts).ok, "load cleanup leak kb");
  for (const std::string_view q : {"outer(X).", "p_fa."}) {
    ProofRecorder recorder(500, false, true);
    mach.impl().trace_observer = &recorder;
    const auto stop = mach.machine().query(q);
    mach.impl().trace_observer = nullptr;
    mosa_test::check(stop.kind == mosa::StopKind::Success && recorder.active_frame_count() == 0 &&
                         recorder.active_collect_count() == 0,
                     "Cleanup isolation leaves zero leaked frames or collects");
  }
}

void test_diagnose_library_imported_and_declared_only() {
  McpServerConfig cfg;
  // 1. 事実のみの標準ライブラリ述語（empty_assoc/1）や規則ライブラリ述語（member/2）が library_failed になる。
  const std::string assoc_kb =
      ":- use_module(library(assoc)).\n"
      "p :- empty_assoc(not_empty).\n";
  const auto r_assoc = tool_diagnose(make_args(assoc_kb, "p"), cfg);
  const JsonValue* ea = find_attempt(r_assoc.payload, "empty_assoc(");
  mosa_test::check(r_assoc.payload.get_string("status") == "disproved" &&
                       r_assoc.payload.find("missing_facts")->as_array().empty() && ea != nullptr &&
                       ea->get_string("reason") == "library_failed",
                   "fact-only library predicate classifies as library_failed and not missing_facts");

  const std::string lists_kb =
      ":- use_module(library(lists)).\n"
      "p :- member(9, [1, 2, 3]).\n";
  const auto r_lists = tool_diagnose(make_args(lists_kb, "p"), cfg);
  const JsonValue* mem = find_attempt(r_lists.payload, "member(");
  mosa_test::check(r_lists.payload.get_string("status") == "disproved" &&
                       r_lists.payload.find("missing_facts")->as_array().empty() && mem != nullptr &&
                       mem->get_string("reason") == "library_failed",
                   "rule library predicate classifies as library_failed");

  // 2. インポートされたユーザーモジュール述語は頭部不一致でも定義先モジュール名（m:p/1）で統一される。
  const std::string mod_kb =
      ":- module(m, [p/1]).\n"
      "p(ok) :- sub_need.\n"
      ":- dynamic(sub_need/0).\n";
  const auto r_mod_miss = tool_diagnose(make_args(mod_kb, "p(ng)"), cfg);
  const auto r_mod_sub = tool_diagnose(make_args(mod_kb, "p(ok)"), cfg);
  const JsonValue* pm = find_attempt(r_mod_miss.payload, "p(ng)");
  const JsonValue* ps = find_attempt(r_mod_sub.payload, "p(ok)");
  mosa_test::check(pm != nullptr && pm->get_string("predicate") == "m:p/1" && ps != nullptr &&
                       ps->get_string("predicate") == "m:p/1",
                   "imported module predicate uses canonical m:p/1 name on head mismatch and subgoal failure");

  // 3. multifile / discontiguous の節 0 件宣言は undefined_predicate ではなく no_matching_fact になる。
  const std::string decl_kb =
      ":- multifile(mf/1).\n"
      ":- discontiguous(dc/1).\n"
      "pmf :- mf(1).\n"
      "pdc :- dc(1).\n";
  const auto r_mf = tool_diagnose(make_args(decl_kb, "pmf"), cfg);
  const auto r_dc = tool_diagnose(make_args(decl_kb, "pdc"), cfg);
  const JsonValue* amf = find_attempt(r_mf.payload, "mf(1)");
  const JsonValue* adc = find_attempt(r_dc.payload, "dc(1)");
  mosa_test::check(amf != nullptr && amf->get_string("reason") == "no_matching_fact" &&
                       contains_str(r_mf.payload.find("missing_facts"), "mf(1)"),
                   "declared-only multifile predicate classifies as no_matching_fact");
  mosa_test::check(adc != nullptr && adc->get_string("reason") == "no_matching_fact" &&
                       contains_str(r_dc.payload.find("missing_facts"), "dc(1)"),
                   "declared-only discontiguous predicate classifies as no_matching_fact");
}

}  // namespace

int main() {
  test_truncation_keeps_root_and_rewinds_flag();
  test_no_frame_leak_on_cut_and_throw();
  test_deep_proof_iterative_roundtrip();
  test_nested_run_parked_and_portray_isolation();
  test_diagnose_negation_polarity_and_unboxed_clause();
  test_findall_proof_preservation();
  test_bagof_setof_proof_and_limits();
  test_collect_session_no_leak();
  test_diagnose_undefined_propagation_and_negation_exception();
  test_diagnose_subgoal_failed_and_clause_tried();
  test_diagnose_forall_polarity();
  test_diagnose_all_solutions_failures();
  test_cleanup_proof_isolation();
  test_cleanup_diagnose_and_leak_isolation();
  test_diagnose_library_imported_and_declared_only();
  return mosa_test::failures();
}
