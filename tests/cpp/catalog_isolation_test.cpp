// レビュー 2026-11-20 の H-28。mosac の翻訳は、捕まえなかった例外の文面の表（ADR 0007）を同梱するために
// library(messages_ja) と library(messages_en)（推移的に format と lists）を読む。前はそれをプログラムの機械で読んだので、
// 利用者のモジュール lists、format、messages_* を lib/ の物が置き換え、plan_units がそれをライブラリとして飛ばして、
// 利用者のモジュールの単位を出さなかった（IR のまま動いた）。ここはコンパイラを起こさずに目録を見る。
// 実際のビルドと --debug の追跡は tests/mosac/build_test.cmake の catalog_names。
#include "harness.hpp"

#include "codegen/codegen.hpp"
#include "codegen/emit_state.hpp"
#include "machine/internal.hpp"
#include "mosa/path_text.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using mosa::codegen::Project;
using mosa_test::check;

bool has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

void write_file(const std::filesystem::path& path, std::string_view text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out{path, std::ios::binary};
  out << text;
}

const std::string* file_text(const Project& project, std::string_view name) {
  for (const auto& file : project.files) {
    if (file.name == name) return &file.text;
  }
  return nullptr;
}

// 同梱する名前の数。翻訳済み（libraries）と原文だけ（source_only）の両方を数える。
std::size_t bundled(const Project& project, std::string_view name) {
  const auto count = [name](const std::vector<std::string>& names) {
    return static_cast<std::size_t>(std::count(names.begin(), names.end(), name));
  };
  return count(project.libraries) + count(project.source_only);
}

std::filesystem::path base() { return std::filesystem::path{MOSA_SOURCE_DIR} / "tests/tmp/catalog_isolation"; }

Project translate(const std::filesystem::path& main) {
  return mosa::codegen::translate_program(mosa::utf8_from_path(main), {});
}

// 文面の表が読むモジュールと同じ名前の利用者のモジュールも、ほかの名前と同じに単位 u1 になる。ファイルの名前も
// モジュールと同じにする（報告の再現の形。鍵は lists.pl で、同梱の library/lists.pl とはぶつからない）。文面の表と、
// そこから読む format と lists は今までどおり 1 つずつ同梱する（実行ファイルは例外の文面をそこから作る）。
void user_module_named(std::string_view module, std::string_view exports, std::string_view clauses,
                       std::string_view main_body) {
  const std::string name{module};
  const auto dir = base() / (name + "_" + std::string{exports.substr(0, exports.find('/'))});
  write_file(dir / (name + ".pl"), ":- module(" + name + ", [" + std::string{exports} + "]).\n" + std::string{clauses});
  write_file(dir / "main.pl", ":- use_module(" + name + ").\nmain :- " + std::string{main_body} + ".\n");
  const Project project = translate(dir / "main.pl");
  const std::string label = name + " exporting " + std::string{exports};
  check(project.ok && project.warnings.empty(), label + ": translated: " + project.diagnostic + project.warnings);
  check(file_text(project, "u1.cpp") != nullptr, label + ": the user's module has a unit");
  const std::string* main_file = file_text(project, "main.cpp");
  check(main_file != nullptr && has(*main_file, "#include \"u1.hpp\"  // " + name), label + ": u1 is the module");
  check(main_file != nullptr && has(*main_file, "\"" + name + ".pl\""), label + ": the user's file is embedded");
  const std::string* unit = file_text(project, "u1.cpp");
  // 単位の節のコメントは writeq の形なので、公開した述語の名前と開き括弧で見る。
  check(unit != nullptr && has(*unit, "// % " + std::string{exports.substr(0, exports.find('/'))} + "("),
        label + ": the unit holds the user's clauses");
  for (const std::string_view library : {"messages_ja", "messages_en", "format", "lists"}) {
    check(bundled(project, library) == 1, label + ": bundles " + std::string{library} + " once");
  }
}

void user_modules() {
  user_module_named("lists", "mine/1", "mine(1).\n", "mine(X), write(X), nl");
  // 報告の変種: library(lists) と同じ append/3 を公開する。
  user_module_named("lists", "append/3", "append([], L, L).\nappend([H|T], L, [H|R]) :- append(T, L, R).\n",
                    "append([a], [b], L), write(L), nl");
  user_module_named("format", "mine/1", "mine(2).\n", "mine(X), write(X), nl");
  user_module_named("messages_ja", "mine/1", "mine(3).\n", "mine(X), write(X), nl");
  user_module_named("messages_en", "mine/1", "mine(4).\n", "mine(X), write(X), nl");
}

// プログラムが自分で library(lists) を読んでも、文面の表が読む lists と同じファイルなので同梱は 1 つで、
// 鍵の重なり（mosac_duplicate_key）にもならない。
void program_loads_lists() {
  const auto dir = base() / "own_lists";
  write_file(dir / "main.pl", ":- use_module(library(lists)).\nmain :- append([a], [b], L), write(L), nl.\n");
  const Project project = translate(dir / "main.pl");
  check(project.ok && project.warnings.empty(), "own lists: translated: " + project.diagnostic + project.warnings);
  check(bundled(project, "lists") == 1 && bundled(project, "messages_ja") == 1, "own lists: bundled once");
  check(file_text(project, "u1.cpp") == nullptr, "own lists: library(lists) is not a program unit");
}

// プログラムが library(N) を読んだ後に、自分のファイルでモジュール N を宣言して奪う（H-28 の敵対的レビュー A1）。
// lib/N.pl はもうどのモジュールのファイルでもないが、起動時の最初の指示が読むので同梱し、奪った利用者のモジュールは
// 単位 u1 になる。前は同梱から落ち、実行ファイルが existence_error(source_sink, library(N)) で止まった。lists の形は
// その前の実装（文面の表を同じ機械で読んだ）では mosac_catalog_missing で翻訳が止まった。
void program_takes_over(std::string_view library) {
  const std::string name{library};
  const auto dir = base() / ("takeover_" + name);
  write_file(dir / "mine.pl", ":- module(" + name + ", [mine/1]).\nmine(1).\n");
  write_file(dir / "main.pl", ":- use_module(library(" + name + ")).\n:- use_module(mine).\nmain :- mine(X), write(X).\n");
  const Project project = translate(dir / "main.pl");
  const std::string label = "takeover " + name;
  check(project.ok && project.warnings.empty(), label + ": translated: " + project.diagnostic + project.warnings);
  check(bundled(project, name) == 1, label + ": the library whose module was taken over is still bundled");
  const std::string* main_file = file_text(project, "main.cpp");
  check(main_file != nullptr && has(*main_file, "#include \"u1.hpp\"  // " + name), label + ": u1 is the user's module");
}

// 節の本体にだけ書いた library(lists) も、ゴールのライブラリとして別の機械で読む（BUG-03）。文面の表を別の機械で
// 読むのはその後で、既に記録したファイル（lib/lists.pl）は read_catalogs が足さないので、同じ鍵が 2 度入って
// mosac_duplicate_key で翻訳が止まることはない。
void goal_loads_lists() {
  const auto dir = base() / "goal_lists";
  write_file(dir / "main.pl", "main :- use_module(library(lists)), lists:append([a], [b], L), write(L), nl.\n");
  const Project project = translate(dir / "main.pl");
  check(project.ok && project.warnings.empty(), "goal lists: translated: " + project.diagnostic + project.warnings);
  check(bundled(project, "lists") == 1 && bundled(project, "format") == 1, "goal lists: bundled once");
}

// 文面の表はプログラムの機械に何も足さない。プログラムが読んでいない lists の lists:append/3 は、mosa でも
// existence_error になる呼び出しなので、未定義の呼び出しの警告になる（前は文面の表が読んだ lists で黙っていた）。
void program_machine_untouched() {
  const auto dir = base() / "untouched";
  write_file(dir / "main.pl", "main :- lists:append([a], [b], L), write(L), nl.\n");
  const Project project = translate(dir / "main.pl");
  check(project.ok && has(project.warnings, "lists:append/3"), "untouched: warns: " + project.warnings);
}

// BUG-03: ゴールでだけ（または :- if(false). の分岐内で）名指す標準ライブラリが、同名の利用者モジュールを上書きしてはならない。
void goal_library_preserves_user_module() {
  const std::string my_lists =
      ":- module(lists, [my_pred/1, member/2]).\nmy_pred(user_ver).\nmember(only_user, [only_user]).\n";
  const auto check_case = [&](std::string_view tag, std::string_view app_src) {
    const auto dir = base() / ("goal_clobber_" + std::string{tag});
    write_file(dir / "my_lists.pl", my_lists);
    write_file(dir / "app.pl", app_src);
    const Project project = translate(dir / "app.pl");
    const std::string label = "goal clobber " + std::string{tag};
    check(project.ok && project.warnings.empty(), label + ": ok: " + project.diagnostic + project.warnings);
    const std::string* main_file = file_text(project, "main.cpp");
    check(main_file != nullptr && has(*main_file, "#include \"u1.hpp\"  // lists") && has(*main_file, "\"my_lists.pl\""),
          label + ": u1 is user lists");
    const std::string* unit = file_text(project, "u1.cpp");
    check(unit != nullptr && has(*unit, "// % my_pred(") && has(*unit, "// % member("),
          label + ": u1 keeps user clauses");
    for (const std::string_view library : {"format", "lists", "messages_ja", "messages_en"}) {
      check(bundled(project, library) == 1, label + ": bundles " + std::string{library} + " once");
    }
  };
  check_case("body",
             ":- use_module('my_lists.pl').\nnever_called :- use_module(library(format)).\n"
             "main :- my_pred(A), member(B, [only_user]), write(A-B), nl.\n");
  check_case("if_false",
             ":- use_module('my_lists.pl').\n:- if(false).\n:- use_module(library(lists)).\n:- endif.\n"
             "main :- my_pred(A), member(B, [only_user]), write(A-B), nl.\n");
}

// BUG-03: ルートファイル自身が module(lists, ...) を宣言しても、ゴールライブラリで上書きされず u0 が生成される。
void goal_library_preserves_root_module() {
  const auto dir = base() / "goal_root_lists";
  write_file(dir / "root_lists.pl",
             ":- module(lists, [main/0]).\nnever_called :- use_module(library(format)).\n"
             "main :- write(root_lists_ok), nl.\n");
  const Project project = translate(dir / "root_lists.pl");
  check(project.ok && project.warnings.empty(), "goal root lists: ok: " + project.diagnostic + project.warnings);
  const std::string* main_file = file_text(project, "main.cpp");
  check(main_file != nullptr && has(*main_file, "#include \"u0.hpp\"  // lists"), "goal root lists: u0 is lists");
  const std::string* unit = file_text(project, "u0.cpp");
  check(unit != nullptr && has(*unit, "pmain_0"), "goal root lists: u0 has main/0");
  check(bundled(project, "format") == 1 && bundled(project, "lists") == 1,
        "goal root lists: bundles format and lists once");
}

// BUG-03: ゴールライブラリで利用者モジュールが上書きされると、利用者の未定義 export 検査まで素通りする。
void goal_library_preserves_user_export_check() {
  const auto dir = base() / "goal_bad_export";
  write_file(dir / "bad_lists.pl", ":- module(lists, [my_pred/1, typo/0]).\nmy_pred(1).\n");
  write_file(dir / "app.pl",
             ":- use_module('bad_lists.pl').\nnever :- use_module(library(format)).\nmain :- my_pred(X), write(X).\n");
  const Project project = translate(dir / "app.pl");
  check(!project.ok && has(project.diagnostic, "lists:typo/0"),
        "goal export check: reports lists:typo/0: " + project.diagnostic);
}

// BUG-03: ゴールライブラリが multifile 述語に足す節が翻訳時の指紋へ混入しないこと。
void goal_library_preserves_multifile_fingerprint() {
  mosa::rt::bundle_library(
      "goal_mf_unit",
      ":- module(goal_mf_unit, [touch/0]).\n:- multifile(user:mf_hook/1).\nuser:mf_hook(from_lib).\ntouch.\n");
  const auto dir = base() / "goal_multifile";
  write_file(dir / "app.pl",
             ":- multifile(mf_hook/1).\nmf_hook(base).\nnever :- use_module(library(goal_mf_unit)).\n"
             "main :- mf_hook(X), write(X), nl.\n");
  const Project project = translate(dir / "app.pl");
  check(project.ok && project.warnings.empty(), "goal multifile: ok: " + project.diagnostic + project.warnings);
  auto baseline = mosa::Machine::create();
  check(baseline->load_program(":- multifile(mf_hook/1).\nmf_hook(base).\n").ok, "goal multifile: baseline load");
  auto& impl = mosa::engine_impl(*baseline);
  const mosa::Predicate* pred =
      mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("mf_hook"), 1});
  check(pred != nullptr, "goal multifile: baseline predicate found");
  const std::string expected_fp = pred == nullptr ? std::string{} : mosa::codegen::hex64(mosa::clause_fingerprint(impl.atoms, *pred));
  const std::string* unit = file_text(project, "u0.cpp");
  check(unit != nullptr && has(*unit, "pmf_5fhook_1") && has(*unit, "// % mf_hook(base).") &&
            !has(*unit, "from_lib") && has(*unit, expected_fp),
        "goal multifile: u0 matches base fingerprint without from_lib");
}

// BUG-03: 隔離後も、ゴールライブラリが定義・宣言する述語への修飾呼び出し等の既存警告仕様が変わらないこと。
void goal_library_warnings_preserved() {
  mosa::rt::bundle_library(
      "goal_warn_lib",
      ":- module(goal_warn_lib, [ok_p/1, dyn_p/1]).\n:- dynamic(dyn_p/1).\nok_p(1).\nuser:goal_user_hook(1).\n");
  const auto dir = base() / "goal_warnings";
  write_file(dir / "apply_warn.pl",
             "main :- use_module(library(apply)), apply:maplist(atom_length, [a], _), maplist(atom_length, [a], _), "
             "apply:no_such_pred(1).\n");
  const Project apply_proj = translate(dir / "apply_warn.pl");
  check(apply_proj.ok, "goal warnings apply: ok: " + apply_proj.diagnostic);
  check(!has(apply_proj.warnings, "apply:maplist/3"), "goal warnings: qualified maplist quiet: " + apply_proj.warnings);
  check(has(apply_proj.warnings, ":- dynamic(maplist/3)."),
        "goal warnings: unqualified maplist warns: " + apply_proj.warnings);
  check(has(apply_proj.warnings, "apply:no_such_pred/1"),
        "goal warnings: undefined qualified warns: " + apply_proj.warnings);
  write_file(dir / "caller_mod.pl", ":- module(caller_mod, [run/0]).\nrun :- goal_user_hook(_).\n");
  write_file(dir / "dyn_and_user.pl",
             ":- use_module(caller_mod).\nnever :- use_module(library(goal_warn_lib)).\n"
             "main :- goal_warn_lib:dyn_p(_), run.\n");
  const Project dyn_proj = translate(dir / "dyn_and_user.pl");
  check(dyn_proj.ok && dyn_proj.warnings.empty(),
        "goal warnings dyn/user: no warnings: " + dyn_proj.diagnostic + dyn_proj.warnings);
}

// BUG-03 レビュー修正: (a) プログラム側の import が user をシャドーイングする場合に警告が消えないこと、
// (b) as 別名 import 先へのゴールライブラリ multifile 定義で誤警告が出ないこと、
// (c) ゴールライブラリの user 空 multifile 宣言が他モジュールへ継承されないこと。
void goal_library_shadowed_by_import() {
  mosa::rt::bundle_library(
      "goal_shadow_lib",
      ":- module(goal_shadow_lib, [touch/0]).\nuser:shadowed_pred(from_user).\ntouch.\n");
  const auto dir = base() / "goal_shadow";
  write_file(dir / "other_mod.pl",
             ":- module(other_mod, [missing_p/1]).\n:- if(false).\nmissing_p(1).\n:- endif.\n");
  write_file(dir / "caller_shadow.pl",
             ":- module(caller_shadow, [run/0]).\n"
             ":- use_module(other_mod, [missing_p/1 as shadowed_pred]).\nrun :- shadowed_pred(_).\n");
  write_file(dir / "app.pl",
             ":- use_module(caller_shadow).\nnever :- use_module(library(goal_shadow_lib)).\nmain :- run.\n");
  const Project project = translate(dir / "app.pl");
  check(project.ok && has(project.warnings, "caller_shadow:shadowed_pred/1"),
        "goal shadow: import blocks user fallback: " + project.diagnostic + project.warnings);
}

void goal_library_multifile_alias_import() {
  mosa::rt::bundle_library("goal_mf_base", ":- module(goal_mf_base, [orig/1]).\n:- multifile(orig/1).\n");
  mosa::rt::bundle_library(
      "goal_mf_ext",
      ":- module(goal_mf_ext, [touch/0]).\n:- use_module(library(goal_mf_base)).\n"
      ":- multifile(goal_mf_base:orig/1).\ngoal_mf_base:orig(from_ext).\ntouch.\n");
  const auto dir = base() / "goal_mf_alias";
  write_file(dir / "caller_alias.pl",
             ":- module(caller_alias, [run/0]).\n"
             ":- use_module(library(goal_mf_base), [orig/1 as aliased_orig]).\nrun :- aliased_orig(_).\n");
  write_file(dir / "app.pl",
             ":- use_module(caller_alias).\nnever :- use_module(library(goal_mf_ext)).\nmain :- run.\n");
  const Project project = translate(dir / "app.pl");
  check(project.ok && project.warnings.empty(),
        "goal multifile alias: no false warning: " + project.diagnostic + project.warnings);
}

void goal_library_empty_multifile_user() {
  mosa::rt::bundle_library("goal_empty_mf",
                           ":- module(goal_empty_mf, [touch/0]).\n:- multifile(user:empty_mf/1).\ntouch.\n");
  const auto dir = base() / "goal_empty_mf";
  write_file(dir / "caller_mf.pl", ":- module(caller_mf, [run/0]).\nrun :- empty_mf(_).\n");
  write_file(dir / "app.pl",
             ":- use_module(caller_mf).\nnever :- use_module(library(goal_empty_mf)).\n"
             "main :- empty_mf(_), run.\n");
  const Project project = translate(dir / "app.pl");
  check(project.ok && has(project.warnings, "caller_mf:empty_mf/1") && !has(project.warnings, "app.pl:"),
        "goal empty multifile: user only, not inherited: " + project.diagnostic + project.warnings);
}

void goal_library_resolution_matches_runtime() {
  goal_library_shadowed_by_import();
  goal_library_multifile_alias_import();
  goal_library_empty_multifile_user();
}

// BUG-03 レビュー修正: 分岐内または無条件で library(format) を読んだ後に利用者モジュール format が乗っ取っても、
// ゴールに use_module(library(format)) があれば再読込して format:append/3 に誤警告を出さないこと。
void goal_library_reloaded_after_takeover() {
  const auto dir = base() / "goal_takeover_reload";
  write_file(dir / "my_format.pl", ":- module(format, [mine/1]).\nmine(1).\n");
  write_file(dir / "app_branch.pl",
             ":- dynamic(skip/0).\n:- initialization(assertz(skip)).\n"
             ":- if(\\+ skip).\n:- use_module(library(format)).\n:- endif.\n"
             ":- use_module(my_format).\n"
             "main :- use_module(library(format)), format:append([a], [b], _), mine(_).\n");
  const Project branch_proj = translate(dir / "app_branch.pl");
  check(branch_proj.ok && branch_proj.warnings.empty(),
        "goal takeover branch: no warning: " + branch_proj.diagnostic + branch_proj.warnings);
  write_file(dir / "app_uncond.pl",
             ":- use_module(library(format)).\n:- use_module(my_format).\n"
             "main :- use_module(library(format)), format:append([a], [b], _), mine(_).\n");
  const Project uncond_proj = translate(dir / "app_uncond.pl");
  check(uncond_proj.ok && uncond_proj.warnings.empty(),
        "goal takeover uncond: no warning: " + uncond_proj.diagnostic + uncond_proj.warnings);
}

}  // namespace

int main() {
  std::filesystem::remove_all(base());
  user_modules();
  program_loads_lists();
  program_takes_over("lists");
  program_takes_over("apply");
  goal_loads_lists();
  program_machine_untouched();
  goal_library_preserves_user_module();
  goal_library_preserves_root_module();
  goal_library_preserves_user_export_check();
  goal_library_preserves_multifile_fingerprint();
  goal_library_warnings_preserved();
  goal_library_resolution_matches_runtime();
  goal_library_reloaded_after_takeover();
  return mosa_test::failures();
}
