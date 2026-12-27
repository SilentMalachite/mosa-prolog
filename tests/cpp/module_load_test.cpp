// module/2、export/1、use_module/1,2 の読み込み（SPEC 第5節、計画の Task 4 と 5）。読み込みの失敗は例外ではなく診断なので C++ で見る。
#include "harness.hpp"
#include "../../src/machine/internal.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"
#include "mosa/writer.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

bool succeeds(mosa::Machine& machine, std::string_view goal) {
  return machine.query(goal).kind == mosa::StopKind::Success;
}

bool mentions(const mosa::Machine& machine, std::string_view text) {
  return std::string{machine.diagnostic()}.find(text) != std::string::npos;
}

const std::string kModules = std::string{MOSA_SOURCE_DIR} + "/tests/pl/modules/";

// 一時ファイルは tests/tmp/ にだけ作る。
std::string temp_file(std::string_view name, std::string_view text) {
  const std::filesystem::path dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "module_load";
  std::filesystem::create_directories(dir);
  // 名前は UTF-8。Windows で std::string から作ると ANSI コードページで化ける。
  const auto path = dir / mosa::path_from_utf8(name);
  std::ofstream{path, std::ios::binary} << text;
  return mosa::utf8_from_path(path);
}

std::string use_text(std::string_view module, std::string_view before, const std::string& file, std::string_view after) {
  return ":- module(" + std::string{module} + ", []).\n" + std::string{before} + ":- use_module('" + file + "'" +
         std::string{after} + ").\n";
}

void check_module_text() {
  auto machine = mosa::Machine::create();
  const auto status = machine->load_program(":- module(m, [p/1]). p(1). q(2).");
  mosa_test::check(status.ok, "module text loads");
  mosa_test::check(succeeds(*machine, "p(1)."), "export imported into user");
  mosa_test::check(succeeds(*machine, "m:q(2)."), "private reachable with m:");
  mosa_test::check(machine->query("q(2).").kind == mosa::StopKind::Exception, "private hidden from user");
  // フェーズ12 の Muse レビュー（Minor 9）。ファイルの無いテキストの module/2 も exports を持ち、file(F) だけを持たない
  // （SPEC 第5節 module_property/2）。tests/pl の mp_ の行はどれもファイルから読んだモジュールを見る。
  mosa_test::check(succeeds(*machine, "findall(P, module_property(m, P), [exports([p/1])])."),
                   "a module from text has exports and no file");
}

void check_not_first() {
  auto machine = mosa::Machine::create();
  mosa_test::check(!machine->load_program("p(1).\n:- module(m, []).\n").ok, "module/2 after a clause fails");
  mosa_test::check(mentions(*machine, "permission_error(create,module,m)"), "permission_error(create, module, m)");
  mosa_test::check(machine->query("m:true.").kind == mosa::StopKind::Exception, "rejected module is not created");
}

// レビュー H-12（2026-11-21、持ち主の B）。初めからある user と system は、ファイルが宣言できない。前は user の取り込みを
// 消し、system に利用者の述語を置いた。引数の誤りは先に出る（module(user, [foo]) は predicate_indicator の type_error）。
void check_reserved_module_names() {
  for (const std::string name : {"user", "system"}) {
    auto machine = mosa::Machine::create();
    mosa_test::check(!machine->load_program(":- module(" + name + ", [h12_p/0]).\nh12_p.\n").ok, name + " is refused");
    mosa_test::check(mentions(*machine, "permission_error(create,module," + name + ")"),
                     "permission_error(create, module, " + name + ")");
    mosa_test::check(machine->query("h12_p.").kind == mosa::StopKind::Exception, name + ": the clause is not loaded");
    auto bad = mosa::Machine::create();
    mosa_test::check(!bad->load_program(":- module(" + name + ", [foo]).").ok, name + " with a bad export fails");
    mosa_test::check(mentions(*bad, "type_error(predicate_indicator,foo)"), name + ": the export error comes first");
  }
}

void check_bad_module_name() {
  auto machine = mosa::Machine::create();
  mosa_test::check(!machine->load_program(":- module(1, []).").ok, "module name 1 fails");
  mosa_test::check(mentions(*machine, "type_error(atom,1)"), "type_error(atom, 1)");
  auto unbound = mosa::Machine::create();
  mosa_test::check(!unbound->load_program(":- module(_, []).").ok, "unbound module name fails");
  mosa_test::check(mentions(*unbound, "instantiation_error"), "instantiation_error");
}

void check_bad_export() {
  auto machine = mosa::Machine::create();
  mosa_test::check(!machine->load_program(":- module(m, [foo]).").ok, "export foo fails");
  mosa_test::check(mentions(*machine, "type_error(predicate_indicator,foo)"), "type_error(predicate_indicator, foo)");
}

void check_rollback() {
  auto machine = mosa::Machine::create();
  mosa_test::check(!machine->load_program(":- module(m, [p/1]). p(1). p(").ok, "syntax error fails");
  mosa_test::check(machine->query("m:true.").kind == mosa::StopKind::Exception, "failed load leaves no module");
  mosa_test::check(machine->load_program("r(1).").ok, "later text goes to user");
  mosa_test::check(succeeds(*machine, "user:r(1)."), "context back to user");
}

void check_use_conflict() {
  auto local_first = mosa::Machine::create();
  mosa_test::check(!local_first->load_program(use_text("衝突", "読み(a, b).\n", kModules + "人名.pl", "")).ok,
                   "local then import fails");
  mosa_test::check(mentions(*local_first, "permission_error(import_into,procedure,人名:読み/2)"),
                   "local then import: permission_error(import_into, procedure, 人名:読み/2)");
  auto import_first = mosa::Machine::create();
  const auto text = use_text("衝突後", "", kModules + "人名.pl", "") + "読み(a, b).\n";
  mosa_test::check(!import_first->load_program(text).ok, "import then local fails");
  mosa_test::check(mentions(*import_first, "permission_error(import_into,procedure,人名:読み/2)"),
                   "import then local: permission_error(import_into, procedure, 人名:読み/2)");
}

void check_two_sources() {
  const auto first = temp_file("甲.pl", ":- module(甲, [p/1]).\np(1).\n");
  const auto second = temp_file("乙.pl", ":- module(乙, [p/1]).\np(2).\n");
  auto machine = mosa::Machine::create();
  const auto text = use_text("両方", "", first, "") + ":- use_module('" + second + "').\n";
  mosa_test::check(!machine->load_program(text).ok, "same name from two modules fails");
  mosa_test::check(mentions(*machine, "permission_error(import_into,procedure,乙:p/1)"),
                   "permission_error(import_into, procedure, 乙:p/1)");
  auto again = mosa::Machine::create();
  const auto twice = use_text("二度", "", first, "") + ":- use_module('" + first + "').\n";
  mosa_test::check(again->load_program(twice).ok, "same module imported twice is fine");
}

void check_not_exported() {
  auto machine = mosa::Machine::create();
  mosa_test::check(!machine->load_program(use_text("未公開", "", kModules + "人名.pl", ", [内緒/1]")).ok,
                   "importing a private predicate fails");
  mosa_test::check(mentions(*machine, "existence_error(procedure,人名:内緒/1)"), "existence_error(procedure, 人名:内緒/1)");
  auto except = mosa::Machine::create();
  mosa_test::check(except->load_program(use_text("除く", "", kModules + "人名.pl", ", except([内緒/1])")).ok,
                   "except of a private predicate is ignored");
}

void check_not_module_file() {
  const auto plain = temp_file("ただの.pl", "q(1).\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(!machine->load_program(":- use_module('" + plain + "').\n").ok, "non-module file fails");
  mosa_test::check(mentions(*machine, "permission_error(load,source_sink,"), "permission_error(load, source_sink, F)");
  mosa_test::check(machine->query("q(1).").kind == mosa::StopKind::Exception, "its clauses are rolled back");
}

void check_use_errors() {
  auto unbound = mosa::Machine::create();
  mosa_test::check(!unbound->load_program(":- use_module(_).").ok, "unbound file fails");
  mosa_test::check(mentions(*unbound, "instantiation_error"), "use_module(_): instantiation_error");
  auto number = mosa::Machine::create();
  mosa_test::check(!number->load_program(":- use_module(1).").ok, "number file fails");
  mosa_test::check(mentions(*number, "type_error(atom,1)"), "use_module(1): type_error(atom, 1)");
  auto bad_list = mosa::Machine::create();
  mosa_test::check(!bad_list->load_program(use_text("悪い", "", kModules + "人名.pl", ", bad")).ok, "bad imports");
  mosa_test::check(mentions(*bad_list, "type_error(list,bad)"), "imports bad: type_error(list, bad)");
  auto bad_item = mosa::Machine::create();
  mosa_test::check(!bad_item->load_program(use_text("悪い", "", kModules + "人名.pl", ", [foo]")).ok, "bad item");
  mosa_test::check(mentions(*bad_item, "type_error(predicate_indicator,foo)"), "type_error(predicate_indicator, foo)");
  auto bad_alias = mosa::Machine::create();
  mosa_test::check(!bad_alias->load_program(use_text("悪い", "", kModules + "人名.pl", ", [読み/2 as 1]")).ok,
                   "bad alias");
  mosa_test::check(mentions(*bad_alias, "type_error(atom,1)"), "alias 1: type_error(atom, 1)");
}

void check_use_failed_rollback() {
  const auto broken = temp_file("壊れ.pl", ":- module(壊れ, [p/1]).\np(1).\np(\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(!machine->load_program(":- use_module('" + broken + "').\n").ok, "broken module fails");
  mosa_test::check(machine->query("壊れ:true.").kind == mosa::StopKind::Exception, "broken module is not left");
  mosa_test::check(machine->query("p(1).").kind == mosa::StopKind::Exception, "no import is left");
  const auto fixed = temp_file("壊れ.pl", ":- module(壊れ, [p/1]).\np(1).\n");
  mosa_test::check(machine->load_program(":- use_module('" + fixed + "').\n").ok, "fixed module loads after failure");
  mosa_test::check(succeeds(*machine, "p(1)."), "fixed module is imported");
}

void check_reconsult_module() {
  auto machine = mosa::Machine::create();
  const auto file = kModules + "家系.pl";
  mosa_test::check(machine->consult(file) && machine->consult(file), "consult module file twice");
  mosa_test::check(succeeds(*machine, "findall(X, 家系:親(X, _), [太郎, 一郎, 一郎])."), "clauses are not doubled");
  mosa_test::check(succeeds(*machine, "祖父(太郎, 花子)."), "exports still imported");
}

// 読み直しは取り込みを作り直す。ensure_loaded 済みのモジュールのファイルも、もう一度取り込む。
void check_reload_keeps_ensure_loaded() {
  temp_file("供給.pl", ":- module(供給, [q/0]).\nq.\n");
  const auto user = temp_file("利用.pl", ":- module(利用, [go/0]).\n:- ensure_loaded('供給.pl').\ngo :- q.\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->consult(user) && machine->consult(user), "consult a module with ensure_loaded twice");
  mosa_test::check(succeeds(*machine, "go."), "ensure_loaded import survives the reload");
}

// 同じファイルが別のモジュール名で読み直されたら、use_module は新しいモジュールを見る。
void check_renamed_module_file() {
  auto machine = mosa::Machine::create();
  const auto file = temp_file("改名.pl", ":- module(改名前, [p/0]).\np.\n");
  mosa_test::check(machine->consult(file), "first name");
  temp_file("改名.pl", ":- module(改名後, [q/0]).\nq.\n");
  mosa_test::check(machine->consult(file), "renamed");
  mosa_test::check(machine->load_program(use_text("改名利用", "", file, ", [q/0]")).ok, "use_module sees the new name");
}

// 宣言で作る局所の述語も、取り込んだ名前とぶつかる。順序で結果が変わらない。
void check_dynamic_after_import() {
  auto machine = mosa::Machine::create();
  const auto text = use_text("動的", "", kModules + "人名.pl", "") + ":- dynamic(読み/2).\n";
  mosa_test::check(!machine->load_program(text).ok, "dynamic after import fails");
  mosa_test::check(mentions(*machine, "permission_error(import_into,procedure,人名:読み/2)"),
                   "dynamic after import: permission_error(import_into, procedure, 人名:読み/2)");
}

// 入れ子の初期化の例外で途中までしか読んでいないファイルは、次の use_module で読み直す。
void check_half_read_is_reread() {
  temp_file("初期化.pl", ":- initialization(throw(初期化の例外)).\n");
  const auto half = temp_file("途中.pl", ":- module(途中, [p/0]).\n:- ['初期化.pl'].\np.\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(!machine->consult(half), "nested initialization exception fails the consult");
  temp_file("初期化.pl", "% 例外を投げない版。\n");
  mosa_test::check(machine->load_program(":- use_module('" + half + "').\n").ok, "use_module after the failure");
  mosa_test::check(succeeds(*machine, "p."), "the half-read file is read again");
}

// 節の頭部と宣言の M:（Task 7）。無いモジュールは module/2 で作らないかぎり誤りになる。
void check_qualified_clauses() {
  auto machine = mosa::Machine::create();
  const auto status = machine->load_program(
      ":- module(m, []).\n:- dynamic(user:d/1).\nuser:u(1).\n(user:r(X) :- X = 2).\nuser:(s(X) :- t(X)).\nt(3).\n");
  mosa_test::check(status.ok, "qualified heads load");
  mosa_test::check(succeeds(*machine, "u(1), r(2)."), "qualified heads go to user");
  // 本体は節の述語のモジュールで動く（ADR 0006）。m の t/1 は user からは見えない。
  mosa_test::check(machine->query("s(3).").kind == mosa::StopKind::Exception, "body runs in user, not m");
  mosa_test::check(succeeds(*machine, "assertz(d(1)), d(1)."), "dynamic(user:d/1)");
  auto unknown = mosa::Machine::create();
  mosa_test::check(!unknown->load_program("nomod:p(1).\n").ok, "clause for an unknown module fails");
  mosa_test::check(mentions(*unknown, "existence_error(module,nomod)"), "existence_error(module, nomod)");
  auto unbound = mosa::Machine::create();
  mosa_test::check(!unbound->load_program("_:p(1).\n").ok, "clause for an unbound module fails");
  mosa_test::check(mentions(*unbound, "instantiation_error"), "unbound module: instantiation_error");
  // M: を外しても指示と文法規則は節にしない。外す前と同じく読み込みの誤りにする。
  auto rule = mosa::Machine::create();
  mosa_test::check(!rule->load_program("user:(a --> b).\n").ok, "qualified --> is rejected");
  auto directive = mosa::Machine::create();
  mosa_test::check(!directive->load_program("user:(:- true).\n").ok, "qualified directive is not a fact");
}

void check_qualified_declarations() {
  auto unknown = mosa::Machine::create();
  mosa_test::check(!unknown->load_program(":- dynamic(nomod:p/1).\n").ok, "dynamic of an unknown module fails");
  mosa_test::check(mentions(*unknown, "existence_error(module,nomod)"), "dynamic: existence_error(module, nomod)");
  auto unbound = mosa::Machine::create();
  mosa_test::check(!unbound->load_program(":- dynamic(_:p/1).\n").ok, "dynamic of an unbound module fails");
  mosa_test::check(mentions(*unbound, "instantiation_error"), "dynamic: instantiation_error");
  auto apart = mosa::Machine::create();
  const auto text = ":- module(m, []).\n:- discontiguous(m:q/1).\nuser:q(1).\nuser:r(1).\nuser:q(2).\n";
  mosa_test::check(!apart->load_program(text).ok, "discontiguous(m:q/1) does not cover user:q/1");
}

// meta_predicate/1 の誤りは読み込みの診断。読み直しで宣言が消えたら、限定もやめる（Task 9）。
void check_meta_declarations() {
  auto bad = mosa::Machine::create();
  mosa_test::check(!bad->load_program(":- meta_predicate p(foo).\n").ok, "bad meta spec fails");
  mosa_test::check(mentions(*bad, "domain_error(meta_argument_specifier,foo)"), "meta: domain_error");
  auto unbound = mosa::Machine::create();
  mosa_test::check(!unbound->load_program(":- meta_predicate p(_).\n").ok, "unbound meta spec fails");
  mosa_test::check(mentions(*unbound, "instantiation_error"), "meta: instantiation_error");
  auto builtin = mosa::Machine::create();
  mosa_test::check(!builtin->load_program(":- meta_predicate atom_length(0, ?).\n").ok, "meta of a built-in fails");
  mosa_test::check(mentions(*builtin, "permission_error(modify,static_procedure,atom_length/2)"), "meta: permission");
  const auto with = temp_file("限定.pl", ":- meta_predicate m(0, ?).\nm(G, G).\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->consult(with), "consult file with meta_predicate");
  mosa_test::check(succeeds(*machine, "m(true, user:true)."), "argument wrapped");
  temp_file("限定.pl", "m(G, G).\n");
  mosa_test::check(machine->consult(with), "reconsult without meta_predicate");
  mosa_test::check(succeeds(*machine, "m(true, true)."), "declaration dropped on reconsult");
  // 宣言だけでは手続きを作らない。節が来たときに述語へ移す。
  auto alone = mosa::Machine::create();
  mosa_test::check(alone->load_program(":- meta_predicate p(0).\n:- meta_predicate foo.\n").ok, "declaration only");
  mosa_test::check(succeeds(*alone, "catch(p(true), error(existence_error(procedure, p/1), _), true)."),
                   "declared-only p/1 is still unknown");
  mosa_test::check(succeeds(*alone, "catch(foo, error(existence_error(procedure, foo/0), _), true)."),
                   "declared-only foo/0 is still unknown");
  mosa_test::check(!succeeds(*alone, "current_predicate(p/1)."), "declared-only p/1 is not current");
  mosa_test::check(alone->load_program("p(G) :- G = user:true.\n").ok, "clauses after the declaration");
  mosa_test::check(succeeds(*alone, "p(true)."), "later clauses get the declaration");
  auto rolled = mosa::Machine::create();
  // 前の読み込みで作った述語に宣言を足してから失敗する。新しい述語なら丸ごと消えるので、戻しを見られない。
  mosa_test::check(rolled->load_program("r(G) :- G.\n").ok, "define r/1");
  mosa_test::check(!rolled->load_program(":- meta_predicate r(0).\n:- foo bar.\n").ok, "failed load");
  mosa_test::check(!succeeds(*rolled, "predicate_property(r(_), meta_predicate(_))."), "meta rolled back");
}

// 公開の演算子は use_module/1 と except で取り込み側へ入り、PI のリストでは入らない（Task 10）。
// reexport は指示だけの名前（SPEC 第5節）。形の合わない物はゴールとして呼ばず、use_module と同じく受けない（レビュー L-17）。
// user には公開の一覧が無い（SPEC 第5節）。モジュールでないテキストの export/1 は reexport と同じく何も足さない。
// 前は user の公開の一覧に入り、predicate_property(p(_), exported) が成り立った（レビュー L-21）。引数の誤りは今までどおり。
void check_user_export() {
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->load_program(":- export(p/1).\np(1).\n").ok, "export in user loads");
  mosa_test::check(succeeds(*machine, "p(1)."), "the clause is loaded");
  mosa_test::check(!succeeds(*machine, "predicate_property(p(_), exported)."), "user has no export list");
  auto bad = mosa::Machine::create();
  mosa_test::check(!bad->load_program(":- export(foo).\n").ok, "bad export in user fails");
  mosa_test::check(mentions(*bad, "type_error(predicate_indicator,foo)"), "bad export in user: type_error");
}

void check_reexport_shape() {
  for (const std::string_view text : {":- use_module.", ":- reexport.", ":- reexport(a, b, c)."}) {
    auto machine = mosa::Machine::create();
    mosa_test::check(!machine->load_program(std::string{text} + "\n").ok, std::string{text} + ": fails");
    mosa_test::check(!mentions(*machine, "existence_error"), std::string{text} + ": not called as a goal");
    mosa_test::check(!machine->diagnostic().empty(), std::string{text} + ": noted");
  }
}

void check_exported_operators() {
  const auto file = temp_file("演算公開.pl", ":- module(演算公開, [op(700, xfx, 公演), p/1]).\np(a 公演 b).\n");
  auto all = mosa::Machine::create();
  mosa_test::check(all->load_program(":- module(全取込, [q/1]).\n:- use_module('" + file + "').\nq(c 公演 d).\n").ok,
                   "use_module/1 brings the operator");
  mosa_test::check(succeeds(*all, "全取込:current_op(700, xfx, 公演)."), "operator in the importer");
  mosa_test::check(!succeeds(*all, "current_op(_, _, 公演)."), "operator not in user");
  auto except = mosa::Machine::create();
  mosa_test::check(except->load_program(use_text("除取込", "", file, ", except([])") + "q(c 公演 d).\n").ok,
                   "except brings the operator");
  auto listed = mosa::Machine::create();
  mosa_test::check(!listed->load_program(use_text("列取込", "", file, ", [p/1]") + "q(c 公演 d).\n").ok,
                   "an import list does not bring the operator");
  auto user = mosa::Machine::create();
  mosa_test::check(user->load_program(":- use_module('" + file + "').\n").ok, "use_module into user");
  mosa_test::check(succeeds(*user, "current_op(700, xfx, 公演), 演算公開:current_op(700, xfx, 公演)."),
                   "operator in user and in the exporter");
  auto bad = mosa::Machine::create();
  mosa_test::check(!bad->load_program(":- module(悪演, [op(1201, xfx, x)]).\n").ok, "bad exported operator");
  mosa_test::check(mentions(*bad, "domain_error(operator_priority,1201)"), "exported op: domain_error");
}

// portray/1 がモジュールを作ると、モジュール表が動く。print の見え方は、その間も固有層を読めること（Task 10）。
void check_print_while_portray_loads() {
  std::string loads;
  for (int index = 1; index <= 8; ++index) {
    const auto name = "描" + std::to_string(index);
    loads += "consult('" + temp_file(name + ".pl", ":- module(" + name + ", []).\n") + "'), ";
  }
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->load_program("portray(f(_)) :- " + loads + "fail.\n").ok, "portray that loads modules");
  mosa_test::check(machine->load_program(":- module(描画, []).\n:- op(700, xfx, ~~>).\n"
                                         "go :- with_output_to(atom(_), print(a ~~> f(b ~~> c))).\n")
                       .ok,
                   "module with a local operator");
  mosa_test::check(succeeds(*machine, "描画:go."), "print survives modules created by portray");
}

// SPEC 第5節。mosatest は旗を見ずに先読みするので、読み手の後続の節は load_program で見る。
void check_flags_per_file() {
  auto machine = mosa::Machine::create();
  const std::string parent = ":- consult('" + kModules + "旗.pl').\n後(\"ab\").\n";
  mosa_test::check(machine->load_program(parent).ok, "parent consults a file that sets flags");
  mosa_test::check(succeeds(*machine, "旗の中の文字列(X), X == ab."), "double_quotes applies inside the file");
  mosa_test::check(succeeds(*machine, "後(X), X == [97, 98]."), "parent reads codes after the file");
  mosa_test::check(succeeds(*machine, "current_prolog_flag(japanese_punctuation, false)."),
                   "japanese_punctuation restored");
  mosa_test::check(succeeds(*machine, "current_prolog_flag(debug, on)."), "other flags are kept");
  auto runtime = mosa::Machine::create();
  mosa_test::check(succeeds(*runtime, "consult('" + kModules + "旗.pl')."), "runtime consult loads");
  mosa_test::check(succeeds(*runtime, "current_prolog_flag(double_quotes, codes)."), "runtime consult restores");
}

// 指令の use_module と ensure_loaded は親と同じ走査に子を足す。既定値と異なる親の旗へも戻る（R07）。
void check_nested_file_flags() {
  auto machine = mosa::Machine::create();
  const std::string parent = ":- set_prolog_flag(double_quotes, chars).\n"
                             ":- use_module('" + kModules + "goal_flags.pl').\nafter_use(\"x\").\n"
                             ":- ensure_loaded('" + kModules + "旗.pl').\nafter_ensure(\"x\").\n";
  mosa_test::check(machine->load_program(parent).ok, "nested files load in one scan");
  mosa_test::check(succeeds(*machine, "gf(x), 旗の中の文字列(ab)."), "nested files use their own flags");
  mosa_test::check(succeeds(*machine, "after_use([x]), after_ensure([x])."), "both restore parent double_quotes");
  mosa_test::check(succeeds(*machine, "current_prolog_flag(japanese_punctuation, false), current_prolog_flag(debug, on)."),
                   "only lexical flags are restored");
}

// 組み込みのうち、通常のハンドラを持たない制御構造も別名で使える。
void check_builtin_control_alias() {
  auto machine = mosa::Machine::create();
  const auto file = temp_file("controls.pl", ":- module(controls, [catch/3, throw/1]).\n");
  mosa_test::check(machine->load_program(":- use_module('" + file + "', [catch/3 as handle, throw/1 as raise]).").ok,
                   "import control aliases");
  mosa_test::check(succeeds(*machine, "handle(raise(ball), X, X == ball)."), "control aliases run in caller");
}

void check_neck_alias() {
  auto machine = mosa::Machine::create();
  const auto file = temp_file("neck.pl", ":- module(neck, [(:-)/2, p/1, p/2]). p(1). p(1,2).\n");
  for (const std::string arity : {"1", "2"}) {
    const auto source = ":- use_module('" + file + "', [p/" + arity + " as (:-)]).";
    mosa_test::check(!machine->load_program(source).ok && mentions(*machine, "permission_error(import_into,procedure,"),
                     "alias cannot hide (:-)/" + arity);
  }
  mosa_test::check(machine->load_program(":- use_module('" + file + "', [(:-)/2 as neck2]).").ok, "alias of (:-)/2");
  mosa_test::check(succeeds(*machine, "catch(assertz(neck2(1,2)), error(E,_), true), "
                                     "E == permission_error(modify,static_procedure,(:-)/2)."),
                   "an alias fact is not a rule");
  mosa_test::check(succeeds(*machine, "catch(asserta((neck2(a,b) :- (true,4))), error(E,_), true), "
                                     "E == type_error(callable,(true,4))."),
                   "the rule body is checked before the static permission");
}

void check_builtin_export() {
  auto machine = mosa::Machine::create();
  const auto first = temp_file("first.pl", ":- module(first, [length/2, p/1]). p(ok).\n");
  const auto second = temp_file("second.pl", ":- module(second, [len/2, q/1]).\n"
                                            ":- use_module('first.pl', [length/2 as len, p/1 as q]).\n"
                                            ":- export(length/2).\n");
  mosa_test::check(machine->consult(first) && machine->consult(second), "two exports of the same builtin agree");
  mosa_test::check(succeeds(*machine, "predicate_property(first:length(_,_), exported), "
                                     "predicate_property(second:length(_,_), exported), "
                                     "predicate_property(second:len(_,_), exported), "
                                     "\\+ predicate_property(user:length(_,_), exported)."),
                   "the module must list the builtin or its alias");
  mosa_test::check(succeeds(*machine, "len([a,b],2), q(ok)."), "both aliases can be imported through second");
}

void check_nul_source() {
  auto machine = mosa::Machine::create();
  const auto file = temp_file("nul_source.pl", ":- module(nul_source, [nul_fact/0]). nul_fact.\n");
  const auto bad = "'" + file + "\\x0\\.pl'";
  mosa_test::check(!machine->consult(file + '\0' + ".pl") && mentions(*machine, "\\x0\\.pl"),
                   "the C++ API rejects NUL and escapes it in the diagnostic");
  for (const std::string name : {"consult", "use_module", "ensure_loaded", "include", "reexport"}) {
    const auto call = name + "(" + bad + ").";
    mosa_test::check(!machine->load_program(":- " + call).ok, name + " directive rejects NUL");
  }
  mosa_test::check(!machine->load_program(":- [" + bad + "].").ok, "file list rejects NUL");
  mosa_test::check(succeeds(*machine, "\\+ current_module(nul_source)."), "no truncated file was loaded");
  mosa_test::check(machine->consult(file), "the valid name still works");
  for (const std::string name : {"consult", "use_module", "ensure_loaded"}) {
    mosa_test::check(machine->query(name + "(" + bad + ").").kind == mosa::StopKind::Failure,
                     name + " rejects NUL even when the file is already loaded");
  }
}

// iso-notes 7.4.2.8 の決定 B。initialization のゴールは、旗を戻した後に走る。
void check_init_after_flag_restore() {
  auto machine = mosa::Machine::create();
  const auto file = temp_file("旗と初期化.pl",
                              ":- set_prolog_flag(double_quotes, atom).\n"
                              ":- set_prolog_flag(japanese_punctuation, true).\n"
                              ":- initialization((current_prolog_flag(double_quotes, Q), "
                              "current_prolog_flag(japanese_punctuation, J), assertz(初期化の旗(Q, J)))).\n");
  mosa_test::check(succeeds(*machine, "consult('" + file + "')."), "file with initialization loads");
  mosa_test::check(succeeds(*machine, "初期化の旗(codes, false)."), "initialization sees restored flags");
}

// BUG-08: 公開リストの op(0, Spec, Name) も指定子完全一致で隠蔽し、異指定子の基底演算子を壊さない。
void check_exported_zero_operator() {
  const auto exp1 = temp_file("moz_exp1.pl", ":- module(moz_exp1, [op(0, xfx, +), p1/1]).\np1(1 + 2).\n");
  auto keep = mosa::Machine::create();
  mosa_test::check(keep->load_program(use_text("moz_imp1", "", exp1, "") + "q1(3 + 4).\n").ok,
                   "exported op(0, xfx, +) keeps 500 yfx + in exporter and importer");
  mosa_test::check(succeeds(*keep, "moz_imp1:p1('+'(1, 2)), moz_imp1:q1('+'(3, 4))."),
                   "clauses parsed with surviving 500 yfx +");
  const auto exp2 = temp_file("moz_exp2.pl", ":- module(moz_exp2, [op(0, yfx, +)]).\n");
  auto hide = mosa::Machine::create();
  mosa_test::check(hide->load_program(use_text("moz_imp2", "", exp2, "")).ok,
                   "exported op(0, yfx, +) loads into importer");
  mosa_test::check(succeeds(*hide, "moz_imp2:current_op(200, fy, +), \\+ moz_imp2:current_op(_, yfx, +)."),
                   "exported op(0, yfx, +) hides infix + and keeps prefix + in importer");
  mosa_test::check(succeeds(*hide, "current_op(500, yfx, +)."), "user 500 yfx + remains untouched");
}

// BUG-08 R2 High: モジュールが局所マスク＋後置を持っていても、user 側のマスク済み指定子の op/3 や
// 公開演算子列の user 取り込みは拒否せず、非マスク指定子の衝突だけを拒否する。
void check_user_op_with_masked_module() {
  const auto masked = temp_file("moz_r2_mask.pl", ":- module(moz_r2_mask, []).\n:- op(0, yfx, +).\n:- op(300, xf, +).\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->load_program(":- use_module('" + masked + "').\n").ok, "load masked postfix module");
  mosa_test::check(succeeds(*machine, "op(500, yfx, +), op(450, yfx, +), current_op(450, yfx, +)."),
                   "user op on masked specifier succeeds");
  mosa_test::check(succeeds(*machine, "findall(P-S, moz_r2_mask:current_op(P, S, +), [200-fy, 300-xf])."),
                   "masked module keeps prefix and postfix without infix");
  mosa_test::check(
      succeeds(*machine, "catch(op(450, xfx, +), error(permission_error(create, operator, +), _), true)."),
      "user op on unmasked infix specifier still conflicts with module postfix");
  const auto exp_seq =
      temp_file("moz_r2_seq.pl", ":- module(moz_r2_seq, [op(450, xfx, *), op(0, xfx, *), op(300, xf, *)]).\n");
  auto seq = mosa::Machine::create();
  mosa_test::check(seq->load_program(":- use_module('" + exp_seq + "').\n").ok,
                   "exported override-delete-postfix sequence imports into user");
  mosa_test::check(succeeds(*seq, "current_op(300, xf, *), \\+ current_op(_, yfx, *)."),
                   "user received exported postfix *");
  const auto exp_chain = temp_file(
      "moz_r2_chain.pl",
      ":- module(moz_r2_chain, [op(450, xfy, *), op(460, xfx, *), op(0, xfx, *), op(300, xf, *)]).\n");
  auto chain = mosa::Machine::create();
  mosa_test::check(chain->load_program(":- use_module('" + exp_chain + "').\n").ok,
                   "exported multi-step infix-to-postfix sequence imports into user");
  mosa_test::check(succeeds(*chain, "current_op(300, xf, *), \\+ current_op(_, yfx, *)."),
                   "user received exported chained postfix *");
}

// BUG-08 R2 Medium: reexport 時の export_ops は重複スキップせず最新適用順へ移す。
void check_reexport_zero_order() {
  const auto ra0 = temp_file("moz_r2_ra0.pl", ":- module(moz_r2_ra0, [op(0, xfx, re_bar)]).\n");
  const auto rb0 = temp_file("moz_r2_rb0.pl",
                             ":- module(moz_r2_rb0, [op(0, xfx, re_bar), op(400, xfx, re_bar)]).\n"
                             ":- reexport('" + ra0 + "').\n");
  const auto rc0 = temp_file("moz_r2_rc0.pl", ":- module(moz_r2_rc0, []).\n:- use_module('" + rb0 + "').\n");
  auto m0 = mosa::Machine::create();
  mosa_test::check(m0->load_program(":- use_module('" + rc0 + "').\n").ok, "load reexport zero chain");
  mosa_test::check(succeeds(*m0, "\\+ moz_r2_rb0:current_op(_, _, re_bar), \\+ moz_r2_rc0:current_op(_, _, re_bar)."),
                   "reexported op(0) deletes operator in importer as well as reexporter");
  const auto ra1 = temp_file("moz_r2_ra1.pl", ":- module(moz_r2_ra1, [op(400, xfx, re_foo)]).\n");
  const auto rb1 = temp_file("moz_r2_rb1.pl",
                             ":- module(moz_r2_rb1, [op(400, xfx, re_foo), op(0, xfx, re_foo)]).\n"
                             ":- reexport('" + ra1 + "').\n");
  const auto rc1 = temp_file("moz_r2_rc1.pl", ":- module(moz_r2_rc1, []).\n:- use_module('" + rb1 + "').\n");
  auto m1 = mosa::Machine::create();
  mosa_test::check(m1->load_program(":- use_module('" + rc1 + "').\n").ok, "load reexport restore chain");
  mosa_test::check(
      succeeds(*m1, "moz_r2_rb1:current_op(400, xfx, re_foo), moz_r2_rc1:current_op(400, xfx, re_foo)."),
      "reexported positive op restores operator in importer as well as reexporter");
}

// BUG-08 R3 High 1: 一時定義を含む公開演算子列の再取り込み・別モジュール取り込み・ダイヤモンド reexport・再 consult。
void check_reimport_and_diamond_ops() {
  const auto seq =
      temp_file("moz_r3_seq.pl", ":- module(moz_r3_seq, [op(450, xfx, *), op(0, xfx, *), op(300, xf, *)]).\n");
  auto twice_user = mosa::Machine::create();
  mosa_test::check(twice_user->load_program(":- use_module('" + seq + "').\n:- use_module('" + seq + "').\n").ok &&
                       succeeds(*twice_user, "use_module('" + seq + "'), ensure_loaded('" + seq + "')."),
                   "repeated use_module and ensure_loaded into user succeed");
  mosa_test::check(
      twice_user->load_program(use_text("moz_r3_client", "", seq, "") + ":- use_module('" + seq + "').\n").ok &&
          succeeds(*twice_user, "moz_r3_client:current_op(300, xf, *), \\+ moz_r3_client:current_op(_, yfx, *)."),
      "another module imports seq after user already converted * to postfix");
  auto reconsult = mosa::Machine::create();
  mosa_test::check(reconsult->consult(seq) && reconsult->consult(seq) &&
                       succeeds(*reconsult, "current_op(300, xf, *), \\+ current_op(_, yfx, *)."),
                   "consult seq.pl twice succeeds");
  const auto m1 = temp_file("moz_r3_m1.pl", ":- module(moz_r3_m1, [op(400, xfx, ~)]).\n");
  const auto m2 = temp_file("moz_r3_m2.pl", ":- module(moz_r3_m2, [op(0, xfx, ~), op(300, xf, ~)]).\n");
  const auto m3 = temp_file("moz_r3_m3.pl",
                            ":- module(moz_r3_m3, []).\n:- reexport('" + m1 + "').\n:- reexport('" + m2 + "').\n");
  auto diamond = mosa::Machine::create();
  mosa_test::check(diamond->load_program(use_text("moz_r3_dc", "", m2, "") + ":- use_module('" + m3 + "').\n").ok &&
                       succeeds(*diamond, "moz_r3_dc:current_op(300, xf, ~), \\+ moz_r3_dc:current_op(_, xfx, ~)."),
                   "diamond use_module of m2 then m3 succeeds in client module");
  const auto m1u = temp_file("moz_r3_m1u.pl", ":- module(moz_r3_m1u, [op(0, xf, ~), op(400, xfx, ~)]).\n");
  const auto m3u = temp_file("moz_r3_m3u.pl",
                             ":- module(moz_r3_m3u, []).\n:- reexport('" + m1u + "').\n:- reexport('" + m2 + "').\n");
  auto diamond_user = mosa::Machine::create();
  mosa_test::check(diamond_user->load_program(":- use_module('" + m2 + "').\n:- use_module('" + m3u + "').\n").ok &&
                       succeeds(*diamond_user, "current_op(300, xf, ~), \\+ current_op(_, xfx, ~)."),
                   "diamond use_module of m2 then m3u succeeds in user");
  const auto exp_inf =
      temp_file("moz_r3_exp_inf.pl", ":- module(moz_r3_exp_inf, [op(300, xf, foo), op(0, xf, foo), op(400, xfx, foo)]).\n");
  auto pre_inf = mosa::Machine::create();
  mosa_test::check(pre_inf->load_program(":- op(500, yfx, foo).\n:- use_module('" + exp_inf + "').\n").ok &&
                       pre_inf->load_program(":- module(moz_r3_ic, []).\n:- op(500, yfx, foo).\n:- use_module('" +
                                             exp_inf + "').\n")
                           .ok &&
                       succeeds(*pre_inf, "current_op(400, xfx, foo), \\+ current_op(_, yfx, foo), "
                                          "moz_r3_ic:current_op(400, xfx, foo), \\+ moz_r3_ic:current_op(_, yfx, foo)."),
                   "caller with pre-existing 500 yfx foo imports exp_infix cleanly");
}

// BUG-08 R3 Medium 1 & 境界拒否: 上書き消滅済み正定義の exported_operators 整理と、真の列内衝突・不正順序の拒否。
void check_exported_op_dedup_and_rejections() {
  const auto ra = temp_file("moz_r3_ra.pl", ":- module(moz_r3_ra, [op(400, xfx, foo)]).\n");
  const auto rb = temp_file("moz_r3_rb.pl",
                            ":- module(moz_r3_rb, [op(500, xfx, foo)]).\n:- reexport('" + ra + "').\n");
  const auto rc = temp_file("moz_r3_rc.pl",
                            ":- module(moz_r3_rc, [op(500, yfx, foo)]).\n:- reexport('" + ra + "').\n");
  const auto rd = temp_file(
      "moz_r3_rd.pl",
      ":- module(moz_r3_rd, [op(500, yfx, bar), op(400, xfx, bar), op(300, xf, baz), op(0, xf, baz), op(400, xfx, baz)]).\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->load_program(":- use_module('" + rb + "').\n:- use_module('" + rc + "').\n"
                                         ":- use_module('" + rd + "').\n")
                       .ok,
                   "load reexport and single-list override modules");
  mosa_test::check(succeeds(*machine, "module_property(moz_r3_rb, exported_operators([op(400, xfx, foo)])), "
                                      "module_property(moz_r3_rc, exported_operators([op(400, xfx, foo)])), "
                                      "module_property(moz_r3_rd, exported_operators("
                                      "[op(400, xfx, bar), op(0, xf, baz), op(400, xfx, baz)]))."),
                   "exported_operators omits overwritten and deleted positive definitions");
  auto bad_intra = mosa::Machine::create();
  mosa_test::check(!bad_intra->load_program(":- module(moz_r3_bi, [op(300, xf, foo), op(400, xfx, foo), op(0, xf, foo)]).\n").ok &&
                       mentions(*bad_intra, "permission_error(create,operator,foo)"),
                   "intra-export-list infix/postfix coexistence is still rejected");
  auto bad_order = mosa::Machine::create();
  mosa_test::check(!bad_order->load_program(":- module(moz_r3_bo, [op(300, xf, +), op(0, yfx, +)]).\n").ok &&
                       mentions(*bad_order, "permission_error(create,operator,+)"),
                   "exporting postfix + before hiding base yfx + is still rejected");
  auto sneaky = mosa::Machine::create();
  mosa_test::check(!sneaky->load_program(":- module(moz_r3_sn, [op(300, xf, foo)]).\n:- op(0, xf, foo).\n"
                                         ":- reexport('" + ra + "').\n")
                        .ok &&
                       mentions(*sneaky, "permission_error(create,operator,foo)"),
                   "reexporting infix after local-only deletion of exported postfix is rejected");
}

// BUG-08 R3 追補: 重複 op(0, ...) や反対分類の一時消去バッチを交えたダイヤモンド reexport と左から右の culprit 順序。
void check_reexport_merge_and_culprit_order() {
  const auto dup0 = temp_file("moz_r4_dup0.pl",
                              ":- module(moz_r4_dup0, [op(450, xfx, *), op(0, xfx, *), op(300, xf, *), op(0, xfx, *)]).\n");
  auto m_dup = mosa::Machine::create();
  mosa_test::check(m_dup->load_program(":- use_module('" + dup0 + "').\n").ok &&
                       succeeds(*m_dup, "current_op(300, xf, *), "
                                        "module_property(moz_r4_dup0, exported_operators([op(300, xf, *), op(0, xfx, *)]))."),
                   "trailing duplicate op(0) does not unpair cancelled infix export");
  const auto d1 = temp_file("moz_r4_d1.pl", ":- module(moz_r4_d1, [op(400, xfx, ~)]).\n");
  const auto d0 = temp_file("moz_r4_d0.pl", ":- module(moz_r4_d0, [op(0, xfx, ~)]).\n");
  const auto dp = temp_file("moz_r4_dp.pl", ":- module(moz_r4_dp, [op(300, xf, ~)]).\n");
  const auto d3 = temp_file("moz_r4_d3.pl",
                            ":- module(moz_r4_d3, []).\n:- reexport('" + d1 + "').\n"
                            ":- reexport('" + d0 + "').\n:- reexport('" + dp + "').\n");
  const auto d4 = temp_file("moz_r4_d4.pl",
                            ":- module(moz_r4_d4, []).\n:- reexport('" + d3 + "').\n:- reexport('" + d0 + "').\n");
  auto m_dia = mosa::Machine::create();
  mosa_test::check(m_dia->load_program(use_text("moz_r4_dc", "", d4, "")).ok &&
                       succeeds(*m_dia, "moz_r4_dc:current_op(300, xf, ~), \\+ moz_r4_dc:current_op(_, xfx, ~), "
                                        "module_property(moz_r4_d4, exported_operators([op(300, xf, ~), op(0, xfx, ~)]))."),
                   "3-hop diamond reexport with trailing op(0) preserves closed cancellation pair");
  const auto inf = temp_file("moz_r4_inf.pl", ":- module(moz_r4_inf, [op(300, xf, foo), op(0, xf, foo), op(400, xfx, foo)]).\n");
  const auto clr = temp_file("moz_r4_clr.pl", ":- module(moz_r4_clr, [op(300, xf, foo), op(0, xf, foo)]).\n");
  const auto rev = temp_file("moz_r4_rev.pl",
                             ":- module(moz_r4_rev, []).\n:- reexport('" + inf + "').\n:- reexport('" + clr + "').\n");
  auto m_rev = mosa::Machine::create();
  mosa_test::check(m_rev->load_program(":- op(500, yfx, foo).\n:- use_module('" + rev + "').\n").ok &&
                       succeeds(*m_rev, "current_op(400, xfx, foo), "
                                        "module_property(moz_r4_rev, exported_operators([op(400, xfx, foo), op(0, xf, foo)]))."),
                   "reexporting cancelled postfix clear after surviving infix succeeds");
  auto m_ord = mosa::Machine::create();
  mosa_test::check(m_ord->load_program(":- module(moz_r4_ma, []).\n:- op(300, xf, a).\n").ok &&
                       succeeds(*m_ord, "op(300, xf, b), "
                                        "catch(op(450, xfx, [a, b]), error(permission_error(create, operator, a), _), true), "
                                        "catch(op(450, xfx, [a, ',', a]), error(permission_error(create, operator, a), _), true)."),
                   "define_user_ops reports earliest left-to-right culprit across module and user checks");
  auto m_mod_ord = mosa::Machine::create();
  mosa_test::check(m_mod_ord->load_program(":- op(300, xf, a).\n").ok &&
                       !m_mod_ord->load_program(":- module(moz_r4_mb, [op(400, xfx, a), op(500, xfx, ',')]).\n").ok &&
                       mentions(*m_mod_ord, "permission_error(create,operator,a)"),
                   "define_local_ops reports base conflict at index 0 before comma failure at index 1");
}

// BUG-08 R5 High 1: 反対分類正定義の前の op(0, ...) を後続の同指定子 op(0, ...) が落とさない。
void check_leading_zero_guard_export() {
  const auto single =
      temp_file("moz_r5_single.pl", ":- module(moz_r5_single, [op(0, yfx, +), op(300, xf, +), op(0, yfx, +)]).\n");
  auto u_single = mosa::Machine::create();
  mosa_test::check(u_single->load_program(":- use_module('" + single + "').\n").ok &&
                       succeeds(*u_single, "current_op(300, xf, +), \\+ current_op(_, yfx, +), "
                                           "module_property(moz_r5_single, exported_operators([op(300, xf, +), op(0, yfx, +)]))."),
                   "single module leading/trailing op(0) imports into user");
  auto c_single = mosa::Machine::create();
  mosa_test::check(c_single->load_program(use_text("moz_r5_sc", "", single, "")).ok &&
                       succeeds(*c_single, "moz_r5_sc:current_op(300, xf, +), \\+ moz_r5_sc:current_op(_, yfx, +), "
                                           "current_op(500, yfx, +)."),
                   "single module leading/trailing op(0) imports into client module");
  const auto m1 = temp_file("moz_r5_m1.pl", ":- module(moz_r5_m1, [op(0, yfx, +), op(300, xf, +)]).\n");
  const auto m2 = temp_file("moz_r5_m2.pl", ":- module(moz_r5_m2, [op(0, yfx, +)]).\n");
  const auto m3 = temp_file("moz_r5_m3.pl",
                            ":- module(moz_r5_m3, []).\n:- reexport('" + m1 + "').\n:- reexport('" + m2 + "').\n");
  const auto m4 = temp_file("moz_r5_m4.pl",
                            ":- module(moz_r5_m4, []).\n:- reexport('" + m3 + "').\n:- reexport('" + m3 + "').\n");
  const auto m1d = temp_file("moz_r5_m1d.pl",
                             ":- module(moz_r5_m1d, []).\n:- reexport('" + m1 + "').\n:- reexport('" + m1 + "').\n"
                             ":- reexport('" + m1 + "').\n");
  auto u_re = mosa::Machine::create();
  mosa_test::check(u_re->load_program(":- use_module('" + m3 + "').\n").ok &&
                       u_re->load_program(":- use_module('" + m4 + "').\n").ok &&
                       succeeds(*u_re, "current_op(300, xf, +), \\+ current_op(_, yfx, +), "
                                       "module_property(moz_r5_m3, exported_operators([op(300, xf, +), op(0, yfx, +)]))."),
                   "reexport m1 then m2 preserves leading op(0) guard into user");
  auto c_re = mosa::Machine::create();
  mosa_test::check(c_re->load_program(use_text("moz_r5_rc", "", m3, "")).ok &&
                       c_re->load_program(use_text("moz_r5_r4", "", m4, "")).ok &&
                       c_re->load_program(use_text("moz_r5_r1", "", m1d, "")).ok &&
                       succeeds(*c_re, "moz_r5_rc:current_op(300, xf, +), \\+ moz_r5_rc:current_op(_, yfx, +), "
                                       "moz_r5_r4:current_op(300, xf, +), moz_r5_r1:current_op(300, xf, +), "
                                       "module_property(moz_r5_m4, exported_operators([op(300, xf, +), op(0, yfx, +)])), "
                                       "module_property(moz_r5_m1d, exported_operators([op(0, yfx, +), op(300, xf, +)]))."),
                   "reexport m1+m2 and repeated reexports succeed in client modules");
  auto& impl = mosa::engine_impl(*c_re);
  const auto* mod4 = mosa::find_module(impl, impl.atoms.intern("moz_r5_m4"));
  const auto* mod1d = mosa::find_module(impl, impl.atoms.intern("moz_r5_m1d"));
  mosa_test::check(mod4 != nullptr && mod4->export_ops.size() == 3 && mod1d != nullptr && mod1d->export_ops.size() == 3,
                   "repeated reexport export_ops stays bounded");
}

// BUG-08 R5 Low 2: define_user_ops は同分類の別指定子に最終的に置き換わる中間指定子で既存モジュールと誤衝突しない。
void check_define_user_ops_overwritten() {
  const std::array<mosa::OpDef, 2> batch{mosa::OpDef{450, mosa::Specifier::Xfx, "+"},
                                         mosa::OpDef{480, mosa::Specifier::Yfx, "+"}};
  auto ok_m = mosa::Machine::create();
  mosa_test::check(ok_m->load_program(":- module(moz_r5_my, []).\n:- op(0, yfx, +).\n:- op(300, xf, +).\n").ok,
                   "load module masking yfx +");
  const auto ok_fail = mosa::define_user_ops(mosa::engine_impl(*ok_m), batch);
  mosa_test::check(!ok_fail.has_value() &&
                       succeeds(*ok_m, "current_op(480, yfx, +), \\+ current_op(_, xfx, +), "
                                       "findall(P-S, moz_r5_my:current_op(P, S, +), [200-fy, 300-xf])."),
                   "define_user_ops skips overwritten xfx when surviving yfx is masked");
  auto bad_m = mosa::Machine::create();
  mosa_test::check(bad_m->load_program(":- op(500, xfx, +).\n").ok &&
                       bad_m->load_program(":- module(moz_r5_mx, []).\n:- op(0, xfx, +).\n:- op(300, xf, +).\n").ok,
                   "load module masking xfx +");
  const auto bad_fail = mosa::define_user_ops(mosa::engine_impl(*bad_m), batch);
  mosa_test::check(bad_fail.has_value() && bad_fail->index == 1 && bad_fail->result == mosa::OpResult::InfixAndPostfix &&
                       succeeds(*bad_m, "current_op(500, xfx, +), \\+ current_op(_, yfx, +)."),
                   "define_user_ops still rejects unmasked surviving yfx at index 1");
  const std::array<mosa::OpDef, 3> aba{mosa::OpDef{450, mosa::Specifier::Xfx, "+"},
                                       mosa::OpDef{480, mosa::Specifier::Yfx, "+"},
                                       mosa::OpDef{490, mosa::Specifier::Xfx, "+"}};
  mosa_test::check(!mosa::define_user_ops(mosa::engine_impl(*bad_m), aba).has_value() &&
                       succeeds(*bad_m, "current_op(490, xfx, +), \\+ current_op(_, yfx, +)."),
                   "define_user_ops skips intermediate yfx when final surviving xfx is masked");
}

// BUG-08 R5 Low 3: apply_imports は import_ops / add_all 失敗時に target->imports と target->aliased を巻き戻す。
void check_apply_imports_op_rollback() {
  const auto src = temp_file("moz_r5_src.pl", ":- module(moz_r5_src, [src_p/1, op(300, xf, moz_r5_op)]).\nsrc_p(ok).\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->load_program(":- use_module('" + src + "', []).\n").ok &&
                       machine->load_program(":- module(moz_r5_dst, []).\n:- op(400, xfx, moz_r5_op).\n").ok,
                   "prepare conflicting source and target modules");
  auto& impl = mosa::engine_impl(*machine);
  const auto from = impl.atoms.intern("moz_r5_src");
  const auto into = impl.atoms.intern("moz_r5_dst");
  const auto op_fail = mosa::apply_imports(impl, from, into, mosa::ImportSpec{});
  const mosa::Module* dst = mosa::find_module(impl, into);
  mosa_test::check(op_fail.has_value() &&
                       mosa::write_term(impl.heap, impl.operators, *op_fail, {}, {}) ==
                           "permission_error(create,operator,moz_r5_op)" &&
                       dst != nullptr && dst->imports.empty() && !dst->aliased &&
                       machine->query("moz_r5_dst:src_p(_).").kind == mosa::StopKind::Exception,
                   "direct apply_imports rolls back imports on import_ops failure");
  const mosa::ImportSpec bad_alias{mosa::ImportSpec::Kind::Only,
                                   {mosa::Import{impl.atoms.intern("src_p"), 1, impl.atoms.intern("src_alias"), 0, 0},
                                    mosa::Import{impl.atoms.intern("src_p"), 1, impl.atoms.intern("atom"), 0, 0}},
                                   {}};
  const auto add_fail = mosa::apply_imports(impl, from, into, bad_alias);
  dst = mosa::find_module(impl, into);
  mosa_test::check(add_fail.has_value() && dst != nullptr && dst->imports.empty() && !dst->aliased &&
                       machine->query("moz_r5_dst:src_alias(_).").kind == mosa::StopKind::Exception,
                   "apply_imports rolls back imports and aliased on add_all failure");
  const auto tol = temp_file("moz_r5_tol.pl",
                             ":- module(moz_r5_tol, []).\n:- op(400, xfx, moz_r5_op).\n"
                             ":- true.\n:- if(true).\n:- use_module('" + src + "').\n:- endif.\n");
  mosa::TranslationLog log;
  impl.translation = &log;
  const bool tol_ok = machine->consult(tol);
  impl.translation = nullptr;
  const mosa::Module* tol_mod = mosa::find_module(impl, impl.atoms.intern("moz_r5_tol"));
  mosa_test::check(tol_ok && tol_mod != nullptr && tol_mod->imports.empty() && !tol_mod->aliased &&
                       machine->query("moz_r5_tol:src_p(_).").kind == mosa::StopKind::Exception,
                   "tolerated load does not leak imports when import_ops fails");
}

}  // namespace

int main() {
  check_module_text();
  check_not_first();
  check_reserved_module_names();
  check_bad_module_name();
  check_bad_export();
  check_rollback();
  check_use_conflict();
  check_two_sources();
  check_not_exported();
  check_not_module_file();
  check_use_errors();
  check_use_failed_rollback();
  check_reconsult_module();
  check_reload_keeps_ensure_loaded();
  check_renamed_module_file();
  check_dynamic_after_import();
  check_half_read_is_reread();
  check_qualified_clauses();
  check_qualified_declarations();
  check_meta_declarations();
  check_reexport_shape();
  check_user_export();
  check_exported_operators();
  check_print_while_portray_loads();
  check_flags_per_file();
  check_nested_file_flags();
  check_builtin_control_alias();
  check_neck_alias();
  check_builtin_export();
  check_nul_source();
  check_init_after_flag_restore();
  check_exported_zero_operator();
  check_user_op_with_masked_module();
  check_reexport_zero_order();
  check_reimport_and_diamond_ops();
  check_exported_op_dedup_and_rejections();
  check_reexport_merge_and_culprit_order();
  check_leading_zero_guard_export();
  check_define_user_ops_overwritten();
  check_apply_imports_op_rollback();
  return mosa_test::failures();
}
