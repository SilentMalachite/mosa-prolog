// Muse のレビューの中。docs/agreement.json の既存の中身が壊れていても、write_agreement は落ちずに捨てて書き直す。
// 前は std::stoll が "-" や 20 桁の数で例外を投げ、負の数は std::size_t で巨大な件数になった。
// 一時ファイルは tests/tmp/agreement-json。

#include "harness.hpp"

#include "machine/diff.hpp"
#include "machine/report_text.hpp"
#include "mosa/diff.hpp"
#include "mosa/path_text.hpp"
#include "mosa/runtime.hpp"

#include <array>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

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

int run_diff_main_capturing(std::vector<std::string> args, std::string& err_out) {
  std::vector<char*> argv;
  argv.reserve(args.size());
  for (std::string& item : args) argv.push_back(item.data());
  std::ostringstream captured_out;
  std::ostringstream captured_err;
  std::streambuf* const saved_out = std::cout.rdbuf(captured_out.rdbuf());
  std::streambuf* const saved_err = std::cerr.rdbuf(captured_err.rdbuf());
  const int code = mosa::rt::diff_main(static_cast<int>(argv.size()), argv.data(), {}, {});
  std::cout.rdbuf(saved_out);
  std::cerr.rdbuf(saved_err);
  err_out = captured_err.str();
  return code;
}

// BUG-15B ハードニング。diff_main の事前拒否と書き込み時 I/O 失敗（該当パス・非誤診断）を検証する。
void check_diff_main_guard(const std::filesystem::path& root) {
  const auto dir = root / "diff_main_guard";
  const auto pl_dir = dir / "pl";
  std::filesystem::create_directories(pl_dir);
  put(pl_dir / "a.pl", "test(a, true, true).\n");
  put(dir / "README.md", "# KEEP README\n");
  put(dir / "config.json", "{\"secret\":1}\n");
  std::string err_out;
  mosa_test::check(run_diff_main_capturing({"mosa_diff", mosa::utf8_from_path(pl_dir), "--report",
                                            mosa::utf8_from_path(dir / "clash.md")},
                                           err_out) == 1,
                   "diff_main SameName refused");
  mosa_test::check(err_out.find("clash.md") != std::string::npos, "diff_main SameName names clash.md, got " + err_out);
  mosa_test::check(run_diff_main_capturing({"mosa_diff", mosa::utf8_from_path(pl_dir), "--report",
                                            mosa::utf8_from_path(dir / "README.json")},
                                           err_out) == 1,
                   "diff_main README.json refused");
  mosa_test::check(err_out.find("README.md") != std::string::npos, "diff_main names README.md, got " + err_out);
  mosa_test::check(read_text(dir / "README.md") == "# KEEP README\n", "diff_main keeps README.md");
  mosa_test::check(run_diff_main_capturing({"mosa_diff", mosa::utf8_from_path(pl_dir), "--report",
                                            mosa::utf8_from_path(dir / "config.json")},
                                           err_out) == 1,
                   "diff_main config.json refused");
  mosa_test::check(err_out.find("config.json") != std::string::npos, "diff_main names config.json, got " + err_out);
  mosa_test::check(read_text(dir / "config.json") == "{\"secret\":1}\n", "diff_main keeps config.json");
  // 全環境で無条件に踏める IoError 経路（存在しない親ディレクトリ・末尾スラッシュ付き既存ファイル）。
  mosa_test::check(run_diff_main_capturing({"mosa_diff", mosa::utf8_from_path(pl_dir), "--report",
                                            mosa::utf8_from_path(dir / "no_such_parent" / "out.json")},
                                           err_out) == 1,
                   "diff_main missing parent fails");
  mosa_test::check(err_out.find("out.json") != std::string::npos, "diff_main missing parent names out.json, got " + err_out);
  mosa_test::check(err_out.find("does not overwrite") == std::string::npos &&
                       err_out.find("上書きしません") == std::string::npos,
                   "diff_main missing parent must not misreport report_refused, got " + err_out);
  mosa_test::check(run_diff_main_capturing({"mosa_diff", mosa::utf8_from_path(pl_dir), "--report",
                                            mosa::utf8_from_path(dir / "config.json") + "/"},
                                           err_out) == 1,
                   "diff_main trailing slash refused");
  mosa_test::check(read_text(dir / "config.json") == "{\"secret\":1}\n", "diff_main trailing slash keeps config.json");
  // 生成ヘッダ付き読み取り専用 .md は事前検査を通るが書き込みで失敗する。report_refused ではなく .md の書込失敗を出す。
  const auto ro_md = dir / "readonly.md";
  put(ro_md, "# Interpreter / translated agreement\n");
  std::error_code ec;
  std::filesystem::permissions(ro_md, std::filesystem::perms::owner_read, std::filesystem::perm_options::replace, ec);
  if (!ec && !std::ofstream{ro_md, std::ios::binary | std::ios::app}) {
    mosa_test::check(run_diff_main_capturing({"mosa_diff", mosa::utf8_from_path(pl_dir), "--report",
                                              mosa::utf8_from_path(dir / "readonly.json")},
                                             err_out) == 1,
                     "diff_main readonly .md fails");
    mosa_test::check(err_out.find("readonly.md") != std::string::npos,
                     "diff_main readonly .md reports culprit .md, got " + err_out);
    mosa_test::check(err_out.find("does not overwrite") == std::string::npos &&
                         err_out.find("上書きしません") == std::string::npos,
                     "diff_main readonly .md must not misreport report_refused, got " + err_out);
  }
  std::filesystem::permissions(ro_md, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                               std::filesystem::perm_options::replace, ec);
}

// BUG-15 ハードニング。空プレフィックス指定時に can_overwrite_*_report が UB を起こさず拒否する。
void check_empty_prefixes(const std::filesystem::path& root) {
  const auto sample = root / "nonempty.txt";
  put(sample, "{\"a\":1}\n");
  const std::span<const std::string_view> none{};
  const std::array<std::string_view, 1> blank{""};
  mosa_test::check(!mosa::can_overwrite_json_report(sample, none), "empty prefixes json refused");
  mosa_test::check(!mosa::can_overwrite_json_report(sample, blank), "blank prefix json refused");
  mosa_test::check(!mosa::can_overwrite_markdown_report(sample, none), "empty prefixes md refused");
  mosa_test::check(!mosa::can_overwrite_markdown_report(sample, blank), "blank prefix md refused");
  const std::array<std::string_view, 1> valid{"{\"a\":"};
  const std::filesystem::path slash_path = mosa::path_from_utf8(mosa::utf8_from_path(sample) + "/");
  mosa_test::check(!mosa::can_overwrite_json_report(slash_path, valid), "trailing slash json refused");
  mosa_test::check(!mosa::can_overwrite_markdown_report(slash_path, valid), "trailing slash md refused");
  mosa_test::check(mosa::check_agreement_report(slash_path).kind == mosa::AgreementReportCheck::IoError,
                   "check_agreement_report rejects trailing slash as IoError");
}

// BUG-15B ハードニング。write_agreement_report が IoError と該当パスを返し、JSON 失敗時に既存 .md を保護する。
void check_write_agreement_status(const std::filesystem::path& root) {
  const auto dir = root / "status_guard";
  std::filesystem::create_directories(dir);
  mosa::DiffStats stats;
  stats.files = 1;
  const auto missing = dir / "no_such_parent" / "out.json";
  const auto missing_status = mosa::write_agreement_report(missing, "tests/pl", stats);
  mosa_test::check(missing_status.kind == mosa::AgreementReportCheck::IoError, "missing parent is IoError");
  mosa_test::check(missing_status.culprit == missing, "missing parent culprit is json");
  const auto pair_json = dir / "pair.json";
  const auto pair_md = dir / "pair.md";
  mosa_test::check(mosa::write_agreement_report(pair_json, "tests/pl", stats).kind == mosa::AgreementReportCheck::Ok,
                   "seed pair");
  const std::string original_md = read_text(pair_md);
  std::error_code ec;
  const auto rw = std::filesystem::perms::owner_read | std::filesystem::perms::owner_write;
  std::filesystem::permissions(pair_json, std::filesystem::perms::owner_read, std::filesystem::perm_options::replace, ec);
  if (!ec && !std::ofstream{pair_json, std::ios::binary | std::ios::app}) {
    stats.files = 9;
    const auto status = mosa::write_agreement_report(pair_json, "tests/pl", stats);
    mosa_test::check(status.kind == mosa::AgreementReportCheck::IoError, "readonly json is IoError");
    mosa_test::check(status.culprit == pair_json, "readonly json culprit is json");
    mosa_test::check(read_text(pair_md) == original_md, "existing .md untouched when json fails");
  }
  std::filesystem::permissions(pair_json, rw, std::filesystem::perm_options::replace, ec);
  std::filesystem::permissions(pair_md, std::filesystem::perms::owner_read, std::filesystem::perm_options::replace, ec);
  if (!ec && !std::ofstream{pair_md, std::ios::binary | std::ios::app}) {
    const auto status = mosa::write_agreement_report(pair_json, "tests/pl", stats);
    mosa_test::check(status.kind == mosa::AgreementReportCheck::IoError, "readonly md is IoError");
    mosa_test::check(status.culprit == pair_md, "readonly md culprit is md");
  }
  std::filesystem::permissions(pair_md, rw, std::filesystem::perm_options::replace, ec);
}

void dummy_native_proc(mosa::Machine::Impl& machine, mosa::rt::Regs& /*regs*/, std::uint64_t /*frame*/,
                       std::uint32_t /*state*/) {
  mosa::rt::fail(machine);
}

std::string& stored_root_unit_name() {
  static std::string name;
  return name;
}

std::string& stored_sub_unit_name() {
  static std::string name;
  return name;
}

mosa::rt::NativeUnit dummy_sub_unit(std::string_view source) {
  static constinit mosa::rt::UnitTag tag{};
  static constexpr std::array<mosa::rt::NativeEntry, 1> entries{
      mosa::rt::NativeEntry{"sub", "sub_p", 1, 0, &dummy_native_proc}};
  return mosa::rt::NativeUnit{stored_sub_unit_name(), source, &tag, entries, {}, {}};
}

mosa::rt::NativeUnit dummy_root_unit(std::string_view source) {
  static constinit mosa::rt::UnitTag tag{};
  return mosa::rt::NativeUnit{stored_root_unit_name(), source, &tag, {}, {}, {}};
}

int run_diff_with_entries(const std::filesystem::path& dir, std::span<const mosa::rt::DiffEntry> entries,
                          std::string& out_text) {
  std::vector<std::string> args{"mosa_diff", mosa::utf8_from_path(dir)};
  std::vector<char*> argv;
  for (std::string& arg : args) argv.push_back(arg.data());
  std::ostringstream captured;
  std::ostringstream out_captured;
  auto* old_err = std::cerr.rdbuf(captured.rdbuf());
  auto* old_out = std::cout.rdbuf(out_captured.rdbuf());
  const int code = mosa::rt::diff_main(static_cast<int>(argv.size()), argv.data(), {}, entries);
  std::cout.rdbuf(old_out);
  std::cerr.rdbuf(old_err);
  out_text = out_captured.str();
  return code;
}

// BUG-09D。未ロードのサブ単位をスキップしたとき、分母からサブ単位の述語数と翻訳数を正確に引く。
// ルートのみ 1/0（entry 合計 3/2、サブ 2/2 をスキップ）なら 0/1 として終了コード 0 になる。
void check_diff_main_unloaded_subunit(const std::filesystem::path& root) {
  const auto dir = root / "diff_main_unloaded";
  const auto sub_dir = dir / "fixtures";
  std::filesystem::create_directories(sub_dir);
  const std::string sub_src = ":- module(sub, [sub_p/1]).\n:- initialization(assertz(user:sub_ran)).\nsub_p(1).\n";
  const std::string root_src =
      ":- dynamic(flag/0).\n:- dynamic(sub_ran/0).\n:- assertz(flag).\n"
      ":- if(\\+ flag).\n:- use_module('fixtures/sub').\n:- endif.\n"
      "test(not_ran, \\+ sub_ran, true).\n";
  put(sub_dir / "sub.pl", sub_src);
  put(dir / "root.pl", root_src);
  const std::string root_key = mosa::utf8_from_path(dir / "root.pl");
  const std::string sub_key = mosa::utf8_from_path(sub_dir / "sub.pl");
  stored_root_unit_name() = root_key;
  stored_sub_unit_name() = sub_key;
  const mosa::DiffSource assembled = mosa::diff_source(dir / "root.pl");
  const std::array<std::string_view, 1> root_parts{assembled.source};
  const std::array<std::string_view, 1> sub_parts{sub_src};
  const std::array<mosa::rt::DiffFile, 2> files{
      mosa::rt::DiffFile{root_key, root_parts, &dummy_root_unit, 1, 0},
      mosa::rt::DiffFile{sub_key, sub_parts, &dummy_sub_unit, 2, 2}};
  const std::array<mosa::rt::DiffEntry, 1> entries{mosa::rt::DiffEntry{files, 3, 2}};
  std::string out_text;
  const int code = run_diff_with_entries(dir, entries, out_text);
  mosa_test::check(code == 0, "diff_main skips unloaded subunit without diff_not_attached: " + out_text);
  mosa_test::check(out_text.find("0/1") != std::string::npos,
                   "diff_main excludes unloaded subunit predicates from denominator: " + out_text);
}

// BUG-09D レビュー修正。oversized で translated=0 の未ロードサブ単位が entry.translated を過大減算しないことと、
// 実際にロードされたサブ単位の指紋不一致はスキップされず code=1 で検出されることを確かめる。
void check_diff_main_subunit_counts(const std::filesystem::path& root) {
  const auto over_dir = root / "diff_main_oversized";
  const auto over_sub = over_dir / "fixtures";
  std::filesystem::create_directories(over_sub);
  const std::string sub_src = ":- module(sub, [sub_p/1]).\nsub_p(1).\n";
  const std::string over_root =
      ":- dynamic(flag/0).\n:- assertz(flag).\n:- if(\\+ flag).\n:- use_module('fixtures/sub').\n:- endif.\n"
      "test(ok, true, true).\n";
  put(over_sub / "sub.pl", sub_src);
  put(over_dir / "root.pl", over_root);
  const std::string over_root_key = mosa::utf8_from_path(over_dir / "root.pl");
  const std::string over_sub_key = mosa::utf8_from_path(over_sub / "sub.pl");
  stored_root_unit_name() = over_root_key;
  stored_sub_unit_name() = over_sub_key;
  const mosa::DiffSource over_assembled = mosa::diff_source(over_dir / "root.pl");
  const std::array<std::string_view, 1> over_root_parts{over_assembled.source};
  const std::array<std::string_view, 1> sub_parts{sub_src};
  const std::array<mosa::rt::DiffFile, 2> over_files{
      mosa::rt::DiffFile{over_root_key, over_root_parts, &dummy_root_unit, 1, 1},
      mosa::rt::DiffFile{over_sub_key, sub_parts, &dummy_sub_unit, 1, 0}};
  const std::array<mosa::rt::DiffEntry, 1> over_entries{mosa::rt::DiffEntry{over_files, 2, 1}};
  std::string out_text;
  const int over_code = run_diff_with_entries(over_dir, over_entries, out_text);
  mosa_test::check(over_code == 1 && out_text.find("0/1") != std::string::npos,
                   "oversized unloaded subunit must not mask root diff_not_attached: " + out_text);

  const auto loaded_dir = root / "diff_main_loaded";
  const auto loaded_sub = loaded_dir / "fixtures";
  std::filesystem::create_directories(loaded_sub);
  const std::string loaded_root = ":- if(true).\n:- use_module('fixtures/sub').\n:- endif.\ntest(ok, true, true).\n";
  put(loaded_sub / "sub.pl", sub_src);
  put(loaded_dir / "root.pl", loaded_root);
  const std::string loaded_root_key = mosa::utf8_from_path(loaded_dir / "root.pl");
  const std::string loaded_sub_key = mosa::utf8_from_path(loaded_sub / "sub.pl");
  stored_root_unit_name() = loaded_root_key;
  stored_sub_unit_name() = loaded_sub_key;
  const mosa::DiffSource loaded_assembled = mosa::diff_source(loaded_dir / "root.pl");
  const std::array<std::string_view, 1> loaded_root_parts{loaded_assembled.source};
  const std::array<mosa::rt::DiffFile, 2> loaded_files{
      mosa::rt::DiffFile{loaded_root_key, loaded_root_parts, &dummy_root_unit, 0, 0},
      mosa::rt::DiffFile{loaded_sub_key, sub_parts, &dummy_sub_unit, 1, 1}};
  const std::array<mosa::rt::DiffEntry, 1> loaded_entries{mosa::rt::DiffEntry{loaded_files, 1, 1}};
  const int loaded_code = run_diff_with_entries(loaded_dir, loaded_entries, out_text);
  mosa_test::check(loaded_code == 1 && out_text.find("0/1") != std::string::npos,
                   "loaded subunit fingerprint mismatch must fail diff_main: " + out_text);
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
  check_diff_main_guard(root);
  check_diff_main_unloaded_subunit(root);
  check_diff_main_subunit_counts(root);
  check_empty_prefixes(root);
  check_write_agreement_status(root);
  std::filesystem::remove_all(root, error);
  return mosa_test::failures();
}
