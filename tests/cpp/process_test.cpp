// process.cpp の環境ブロック並べ替え（M-12）と、log / input が空のときの標準ハンドル継承契約を検証する。
#include "harness.hpp"
#include "mosa/command_line.hpp"
#include "mosa/console.hpp"
#include "mosa/exe_path.hpp"
#include "mosa/path_text.hpp"
#include "mosa/process.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

const std::filesystem::path kTmp = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "process_test";

std::string slurp(const std::filesystem::path& path) {
  std::ifstream in{path, std::ios::binary};
  return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

std::vector<std::u16string> split_env_block(std::u16string_view block) {
  std::vector<std::u16string> entries;
  mosa_test::check(block.size() >= 2 && block[block.size() - 1] == u'\0' && block[block.size() - 2] == u'\0',
                   "environment block ends with double NUL");
  std::size_t at = 0;
  while (at < block.size() && block[at] != u'\0') {
    const std::size_t end = block.find(u'\0', at);
    if (end == std::u16string_view::npos) break;
    entries.emplace_back(block.substr(at, end - at));
    at = end + 1;
  }
  return entries;
}

int run_child_mode(int argc, char** argv) {
  const auto args = mosa::command_line_utf8(argc, argv);
  if (args.size() < 2) return 1;
  const std::string_view mode{args[1]};
  if (mode == "--echo-stdin") {
    mosa::prepare_console();
    std::string data{std::istreambuf_iterator<char>{std::cin}, std::istreambuf_iterator<char>{}};
    std::cout.write(data.data(), static_cast<std::streamsize>(data.size()));
    std::cout.flush();
    return 0;
  }
  if (mode == "--relay-to-log" && args.size() == 3) {
    const std::array<std::string, 2> child_args{args[0], "--echo-stdin"};
    const auto code = mosa::run_process(child_args, mosa::path_from_utf8(args[2]));
    return code.value_or(1);
  }
  if (mode == "--relay-both") {
    const std::array<std::string, 2> child_args{args[0], "--echo-stdin"};
    const auto code = mosa::run_process(child_args, {});
    return code.value_or(1);
  }
  if (mode == "--check-env") {
    const auto match = [](std::string_view name, std::string_view expected) {
      const auto val = mosa::environment_path(name);
      return val && mosa::utf8_from_path(*val) == expected;
    };
    const bool ok = match("MOSA_AA_TEST", "aa") && match("MOSA_A_TEST", "a") && match("mosa_ab_test", "ab") &&
                    match("MOSA_ZZ_TEST", "zz");
    return ok ? 0 : 2;
  }
  return 1;
}

void check_windows_environment_block() {
  const std::vector<std::pair<std::string, std::string>> empty;
  const std::u16string empty_block = mosa::windows_environment_block(empty);
  mosa_test::check(empty_block.size() == 2 && empty_block[0] == u'\0' && empty_block[1] == u'\0',
                   "empty environment block is double NUL");
  mosa_test::check(split_env_block(empty_block).empty(), "empty environment block parses to zero entries");
  const std::vector<std::pair<std::string, std::string>> invalid_only{
      {"", "empty_name"},
      {"=", "bare_equals"},
      {"BAD=NAME", "extra_equals"},
      {std::string{"NUL\0NAME", 8}, "nul_in_name"},
      {"NUL_VAL", std::string{"a\0b", 3}},
  };
  const std::u16string skipped_block = mosa::windows_environment_block(invalid_only);
  mosa_test::check(skipped_block.size() == 2 && skipped_block[0] == u'\0' && skipped_block[1] == u'\0',
                   "invalid-only environment entries produce double NUL empty block");
  // 大文字化コード単位順: "=C:" < "FOO" < "FOO-1" < "FOOa" < "FOO_BAR" < "Z" < "Ä" < "ö" < "𠀋"
  const std::vector<std::pair<std::string, std::string>> env{
      {"", "ignored"}, {"𠀋", "sur"}, {"FOO_BAR", "u"}, {"ö", "o2"}, {"FOO-1", "dash"},
      {"FOOa", "a"},   {"Z", "z"},     {"FOO", "base"}, {"Ä", "a2"}, {"=C:", "C:\\work"},
  };
  const auto got = split_env_block(mosa::windows_environment_block(env));
  const std::vector<std::u16string> expected{
      u"=C:=C:\\work", u"FOO=base", u"FOO-1=dash", u"FOOa=a", u"FOO_BAR=u",
      u"Z=z",          u"Ä=a2",     u"ö=o2",       u"𠀋=sur",
  };
  mosa_test::check(got == expected, "windows_environment_block sorts by case-insensitive Unicode name");
  const std::vector<std::pair<std::string, std::string>> dup_env{
      {"Path", "C:\\a"}, {"Ä", "1"}, {"PATH", "C:\\b"}, {"ä", "2"}, {"FOO", "x"},
  };
  const auto deduped = split_env_block(mosa::windows_environment_block(dup_env));
  const std::vector<std::u16string> expected_dedup{u"FOO=x", u"Path=C:\\b", u"Ä=2"};
  mosa_test::check(deduped == expected_dedup,
                   "windows_environment_block deduplicates case-insensitive names keeping last value");
}

void check_merge_environment() {
  using Env = std::vector<std::pair<std::string, std::string>>;
  const Env parent{{"Ä", "old"}, {"Ö", "drop"}, {"KEEP", "k"}};
  const Env set{{"ä", "new"}, {"Ü", "first"}, {"ü", "second"}};
  const std::vector<std::string> unset{"ö"};
  const Env folded = mosa::merge_environment(parent, set, unset, true);
  const Env expected_folded{{"Ä", "new"}, {"KEEP", "k"}, {"Ü", "second"}};
  mosa_test::check(folded == expected_folded,
                   "merge_environment folds Unicode case consistently for replace, unset, and dedup");
  const Env exact = mosa::merge_environment(parent, set, unset, false);
  const Env expected_exact{{"Ä", "old"}, {"Ö", "drop"}, {"KEEP", "k"}, {"ä", "new"}, {"Ü", "first"}, {"ü", "second"}};
  mosa_test::check(exact == expected_exact, "merge_environment preserves Unicode case distinctions when fold_case=false");
  // 不正 UTF-8 バイト列や実際の U+FFFD を含む別変数名同士が U+FFFD 経由で衝突しないこと。
  const Env invalid_parent{{"FOO_\x80", "raw80"}, {"FOO_\xEF\xBF\xBD", "fffd"}};
  const Env invalid_set{{"FOO_\x81", "raw81"}, {"foo_\x80", "updated80"}};
  const std::vector<std::string> invalid_unset{"FOO_\x82"};
  const Env invalid_merged = mosa::merge_environment(invalid_parent, invalid_set, invalid_unset, true);
  const Env expected_invalid{{"FOO_\x80", "updated80"}, {"FOO_\xEF\xBF\xBD", "fffd"}, {"FOO_\x81", "raw81"}};
  mosa_test::check(invalid_merged == expected_invalid,
                   "merge_environment does not collide distinct invalid UTF-8 bytes or U+FFFD");
}

void check_run_process_inheritance(const std::string& self) {
  std::error_code ec;
  std::filesystem::remove_all(kTmp, ec);
  std::filesystem::create_directories(kTmp);
  const std::filesystem::path input = kTmp / "in.txt";
  const std::filesystem::path log_only = kTmp / "log_only.txt";
  const std::filesystem::path both = kTmp / "both.txt";
  const std::string payload = "inherit-stdin-payload\n";
  {
    std::ofstream out{input, std::ios::binary};
    out << payload;
  }
  // 1) 中間子が (log, 空 input) で孫を起こしても、親の stdin が孫まで継がれる。
  const std::array<std::string, 3> relay_log{self, "--relay-to-log", mosa::utf8_from_path(log_only)};
  const auto code1 = mosa::run_process(relay_log, {}, {}, input);
  mosa_test::check(code1 && *code1 == 0 && slurp(log_only) == payload,
                   "run_process inherits parent stdin when input is empty and log is set");
  // 2) 中間子が (空 log, 空 input) で孫を起こしても、親の stdin と stdout が孫まで継がれる。
  const std::array<std::string, 2> relay_both{self, "--relay-both"};
  const auto code2 = mosa::run_process(relay_both, both, {}, input);
  mosa_test::check(code2 && *code2 == 0 && slurp(both) == payload,
                   "run_process inherits parent stdin and stdout when both log and input are empty");
}

void check_run_process_env(const std::string& self) {
  const std::array<std::pair<std::string, std::string>, 4> add{{
      {"MOSA_ZZ_TEST", "zz"},
      {"MOSA_AA_TEST", "aa"},
      {"MOSA_A_TEST", "a"},
      {"mosa_ab_test", "ab"},
  }};
  const auto env = mosa::environment_with(add, {});
  const std::array<std::string, 2> args{self, "--check-env"};
  const auto code = mosa::run_process(args, {}, env);
  mosa_test::check(code && *code == 0, "run_process passes sorted Unicode environment block");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 2) return run_child_mode(argc, argv);
  const auto self = mosa::executable_path();
  mosa_test::check(self.has_value(), "executable_path available for process_test");
  check_windows_environment_block();
  check_merge_environment();
  if (self) {
    const std::string self_utf8 = mosa::utf8_from_path(*self);
    check_run_process_inheritance(self_utf8);
    check_run_process_env(self_utf8);
  }
  return mosa_test::failures();
}
