// mosatest --bench --report（計画 Task 13）。引数の --report と、docs/bench.json の形の書き足し。同じ file の行だけを
// 置き換え、ほかの行は残し、file の順に並べる。CI（ci.yml の Benchmarks）は 1 行 1 プログラムの形を sed で読む。
// 一時ファイルは tests/tmp の下だけに作る。

#include "bench_report.hpp"
#include "harness.hpp"
#include "mosa/bench.hpp"
#include "mosa/path_text.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

namespace {

std::string read_all(const std::filesystem::path& file) {
  std::ifstream in{file, std::ios::binary};
  return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

void check_args() {
  const auto args = std::to_array<std::string_view>({"bench/tak.pl", "--count", "100", "--report", "out.json"});
  const mosa::BenchArgs parsed = mosa::parse_bench_args(args);
  mosa_test::check(parsed.ok, "report accepted");
  mosa_test::check(parsed.count == 100, "count kept with report");
  mosa_test::check(parsed.report == "out.json", "report path");
  const auto plain = std::to_array<std::string_view>({"bench/tak.pl"});
  mosa_test::check(mosa::parse_bench_args(plain).report.empty(), "no report by default");
  const auto missing = std::to_array<std::string_view>({"bench/tak.pl", "--report"});
  mosa_test::check(!mosa::parse_bench_args(missing).ok, "report needs a value");
}

void check_upsert(const std::filesystem::path& json) {
  std::error_code error;
  std::filesystem::remove(json, error);
  mosa_test::check(mosa::write_bench_report(json, {"bench/tak.pl", 100, 2503, 327, "7.6"}), "first write");
  mosa_test::check(mosa::write_bench_report(json, {"bench/nrev.pl", 20000, 3147, 149, "21.1"}), "second write");
  mosa_test::check(mosa::write_bench_report(json, {"bench/nrev.pl", 20000, 3000, 150, "20.0"}), "replace");
  const std::string text = read_all(json);
  const std::string nrev =
      "  {\"file\":\"bench/nrev.pl\",\"count\":20000,\"interpreter_ms\":3000,\"translated_ms\":150,\"ratio\":20.0},\n";
  const std::string tak =
      "  {\"file\":\"bench/tak.pl\",\"count\":100,\"interpreter_ms\":2503,\"translated_ms\":327,\"ratio\":7.6}\n";
  mosa_test::check(text.find(nrev + tak + " ]\n}\n") != std::string::npos, "sorted, replaced, last without comma");
  mosa_test::check(text.find("3147") == std::string::npos, "old nrev line gone");
  mosa_test::check(text.starts_with("{\"generated\":"), "generated note first");
}

void check_quote(const std::filesystem::path& json) {
  std::error_code error;
  std::filesystem::remove(json, error);
  mosa_test::check(mosa::write_bench_report(json, {"bench\\a\"b.pl", 1, 2, 3, "0.7"}), "quoted write");
  mosa_test::check(mosa::write_bench_report(json, {"bench\\a\"b.pl", 1, 5, 3, "1.7"}), "quoted replace");
  const std::string text = read_all(json);
  mosa_test::check(text.find("{\"file\":\"bench\\\\a\\\"b.pl\",\"count\":1,\"interpreter_ms\":5,") != std::string::npos,
                   "backslash and quote escaped");
  mosa_test::check(text.find("\"interpreter_ms\":2,") == std::string::npos, "escaped key replaced");
}

}  // namespace

// レビュー L-39。制御文字は \t、\n、\u0001 のように逃がし、1 行 1 プログラムの形を保つ。前は " と \ だけを逃がし、
// タブや改行がそのまま入って JSON として読めなかった。
void check_control(const std::filesystem::path& json) {
  std::error_code error;
  std::filesystem::remove(json, error);
  mosa_test::check(mosa::write_bench_report(json, {"bench/a\tb\nc\x01.pl", 1, 2, 3, "0.7"}), "control write");
  mosa_test::check(mosa::write_bench_report(json, {"bench/a\tb\nc\x01.pl", 1, 5, 3, "1.7"}), "control replace");
  const std::string text = read_all(json);
  mosa_test::check(text.find("{\"file\":\"bench/a\\tb\\nc\\u0001.pl\",\"count\":1,\"interpreter_ms\":5,") !=
                       std::string::npos,
                   "tab, newline and U+0001 escaped, got " + text);
  mosa_test::check(text.find('\t') == std::string::npos && text.find('\x01') == std::string::npos, "no raw control");
  mosa_test::check(text.find("\"interpreter_ms\":2,") == std::string::npos, "escaped control key replaced");
}

// BUG-15C。既存の任意 JSON や空白のみのファイル・記号リンクを上書きせず保護し、0B 空ファイルは許可する。
void check_protect_existing(const std::filesystem::path& dir) {
  const auto write_raw = [](const std::filesystem::path& path, std::string_view text) {
    std::ofstream out{path, std::ios::binary | std::ios::trunc};
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
  };
  const std::string tsconfig = "{\"compilerOptions\":{\"strict\":true}}\n";
  const std::string foreign = "{\"other\":[\n  {\"file\":\"bench/tak.pl\",\"count\":1}\n]}\n";
  for (const auto& [name, content] : {std::pair<std::string, std::string>{"tsconfig.json", tsconfig},
                                      std::pair<std::string, std::string>{"foreign.json", foreign},
                                      std::pair<std::string, std::string>{"spaces.json", " \n"}}) {
    const auto path = dir / name;
    write_raw(path, content);
    mosa_test::check(!mosa::write_bench_report(path, {"bench/tak.pl", 1, 10, 2, "5.0"}), name + ": refused");
    mosa_test::check(read_all(path) == content, name + ": preserved");
  }
  const auto empty = dir / "empty.json";
  write_raw(empty, "");
  mosa_test::check(mosa::write_bench_report(empty, {"bench/tak.pl", 1, 10, 2, "5.0"}), "0-byte json allowed");
  mosa_test::check(mosa::write_bench_report(empty, {"bench/tak.pl", 1, 12, 2, "6.0"}), "second write allowed");
  std::error_code error;
  const auto dangle = dir / "dangle.json";
  const auto missing = dir / "missing_target.json";
  std::filesystem::remove(dangle, error);
  std::filesystem::remove(missing, error);
  std::filesystem::create_symlink(missing, dangle, error);
  if (error) return;
  mosa_test::check(!mosa::write_bench_report(dangle, {"bench/tak.pl", 1, 10, 2, "5.0"}), "dangling symlink refused");
  mosa_test::check(!std::filesystem::exists(missing, error), "dangling target not created");
  const auto live_target = dir / "live_target.json";
  const auto live_link = dir / "live_link.json";
  std::filesystem::remove(live_link, error);
  write_raw(live_target, tsconfig);
  std::filesystem::create_symlink(live_target, live_link, error);
  mosa_test::check(!error, "create live symlink");
  mosa_test::check(!mosa::write_bench_report(live_link, {"bench/tak.pl", 1, 10, 2, "5.0"}), "live symlink refused");
  mosa_test::check(read_all(live_target) == tsconfig, "live symlink target preserved");
}

// BUG-15C ハードニング。記号リンク非対応環境でも実行できるよう独立関数で Refused / IoError / Ok を検証する。
void check_write_status(const std::filesystem::path& dir) {
  std::error_code error;
  mosa_test::check(
      mosa::write_bench_report_checked(dir / "tsconfig.json", {"bench/tak.pl", 1, 10, 2, "5.0"}) ==
          mosa::BenchReportStatus::Refused,
      "tsconfig returns Refused");
  mosa_test::check(
      mosa::write_bench_report_checked(dir / "no_such_parent" / "bench.json", {"bench/tak.pl", 1, 10, 2, "5.0"}) ==
          mosa::BenchReportStatus::IoError,
      "missing parent returns IoError");
  const auto ok_path = dir / "checked_ok.json";
  std::filesystem::remove(ok_path, error);
  mosa_test::check(
      mosa::write_bench_report_checked(ok_path, {"bench/tak.pl", 1, 10, 2, "5.0"}) == mosa::BenchReportStatus::Ok,
      "fresh path returns Ok");
  const auto slash_path = mosa::path_from_utf8(mosa::utf8_from_path(dir / "tsconfig.json") + "/");
  mosa_test::check(mosa::check_bench_report(slash_path) == mosa::BenchReportStatus::IoError,
                   "trailing slash check_bench_report returns IoError");
  mosa_test::check(
      mosa::write_bench_report_checked(slash_path, {"bench/tak.pl", 1, 10, 2, "5.0"}) == mosa::BenchReportStatus::IoError,
      "trailing slash write_bench_report_checked returns IoError");
}

int main() {
  const std::filesystem::path dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "bench_report_test";
  std::error_code error;
  std::filesystem::remove_all(dir, error);
  std::filesystem::create_directories(dir, error);
  mosa_test::check(!error, "create tests/tmp/bench_report_test");
  check_args();
  check_upsert(dir / "bench.json");
  check_quote(dir / "quoted.json");
  check_control(dir / "control.json");
  check_protect_existing(dir);
  check_write_status(dir);
  std::filesystem::remove_all(dir, error);
  return mosa_test::failures();
}
