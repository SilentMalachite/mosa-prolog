// mosa-mcp の what_if オーバーレイ境界・モジュール・インポート解決・節数計上・構文検査テスト（ADR 0033）。
#include "harness.hpp"
#include "mcp/json.hpp"
#include "mcp/tools.hpp"
#include "mosa/path_text.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

using mosa::McpServerConfig;
using mosa::utf8_from_path;
using mosa::mcp::JsonValue;
using mosa::mcp::tool_what_if;

JsonValue make_kb_args(std::string_view kb, std::string_view query) {
  JsonValue args = JsonValue::object();
  args.set("kb", kb);
  args.set("query", query);
  return args;
}

bool contains_string(const JsonValue* arr, std::string_view needle) {
  if (arr == nullptr || !arr->is_array()) return false;
  for (const JsonValue& item : arr->as_array()) {
    if (item.is_string() && item.as_string().find(needle) != std::string::npos) return true;
  }
  return false;
}

void test_overlay_forbids_module_directive() {
  McpServerConfig cfg;
  const std::string mod_kb =
      ":- module(m, [p/1]).\n"
      ":- use_module(library(lists)).\n"
      "p(X) :- member(X, [1, 2]).\n";
  // replace_clauses / add_clauses の先頭 module/2 は既存モジュールの imports/exports を壊すため拒否する。
  JsonValue rep_same = make_kb_args(mod_kb, "p(X)");
  rep_same.set("replace_clauses", ":- module(m, [p/1]).\np(X) :- member(X, [99]).\n");
  mosa_test::check(tool_what_if(rep_same, cfg).payload.get_string("status") == "overlay_error",
                   "replace_clauses rejects :- module/2 targeting same module");

  JsonValue add_other = make_kb_args(mod_kb, "p(X)");
  add_other.set("add_clauses", ":- module(other, [q/1]).\nq(99).\n");
  mosa_test::check(tool_what_if(add_other, cfg).payload.get_string("status") == "overlay_error",
                   "add_clauses rejects :- module/2 targeting another module");

  // ネストした use_module(library(...)) 内の module/2 は引き続き許可される。
  JsonValue nested_lib = make_kb_args("base(1).\n", "p(X)");
  nested_lib.set("add_clauses", ":- use_module(library(lists)).\np(X) :- member(X, [10, 20]).\n");
  const auto lib_res = tool_what_if(nested_lib, cfg);
  mosa_test::check(lib_res.payload.get_string("status") == "ok" &&
                       lib_res.payload.get_int("added_clause_count") == 1 &&
                       lib_res.payload.find("hypothetical")->get_int("solution_count") == 2,
                   "add_clauses still allows nested module/2 inside use_module(library(...))");

  // include 先の先頭 module/2 もルートオーバーレイの一部として拒否する。
  namespace fs = std::filesystem;
  const fs::path base = fs::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "mcp_whatif_inc_mod";
  fs::remove_all(base);
  fs::create_directories(base);
  {
    std::ofstream f(base / "main.pl");
    f << mod_kb;
  }
  {
    std::ofstream f(base / "frag.pl");
    f << ":- module(m, [p/1]).\np(99).\n";
  }
  McpServerConfig dir_cfg;
  dir_cfg.allowed_dirs.push_back(fs::weakly_canonical(base));
  JsonValue inc_mod = JsonValue::object();
  inc_mod.set("kb_file", utf8_from_path(base / "main.pl"));
  inc_mod.set("query", "p(X)");
  inc_mod.set("replace_clauses", ":- include('frag.pl').\n");
  mosa_test::check(tool_what_if(inc_mod, dir_cfg).payload.get_string("status") == "overlay_error",
                   "replace_clauses rejects :- module/2 inside included fragment");
  fs::remove_all(base);
}

void setup_import_fixture(const std::filesystem::path& base, McpServerConfig& dir_cfg, std::string& main_path) {
  namespace fs = std::filesystem;
  fs::remove_all(base);
  fs::create_directories(base);
  {
    std::ofstream f(base / "sub.pl");
    f << ":- module(sub, [p/1, orig/1]).\np(1). p(2).\norig(a).\n";
  }
  {
    std::ofstream f(base / "main.pl");
    f << ":- use_module(sub, [p/1, orig/1 as aliased]).\n";
  }
  dir_cfg.allowed_dirs.push_back(fs::weakly_canonical(base));
  main_path = utf8_from_path(base / "main.pl");
}

void test_overlay_resolves_imported_add_replace() {
  namespace fs = std::filesystem;
  const fs::path base = fs::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "mcp_whatif_imports";
  McpServerConfig dir_cfg;
  std::string main_path;
  setup_import_fixture(base, dir_cfg, main_path);

  // 1. マルチファイル KB で use_module した述語へ add_clauses できる。
  JsonValue add_imp = JsonValue::object();
  add_imp.set("kb_file", main_path);
  add_imp.set("query", "p(X)");
  add_imp.set("add_clauses", "p(99).\n");
  const auto r_add = tool_what_if(add_imp, dir_cfg);
  mosa_test::check(r_add.payload.get_string("status") == "ok" &&
                       r_add.payload.get_int("added_clause_count") == 1 &&
                       contains_string(r_add.payload.find("gained_answers"), "X = 99") &&
                       r_add.payload.find("hypothetical")->get_int("solution_count") == 3,
                   "add_clauses resolves explicitly imported predicate to source module");

  // 2. replace_clauses でもインポート述語を置換でき、退役節数と追加節数が計上される。
  JsonValue rep_imp = JsonValue::object();
  rep_imp.set("kb_file", main_path);
  rep_imp.set("query", "p(X)");
  rep_imp.set("replace_clauses", "p(77).\n");
  const auto r_rep = tool_what_if(rep_imp, dir_cfg);
  mosa_test::check(r_rep.payload.get_string("status") == "ok" &&
                       r_rep.payload.get_int("removed_clause_count") == 2 &&
                       r_rep.payload.get_int("added_clause_count") == 1 &&
                       contains_string(r_rep.payload.find("gained_answers"), "X = 77") &&
                       contains_string(r_rep.payload.find("lost_answers"), "X = 1"),
                   "replace_clauses resolves imported predicate and counts replaced clauses");
  fs::remove_all(base);
}

void test_overlay_resolves_aliased_and_revived_imports() {
  namespace fs = std::filesystem;
  const fs::path base = fs::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "mcp_whatif_imports_alias";
  McpServerConfig dir_cfg;
  std::string main_path;
  setup_import_fixture(base, dir_cfg, main_path);

  // 3. as 別名取り込み述語への add_clauses も元名へリネームして反映する。
  JsonValue alias_add = JsonValue::object();
  alias_add.set("kb_file", main_path);
  alias_add.set("query", "aliased(X)");
  alias_add.set("add_clauses", "aliased(b).\n");
  const auto r_alias = tool_what_if(alias_add, dir_cfg);
  mosa_test::check(r_alias.payload.get_string("status") == "ok" &&
                       contains_string(r_alias.payload.find("gained_answers"), "X = b") &&
                       r_alias.payload.find("hypothetical")->get_int("solution_count") == 2,
                   "add_clauses resolves aliased imported predicate");

  // 4. remove_predicates と add_clauses の同時指定でもインポート述語を復活させて再定義できる。
  JsonValue combo = JsonValue::object();
  combo.set("kb_file", main_path);
  combo.set("query", "p(X)");
  JsonValue rpreds = JsonValue::array();
  rpreds.push("p/1");
  combo.set("remove_predicates", std::move(rpreds));
  combo.set("add_clauses", "p(42).\n");
  const auto r_combo = tool_what_if(combo, dir_cfg);
  mosa_test::check(r_combo.payload.get_string("status") == "ok" &&
                       r_combo.payload.get_int("removed_clause_count") == 2 &&
                       r_combo.payload.get_int("added_clause_count") == 1 &&
                       r_combo.payload.find("hypothetical")->get_int("solution_count") == 1 &&
                       contains_string(r_combo.payload.find("gained_answers"), "X = 42"),
                   "remove_predicates + add_clauses works on imported predicate");
  fs::remove_all(base);
}

void test_replace_counts_and_remove_clauses_body_check() {
  McpServerConfig cfg;
  // 1. replace_clauses 単体および add_clauses 併用時の removed_clause_count / added_clause_count を正確に計上する。
  JsonValue rep = make_kb_args("p(1). p(2).\n", "p(X)");
  rep.set("replace_clauses", "p(99). p(100).\n");
  const auto r_rep = tool_what_if(rep, cfg);
  mosa_test::check(r_rep.payload.get_string("status") == "ok" &&
                       r_rep.payload.get_int("removed_clause_count") == 2 &&
                       r_rep.payload.get_int("added_clause_count") == 2,
                   "replace_clauses counts retired and added clauses");

  JsonValue both = make_kb_args("p(1). p(2).\n", "p(X)");
  both.set("replace_clauses", "p(10).\n");
  both.set("add_clauses", "p(20).\n");
  const auto r_both = tool_what_if(both, cfg);
  mosa_test::check(r_both.payload.get_string("status") == "ok" &&
                       r_both.payload.get_int("removed_clause_count") == 2 &&
                       r_both.payload.get_int("added_clause_count") == 2 &&
                       r_both.payload.find("hypothetical")->get_int("solution_count") == 2,
                   "replace_clauses + add_clauses sums added_clause_count cleanly");

  // 2. remove_clauses は非 callable 本体を拒否し、変数本体パターンは引き続き受理する。
  for (const std::string_view bad : {"p :- 1", "p :- 3.14", "p :- (a, 1)", "p :- (a ; 2)"}) {
    JsonValue bad_rem = make_kb_args("p :- a.\na.\n", "p");
    JsonValue list = JsonValue::array();
    list.push(bad);
    bad_rem.set("remove_clauses", std::move(list));
    mosa_test::check(tool_what_if(bad_rem, cfg).payload.get_string("status") == "overlay_error",
                     "remove_clauses rejects non-callable rule body");
  }
  JsonValue var_rem = make_kb_args("p(1) :- a.\np(2) :- b.\na. b.\n", "p(X)");
  JsonValue vlist = JsonValue::array();
  vlist.push("p(1) :- _");
  var_rem.set("remove_clauses", std::move(vlist));
  const auto r_var = tool_what_if(var_rem, cfg);
  mosa_test::check(r_var.payload.get_string("status") == "ok" &&
                       r_var.payload.get_int("removed_clause_count") == 1 &&
                       r_var.payload.find("hypothetical")->get_int("solution_count") == 1,
                   "remove_clauses still accepts unbound variable rule body pattern");
}

void test_remove_clauses_rejects_qualified_dcg_and_directive() {
  McpServerConfig cfg;
  const std::string dcg_mod_kb = ":- module(m, [g/2]).\ng --> [a].\n";
  // M:(H --> B) や M:(:- G) は load.cpp（add_clauses / replace_clauses）と対称に overlay_error で拒否する。
  for (const std::string_view bad : {"m:(g --> [a])", "m:(:- true)", ":- true"}) {
    JsonValue args = make_kb_args(dcg_mod_kb, "phrase(g, [a])");
    JsonValue list = JsonValue::array();
    list.push(bad);
    args.set("remove_clauses", std::move(list));
    mosa_test::check(tool_what_if(args, cfg).payload.get_string("status") == "overlay_error",
                     "remove_clauses rejects module-qualified DCG or directive");
  }
  // モジュール定義 KB 内の無修飾 DCG 規則は引き続き削除できる。
  JsonValue ok_dcg = make_kb_args(dcg_mod_kb, "phrase(g, [a])");
  JsonValue ok_list = JsonValue::array();
  ok_list.push("g --> [a]");
  ok_dcg.set("remove_clauses", std::move(ok_list));
  const auto r_ok = tool_what_if(ok_dcg, cfg);
  mosa_test::check(r_ok.payload.get_string("status") == "ok" && r_ok.payload.get_int("removed_clause_count") == 1 &&
                       r_ok.payload.find("hypothetical")->get_string("status") == "false",
                   "remove_clauses still removes unqualified DCG rule in module KB");
}

}  // namespace

int main() {
  test_overlay_forbids_module_directive();
  test_overlay_resolves_imported_add_replace();
  test_overlay_resolves_aliased_and_revived_imports();
  test_replace_counts_and_remove_clauses_body_check();
  test_remove_clauses_rejects_qualified_dcg_and_directive();
  return mosa_test::failures();
}
