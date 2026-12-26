// Muse のレビューの中。docs/agreement.json の既存の中身が壊れていても、write_agreement は落ちずに捨てて書き直す。
// 前は std::stoll が "-" や 20 桁の数で例外を投げ、負の数は std::size_t で巨大な件数になった。
// 一時ファイルは tests/tmp/agreement-json。

#include "harness.hpp"

#include "machine/diff.hpp"
#include "mosa/diff.hpp"
#include "mosa/path_text.hpp"

#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

namespace {

void put(const std::filesystem::path& path, std::string_view text) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::string read_text(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

void check_broken(const std::filesystem::path& json, std::string_view label, std::string_view old_text) {
  put(json, old_text);
  mosa::DiffStats stats;
  stats.files = 3;
  const bool written = mosa::write_agreement(json, "tests/pl", stats);
  const std::string text = read_text(json);
  mosa_test::check(written, std::string{label} + ": written");
  mosa_test::check(text.find("\"tests/pl\"") != std::string::npos, std::string{label} + ": new label, got " + text);
  mosa_test::check(text.find("\"x\"") == std::string::npos, std::string{label} + ": broken section dropped, got " + text);
}

// レビュー L-40。欄の名前は、日本語のディレクトリでもどの OS でも UTF-8 の字面になる。Windows の generic_string は
// ANSI コードページへ写すので、前は日本語の名前を写せずに投げるか、別の字に替えた。
void check_label() {
  std::string label;
  try {
    label = mosa::diff_label(mosa::path_from_utf8("tests/日本語/"));
  } catch (const std::exception& error) {
    label = std::string{"threw: "} + error.what();
  }
  mosa_test::check(label == "tests/日本語", "UTF-8 label, got " + label);
}

// レビュー L-39。欄の名前の制御文字は逃がして書き、読むときに戻す。前は " と \ だけを逃がしたので、タブの入った
// ディレクトリの名前で JSON が読めず、読み手も \t を t と取った。同じ名前で書き直すと 1 つの欄を置き換える。
void check_control_label(const std::filesystem::path& json) {
  std::error_code error;
  std::filesystem::remove(json, error);
  mosa::DiffStats stats;
  stats.files = 1;
  mosa_test::check(mosa::write_agreement(json, "dir\ttab\n\x01", stats), "control label written");
  stats.files = 2;
  mosa_test::check(mosa::write_agreement(json, "dir\ttab\n\x01", stats), "control label rewritten");
  mosa_test::check(mosa::write_agreement(json, "tests/pl", stats), "second label written");
  const std::string text = read_text(json);
  mosa_test::check(text.find("\"dir\\ttab\\n\\u0001\":{\"files\":2,") != std::string::npos,
                   "control label escaped and replaced, got " + text);
  mosa_test::check(text.find("\"files\":1,") == std::string::npos, "old section replaced, got " + text);
  mosa_test::check(text.find('\t') == std::string::npos && text.find('\x01') == std::string::npos, "no raw control");
  mosa_test::check(text.find("\"tests/pl\"") != std::string::npos, "other label kept");
}

// レビュー L-39。--report が .md なら、隣に書く .md と同じファイルになるので、作る前に断る。work も作らない。
void check_report_clash(const std::filesystem::path& root) {
  const std::filesystem::path dir = root / "clash_dir";
  std::filesystem::create_directories(dir);
  put(dir / "a.pl", "test(a, true, true).\n");
  for (const char* name : {"clash.md", "clash.MD"}) {
    mosa::DiffArgs args;
    args.dir = mosa::utf8_from_path(dir);
    args.report = mosa::utf8_from_path(root / name);
    args.work = mosa::utf8_from_path(root / "clash_work");
    args.cmake = mosa::utf8_from_path(root / "no-such-cmake");
    args.ok = true;
    mosa_test::check(mosa::run_diff(args) == 1, std::string{name} + ": refused");
    std::error_code error;
    mosa_test::check(!std::filesystem::exists(root / "clash_work", error), std::string{name} + ": nothing built");
    mosa_test::check(!std::filesystem::exists(root / name, error), std::string{name} + ": no report");
  }
}

bool exists_any(const std::filesystem::path& path) {
  std::error_code error;
  return std::filesystem::symlink_status(path, error).type() != std::filesystem::file_type::not_found;
}

int run_diff_capturing(const mosa::DiffArgs& args, std::string& err_out) {
  std::ostringstream captured;
  std::streambuf* const saved = std::cerr.rdbuf(captured.rdbuf());
  const int code = mosa::run_diff(args);
  std::cerr.rdbuf(saved);
  err_out = captured.str();
  return code;
}

// BUG-15B。指定していない隣接 .md（README.md や空の .md、手書きの pair.md）を保護し、JSON 側も切り詰めない。
void check_protect_sibling_markdown(const std::filesystem::path& root) {
  const auto dir = root / "md_guard";
  const auto pl_dir = dir / "pl";
  std::filesystem::create_directories(pl_dir);
  put(pl_dir / "a.pl", "test(a, true, true).\n");
  put(dir / "README.md", "# ORIGINAL README\n");
  mosa::DiffStats stats;
  stats.files = 1;
  mosa_test::check(!mosa::write_agreement(dir / "README.json", "tests/pl", stats), "README.json refused");
  mosa_test::check(read_text(dir / "README.md") == "# ORIGINAL README\n", "README.md preserved after README.json");
  mosa_test::check(!exists_any(dir / "README.json"), "README.json not created");
  mosa_test::check(!mosa::write_agreement(dir / "README", "tests/pl", stats), "extensionless README refused");
  mosa_test::check(read_text(dir / "README.md") == "# ORIGINAL README\n", "README.md preserved after README");
  mosa_test::check(!exists_any(dir / "README"), "extensionless README not created");
  put(dir / "empty_readme.md", "");
  mosa_test::check(!mosa::write_agreement(dir / "empty_readme.json", "tests/pl", stats), "empty sibling .md refused");
  mosa_test::check(read_text(dir / "empty_readme.md").empty(), "empty sibling .md kept empty");
  mosa_test::check(!exists_any(dir / "empty_readme.json"), "empty_readme.json not created");
  mosa_test::check(mosa::write_agreement(dir / "pair.json", "tests/pl", stats), "seed valid pair.json");
  const std::string saved_pair = read_text(dir / "pair.json");
  put(dir / "pair.md", "# Hand Notes\n");
  stats.files = 9;
  mosa_test::check(!mosa::write_agreement(dir / "pair.json", "tests/pl", stats), "hand-written pair.md refused");
  mosa_test::check(read_text(dir / "pair.json") == saved_pair, "pair.json not truncated when pair.md is refused");
  mosa_test::check(read_text(dir / "pair.md") == "# Hand Notes\n", "pair.md preserved");
  for (const char* name : {"README.json", "README"}) {
    mosa::DiffArgs args;
    args.dir = mosa::utf8_from_path(pl_dir);
    args.report = mosa::utf8_from_path(dir / name);
    args.work = mosa::utf8_from_path(dir / "work");
    args.cmake = mosa::utf8_from_path(dir / "no-such-cmake");
    args.ok = true;
    std::string err_out;
    mosa_test::check(run_diff_capturing(args, err_out) == 1, std::string{name} + ": run_diff refused");
    mosa_test::check(err_out.find("README.md") != std::string::npos,
                     std::string{name} + ": diagnostic names README.md, got " + err_out);
    mosa_test::check(!exists_any(dir / "work"), std::string{name} + ": work not created");
    mosa_test::check(!exists_any(dir / name), std::string{name} + ": report not created");
    mosa_test::check(read_text(dir / "README.md") == "# ORIGINAL README\n", std::string{name} + ": README.md kept");
  }
}

// BUG-15B。非互換な既存 JSON（config.json、conformance.json、空白のみ）を保護し、0B 空ファイルは許可する。
void check_protect_unrelated_json(const std::filesystem::path& root) {
  const auto dir = root / "json_guard";
  const auto pl_dir = dir / "pl";
  std::filesystem::create_directories(pl_dir);
  put(pl_dir / "a.pl", "test(a, true, true).\n");
  mosa::DiffStats stats;
  stats.files = 2;
  const std::string badge =
      R"json({"schemaVersion":1,"label":"ISO conformance","message":"100.0% (1/1)","color":"brightgreen"})json" "\n";
  for (const auto& [name, content] : {std::pair<std::string, std::string>{"config.json", "{\"apiKey\":\"secret\"}\n"},
                                      std::pair<std::string, std::string>{"conformance.json", badge},
                                      std::pair<std::string, std::string>{"spaces.json", "  \n"}}) {
    const auto path = dir / name;
    put(path, content);
    mosa_test::check(!mosa::write_agreement(path, "tests/pl", stats), name + ": unrelated json refused");
    mosa_test::check(read_text(path) == content, name + ": original content preserved");
    mosa_test::check(!exists_any(std::filesystem::path{path}.replace_extension(".md")), name + ": .md not created");
  }
  mosa::DiffArgs args;
  args.dir = mosa::utf8_from_path(pl_dir);
  args.report = mosa::utf8_from_path(dir / "config.json");
  args.work = mosa::utf8_from_path(dir / "work");
  args.cmake = mosa::utf8_from_path(dir / "no-such-cmake");
  args.ok = true;
  std::string err_out;
  mosa_test::check(run_diff_capturing(args, err_out) == 1, "config.json: run_diff refused");
  mosa_test::check(!err_out.empty(), "config.json: run_diff prints diagnostic");
  mosa_test::check(!exists_any(dir / "work"), "config.json: work not created");
  mosa_test::check(!exists_any(dir / "config.md"), "config.json: config.md not created");
  mosa_test::check(read_text(dir / "config.json") == "{\"apiKey\":\"secret\"}\n", "config.json: content kept");
  put(dir / "zero.json", "");
  mosa_test::check(mosa::write_agreement(dir / "zero.json", "tests/pl", stats), "0-byte json allowed");
  mosa_test::check(exists_any(dir / "zero.md"), "zero.md created");
  stats.files = 4;
  mosa_test::check(mosa::write_agreement(dir / "zero.json", "tests/pl", stats), "second update of zero.json allowed");
}

// BUG-15B。記号リンク（壊れたリンク・生存リンク・同一実体リンク）越しに既存ファイルへ書かない。
void check_protect_symlinks(const std::filesystem::path& root) {
  const auto dir = root / "sym_guard";
  const auto pl_dir = dir / "pl";
  std::filesystem::create_directories(pl_dir);
  put(pl_dir / "a.pl", "test(a, true, true).\n");
  std::error_code error;
  std::filesystem::create_symlink(dir / "missing_target.json", dir / "dangle.json", error);
  if (error) return;
  mosa::DiffStats stats;
  stats.files = 1;
  mosa_test::check(!mosa::write_agreement(dir / "dangle.json", "tests/pl", stats), "dangling json symlink refused");
  mosa_test::check(!exists_any(dir / "missing_target.json"), "dangling json target not created");
  put(dir / "precious.md", "# KEEP\n");
  std::filesystem::create_symlink(dir / "precious.md", dir / "sym_md.md", error);
  mosa_test::check(!error, "create symlink sym_md.md");
  mosa_test::check(!mosa::write_agreement(dir / "sym_md.json", "tests/pl", stats), "symlinked sibling .md refused");
  mosa_test::check(read_text(dir / "precious.md") == "# KEEP\n", "precious.md preserved");
  mosa_test::check(!exists_any(dir / "sym_md.json"), "sym_md.json not created");
  put(dir / "same.md", "# Interpreter / translated agreement\n");
  std::filesystem::create_symlink(dir / "same.md", dir / "same.json", error);
  mosa_test::check(!error, "create symlink same.json -> same.md");
  mosa_test::check(!mosa::write_agreement(dir / "same.json", "tests/pl", stats), "same_file symlink refused");
  mosa::DiffArgs args;
  args.dir = mosa::utf8_from_path(pl_dir);
  args.report = mosa::utf8_from_path(dir / "same.json");
  args.work = mosa::utf8_from_path(dir / "work");
  args.cmake = mosa::utf8_from_path(dir / "no-such-cmake");
  args.ok = true;
  std::string err_out;
  mosa_test::check(run_diff_capturing(args, err_out) == 1, "same.json -> same.md: run_diff refused");
  mosa_test::check(!exists_any(dir / "work"), "same.json: work not created");
}

}  // namespace

int main() {
  const std::filesystem::path root = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "agreement-json";
  std::error_code error;
  std::filesystem::remove_all(root, error);
  std::filesystem::create_directories(root, error);
  mosa_test::check(!error, "fixture dir");
  const auto json = root / "agreement.json";
  check_broken(json, "dash only", R"({"directories":{"x":{"files":-}}})");
  check_broken(json, "too many digits", R"({"directories":{"x":{"files":123456789012345678901}}})");
  check_broken(json, "negative", R"({"directories":{"x":{"files":-1}}})");
  check_label();
  check_control_label(root / "control.json");
  check_report_clash(root);
  check_protect_sibling_markdown(root);
  check_protect_unrelated_json(root);
  check_protect_symlinks(root);
  std::filesystem::remove_all(root, error);
  return mosa_test::failures();
}
