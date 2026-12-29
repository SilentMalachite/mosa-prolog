// mosatest --diff は、モジュールのファイルを組み立てられないと報告する（レビュー 2026-11-20 の H-42）。
// 組み立ては試験のゴールを節 '$mosa_diff_goal'(K, ...) にしてファイルの後ろに足し、user から問い合わせる。
// :- module(m, []) の後ろに足した節は m に入るので、前は両方の側が同じ existence_error を返し、試験を流さずに
// 一致と数えた。ファイルの中で節を user に置く道は無い（SPEC 第 5 節）ので、組み立てない側に倒す。

#include "codegen.hpp"
#include "diff.hpp"
#include "harness.hpp"
#include "lgt_io.hpp"
#include "mosa/messages.hpp"
#include "mosa/path_text.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace {

std::string fixture(const std::string& name, const std::string& text) {
  const std::string dir = std::string(MOSA_SOURCE_DIR) + "/tests/tmp/diff_module";
  std::error_code error;
  const std::string path = dir + "/" + name;
  std::filesystem::create_directories(mosa::path_from_utf8(path).parent_path(), error);
  std::ofstream file(mosa::path_from_utf8(path), std::ios::binary | std::ios::trunc);
  file << text;
  return path;
}

void check_catalogs() {
  for (const mosa::MessageLanguage language : {mosa::MessageLanguage::Ja, mosa::MessageLanguage::En}) {
    const std::string text = mosa::render_message_fresh(language, "diff_module_file", std::array<std::string, 1>{"m"});
    mosa_test::check(!text.empty() && text.find("diff_module_file") == std::string::npos && text.find('m') != std::string::npos,
                     "diff_module_file in both catalogs: " + text);
  }
}

void check_generated_goals() {
  // 差分が 0 件でも両側とも未定義述語に化けていれば誤合格なので、足した節の実行結果そのものを見る。
  const auto path = mosa::path_from_utf8(fixture("flags.pl",
      "q(ok).\n:- set_prolog_flag(japanese_punctuation,true).\n"
      ":- char_conversion(p,q).\n:- char_conversion(q,r).\n:- set_prolog_flag(char_conversion,on).\n"
      "test(t,(p(ok),atom('（'),'current_prolog_flag'(char_conversion,on)),true).\n"));
  const auto source = mosa::diff_source(path);
  const auto lines = mosa::run_diff_file(path, path.parent_path(), source,
      [&](mosa::Machine& machine, const std::filesystem::path&) { return machine.load_program(source.source).ok; });
  mosa_test::check(source.error.empty() && lines.size() == 2 && lines.front().text == "true",
                   "the generated goal calls q/1 and retains the conversion flag: " + source.error);
}

void check_many_variables() {
  std::string vars = "X0";
  for (int index = 1; index < 1024; ++index) vars += ",X" + std::to_string(index);
  const auto path = mosa::path_from_utf8(fixture("many.pl", "test(t,nonvar([" + vars + "]),true).\n"));
  const auto source = mosa::diff_source(path);
  auto machine = mosa::Machine::create();
  if (source.goals.size() != 1 || !machine->load_program(source.source).ok) {
    mosa_test::check(false, "1024 variables in the generated clause: " + source.error);
    return;
  }
  const auto stop = machine->query(source.goals.front().query + ".");
  mosa_test::check(stop.kind == mosa::StopKind::Success && stop.bindings.size() == 1024,
                   "all 1024 variables survive the generated query");
}

void check_operator_and_conversion_edges() {
  // 裸の演算子アトム目標と :- 削除後も追記節が正規形で読める。
  const auto op_path = mosa::path_from_utf8(
      fixture("ops.pl", ":- op(0, xfx, :-).\ntest(op_atom, +, error(existence_error(procedure, (+)/0), _)).\n"));
  const auto op_src = mosa::diff_source(op_path);
  const auto op_lines = mosa::run_diff_file(op_path, op_path.parent_path(), op_src,
      [&](mosa::Machine& machine, const std::filesystem::path&) { return machine.load_program(op_src.source).ok; });
  mosa_test::check(op_src.error.empty() && op_lines.size() == 2 && op_lines.back().text == "ok",
                   "bare op atom and deleted :- load cleanly: " + (op_lines.empty() ? op_src.error : op_lines.back().text));
  // 区切り文字入れ替え（原像あり）と逆写像のない区切り変換の双方が構文エラー崩壊しない。
  const auto swap_path = mosa::path_from_utf8(fixture(
      "swap.pl", ":- char_conversion('(', '[').\n:- char_conversion('[', '(').\n"
                 ":- set_prolog_flag(char_conversion, on).\ntest[s, true, true).\n"));
  const auto swap_src = mosa::diff_source(swap_path);
  const auto swap_lines = mosa::run_diff_file(swap_path, swap_path.parent_path(), swap_src,
      [&](mosa::Machine& machine, const std::filesystem::path&) { return machine.load_program(swap_src.source).ok; });
  mosa_test::check(swap_src.error.empty() && swap_src.goals.size() == 1 && swap_lines.size() == 2 &&
                       swap_lines.front().text == "true" && swap_lines.back().text == "ok",
                   "swapped delimiter conversion loads cleanly: " + (swap_lines.empty() ? swap_src.error : swap_lines.back().text));
  const auto lost_path = mosa::path_from_utf8(fixture(
      "lost.pl", ":- char_conversion('.', '!').\n:- set_prolog_flag(char_conversion, on).\n"));
  const auto lost_src = mosa::diff_source(lost_path);
  const auto lost_lines = mosa::run_diff_file(lost_path, lost_path.parent_path(), lost_src,
      [&](mosa::Machine& machine, const std::filesystem::path&) { return machine.load_program(lost_src.source).ok; });
  mosa_test::check(lost_src.error.empty() && lost_lines.size() == 1 && lost_lines.back().text == "ok",
                   "irreversible delimiter conversion skips clause appending cleanly");
}

void check_lgt_pass_exception_text() {
  const auto canary = mosa::path_from_utf8(fixture("canary.txt", "keep\n"));
  const auto lgt_path = mosa::path_from_utf8(fixture(
      "pass_err.lgt",
      "test(err_choice, errors([type_error(_, _), domain_error(_, _)])) :- atom_length(1, _).\n"));
  const auto src = mosa::diff_source(lgt_path);
  // 意図的に logtalk/prolog の外を dir として渡し、relative_dir の ".." 拒否と試験ファイル保護も確認する。
  const auto lines = mosa::run_diff_file(lgt_path, lgt_path.parent_path(), src,
      [&](mosa::Machine& machine, const std::filesystem::path&) { return machine.load_program(src.source).ok; });
  const auto self = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "cpp" / "diff_module_test.cpp";
  mosa_test::check(src.error.empty() && !lines.empty() &&
                       lines.front().text.find("pass type_error(") == 0,
                   "lgt errors(...) pass includes actual exception term: " +
                       (lines.empty() ? src.error : lines.front().text));
  mosa_test::check(std::filesystem::exists(canary) && std::filesystem::exists(self),
                   "run_diff_file outside logtalk/prolog never deletes tests/");
}

void check_quote_and_newline_conversion() {
  const auto check_pass = [](const std::string& name, const std::string& body) {
    const auto path = mosa::path_from_utf8(fixture(name, body));
    const auto src = mosa::diff_source(path);
    const auto lines = mosa::run_diff_file(path, path.parent_path(), src,
        [&](mosa::Machine& machine, const std::filesystem::path&) { return machine.load_program(src.source).ok; });
    mosa_test::check(src.error.empty() && src.goals.size() == 1 && lines.size() == 2 &&
                         lines.front().text == "true" && lines.back().text == "ok",
                     name + " loads and passes: " + (lines.empty() ? src.error : lines.back().text));
  };
  check_pass("quote_swap.pl",
             ":- char_conversion('\\'', 'a').\n:- char_conversion('~', '\\'').\n"
             ":- set_prolog_flag(char_conversion, on).\ntest(t1, true, true).\n");
  check_pass("nl_swap.pl",
             ":- char_conversion('\\n', 'x').\n:- char_conversion('~', '\\n').\n"
             ":- set_prolog_flag(char_conversion, on). test(t_nl, true, true).~");
  const auto lost_layout = mosa::path_from_utf8(fixture(
      "all_layout_lost.pl",
      ":- char_conversion('\\n', 'a').\n:- char_conversion(' ', 'a').\n"
      ":- char_conversion('\\t', 'a').\n:- char_conversion('\\r', 'a').\n"
      ":- char_conversion('%', 'a').\n:- set_prolog_flag(char_conversion, on)."));
  const auto lost_src = mosa::diff_source(lost_layout);
  const auto lost_lines = mosa::run_diff_file(lost_layout, lost_layout.parent_path(), lost_src,
      [&](mosa::Machine& machine, const std::filesystem::path&) { return machine.load_program(lost_src.source).ok; });
  mosa_test::check(lost_src.error.empty() && lost_lines.size() == 1 && lost_lines.back().text == "ok",
                   "all_layout_lost.pl falls back cleanly without syntax error");
}

void check_lgt_io_external_suite() {
  const mosa::LgtIo io = mosa::lgt_io_context("/ext_no_tests/logtalk/prolog/predicates/atom_length_2/tests.lgt",
                                              "predicates/atom_length_2");
  mosa_test::check(io.suite.is_absolute() && io.scratch.is_absolute(),
                   "external suite keeps absolute io.suite and io.scratch");
  const auto sub = mosa::path_from_utf8(fixture("cwd_sub/keep.txt", "ok\n")).parent_path();
  struct RestoreCwd {
    std::filesystem::path prev;
    explicit RestoreCwd(const std::filesystem::path& next) {
      std::error_code error;
      prev = std::filesystem::current_path(error);
      if (!error) std::filesystem::current_path(next, error);
    }
    ~RestoreCwd() {
      std::error_code error;
      if (!prev.empty()) std::filesystem::current_path(prev, error);
    }
  } restore{sub};
  auto machine = mosa::Machine::create();
  const mosa::LgtSuper ran = mosa::lgt_run_super(*machine, io, "file_path(sample, P)");
  mosa_test::check(ran.kind == mosa::LgtSuperKind::Ok, "file_path succeeds after cwd move on external suite");
}

void check_lgt_units_bundles_suite_libraries() {
  const auto root = mosa::path_from_utf8(std::string(MOSA_SOURCE_DIR) + "/tests/tmp/diff_module/lgt_units");
  std::error_code error;
  std::filesystem::remove_all(root, error);
  fixture("lgt_units/logtalk/prolog/predicates/between_3/tests.lgt", "test(b, true) :- {between(1, 1, 1)}.\n");
  const mosa::codegen::Project project = mosa::codegen::translate_units(mosa::utf8_from_path(root), {});
  std::string main_cpp;
  for (const mosa::codegen::ProjectFile& file : project.files) {
    if (file.name == "main.cpp") main_cpp = file.text;
  }
  mosa_test::check(project.ok && !main_cpp.empty(), "translate_units succeeds for .lgt without MOSA_LIB: " + project.diagnostic);
  for (const char* lib : {"apply", "between", "format", "japanese", "lists", "strings"}) {
    const std::string needle = std::string{"{std::string_view{\""} + lib + "\",";
    const auto klib_at = main_cpp.find("kLibraries");
    mosa_test::check(klib_at != std::string::npos && main_cpp.find(needle, klib_at) != std::string::npos,
                     std::string{"kLibraries bundles suite library: "} + lib);
  }
  std::filesystem::remove_all(root, error);
}

void check_lgt_io_traversal_guard() {
  const auto canary = mosa::path_from_utf8(fixture("canary.txt", "keep\n"));
  const auto file = mosa::path_from_utf8(fixture("dummy.lgt", ""));
  const std::string file_text = mosa::utf8_from_path(file);
  for (const char* bad : {"../..", "/tmp", "a/../../.."}) {
    const mosa::LgtIo io = mosa::lgt_io_context(file_text, bad);
    mosa_test::check(io.scratch.empty(), std::string{"lgt_io_context rejects traversal: "} + bad);
  }
  mosa::LgtIo forged = mosa::lgt_io_context(file_text, "sub");
  forged.scratch = forged.suite / "../..";
  mosa::lgt_io_cleanup(forged);
  mosa_test::check(std::filesystem::exists(canary), "lgt_io_cleanup refuses scratch outside suite");
}

}  // namespace

int main() {
  check_catalogs();
  check_generated_goals();
  check_many_variables();
  check_operator_and_conversion_edges();
  check_quote_and_newline_conversion();
  check_lgt_pass_exception_text();
  check_lgt_io_traversal_guard();
  check_lgt_io_external_suite();
  check_lgt_units_bundles_suite_libraries();
  const mosa::DiffSource module =
      mosa::diff_source(mosa::path_from_utf8(fixture("modfile.pl", ":- module(modfile, []).\ntest(mf_ok, true, true).\n"
                                                                 "test(mf_bad, fail, true).\n")));
  mosa_test::check(module.error.find("modfile") != std::string::npos, "a module file is not assembled: " + module.error);
  // モジュールを使うだけのファイルは、足した節が user に入るので今までどおり組み立てる。
  const mosa::DiffSource user = mosa::diff_source(mosa::path_from_utf8(
      fixture("uses.pl", ":- use_module(library(lists)).\ntest(uses_ok, append([a], [b], [a, b]), true).\n")));
  mosa_test::check(user.error.empty(), "a file that only uses a module is assembled: " + user.error);
  mosa_test::check(user.goals.size() == 1, "the one goal is assembled");
  return mosa_test::failures();
}
