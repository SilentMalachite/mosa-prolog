// AtomTable::intern_char と共通 UTF-8 符号化（append_utf8_code）の境界値と非スカラ値防御の単体テスト。
// 大域 operator new を置き換える atom_alloc_test とは分離し、標準のファイル I/O や子プロセス起動と干渉させない。

#include "abort_probe.hpp"
#include "core/utf8.hpp"
#include "harness.hpp"
#include "mosa/atom.hpp"
#include "mosa/exe_path.hpp"
#include "mosa/path_text.hpp"
#include "mosa/process.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace {

struct ScalarCase {
  char32_t code;
  std::string_view expected;
  bool is_ascii;
};

constexpr std::array<ScalarCase, 10> kScalarCases{{
    {U'\0', std::string_view{"\0", 1}, true},
    {0x007FU, "\x7F", true},
    {0x0080U, "\xC2\x80", false},
    {0x07FFU, "\xDF\xBF", false},
    {0x0800U, "\xE0\xA0\x80", false},
    {0xD7FFU, "\xED\x9F\xBF", false},
    {0xE000U, "\xEE\x80\x80", false},
    {0xFFFFU, "\xEF\xBF\xBF", false},
    {0x10000U, "\xF0\x90\x80\x80", false},
    {0x10FFFFU, "\xF4\x8F\xBF\xBF", false},
}};

void check_scalar_boundaries() {
  mosa::AtomTable table;
  for (const ScalarCase& item : kScalarCases) {
    const std::uint32_t id = table.intern_char(item.code);
    mosa_test::check(table.valid(id) && table.name(id) == item.expected && table.ascii(id) == item.is_ascii &&
                         table.intern_char(item.code) == id,
                     "intern_char encodes valid scalar boundary");
    std::string encoded;
    mosa::append_utf8_code(encoded, item.code);
    mosa_test::check(encoded == item.expected, "append_utf8_code encodes valid scalar boundary");
  }
}

std::optional<char32_t> bad_scalar_for(std::string_view suffix) {
  if (suffix == "d800") return 0xD800U;
  if (suffix == "dfff") return 0xDFFFU;
  if (suffix == "110000") return 0x110000U;
  if (suffix == "200000") return 0x200000U;
  if (suffix == "max") return 0xFFFFFFFFU;
  return std::nullopt;
}

int run_probe(std::string_view mode) {
  if (mode == "--probe-exit-1") {
    mosa_test::enter_abort_probe();
    return 1;
  }
  if (mode == "--probe-abort-before-enter") {
    mosa::prepare_abort_probe();
    std::abort();
  }
  if (mode.starts_with("--abort-char-")) {
    const auto code = bad_scalar_for(mode.substr(13));
    if (!code) return 2;
    mosa::AtomTable table;
    mosa_test::enter_abort_probe();
    const std::uint32_t id = table.intern_char(*code);
    std::cerr << mosa_test::kAbortReturnedMarker << ':' << id << '\n';
    return 0;
  }
  if (mode.starts_with("--abort-utf8-")) {
    const auto code = bad_scalar_for(mode.substr(13));
    if (!code) return 2;
    std::string text;
    mosa_test::enter_abort_probe();
    mosa::append_utf8_code(text, *code);
    std::cerr << mosa_test::kAbortReturnedMarker << ':' << text.size() << '\n';
    return 0;
  }
  return 2;
}

// is_clean_abort が誤判定（通常終了・別シグナル・ASan 出力・未到達 abort）を確実に拒むことを確かめる。
void check_abort_probe_contract(const std::filesystem::path& dir) {
  const auto self = mosa::executable_path();
  mosa_test::check(self.has_value(), "abort_probe_contract: executable_path is available");
  if (!self) return;
  std::error_code dir_ec;
  std::filesystem::create_directories(dir, dir_ec);
  mosa_test::check(!dir_ec, "abort_probe_contract: create_directories succeeded");
  if (dir_ec) return;
  bool opened = false;
  const auto [exit1_status, exit1_log] = mosa_test::run_probe_once(*self, dir / "probe-exit-1.log", "--probe-exit-1", opened);
  mosa_test::check(opened && exit1_status == 1 && !mosa_test::is_clean_abort(exit1_status, exit1_log),
                   "abort_probe rejects normal exit(1)");
  const auto [early_status, early_log] =
      mosa_test::run_probe_once(*self, dir / "probe-abort-before-enter.log", "--probe-abort-before-enter", opened);
  mosa_test::check(opened && early_status.has_value() && mosa::exited_by_abort(*early_status) &&
                       !mosa_test::is_clean_abort(early_status, early_log),
                   "abort_probe rejects abort before ENTER marker");
  const std::string enter_lf = std::string{mosa_test::kAbortEnterMarker} + "\n";
  const std::string enter_crlf = std::string{mosa_test::kAbortEnterMarker} + "\r\n";
  mosa_test::check(mosa_test::is_clean_abort(early_status, enter_lf), "abort_probe accepts clean LF ENTER");
  mosa_test::check(mosa_test::is_clean_abort(early_status, enter_crlf), "abort_probe accepts clean CRLF ENTER");
  mosa_test::check(!mosa_test::is_clean_abort(early_status, enter_lf + "==1==ERROR: AddressSanitizer: heap-use-after-free\n"),
                   "abort_probe rejects AddressSanitizer heap-use-after-free");
  mosa_test::check(!mosa_test::is_clean_abort(early_status, enter_lf + "==1==ERROR: AddressSanitizer: BUS on unknown address\n"),
                   "abort_probe rejects AddressSanitizer BUS");
  mosa_test::check(!mosa_test::is_clean_abort(early_status, enter_lf + "runtime error: applying non-zero offset\n"),
                   "abort_probe rejects UBSan runtime error");
  mosa_test::check(!mosa_test::is_clean_abort(early_status, enter_lf + std::string{mosa_test::kAbortReturnedMarker} + ":1\n"),
                   "abort_probe rejects RETURNED marker");
  constexpr std::array<int, 12> kRejectedCodes{{
      0, 1, 2, 132, 133, 136, 137, 138, 139, static_cast<int>(0xC0000005U), static_cast<int>(0xC0000094U),
      static_cast<int>(0xC0000409U),
  }};
  for (const int code : kRejectedCodes) {
    mosa_test::check(!mosa_test::is_clean_abort(code, enter_lf), "abort_probe rejects non-abort status " + std::to_string(code));
  }
  mosa_test::check(!mosa_test::is_clean_abort(std::nullopt, enter_lf), "abort_probe rejects nullopt status");
}

void check_bad_scalar_aborts(const std::filesystem::path& dir) {
  constexpr std::array<std::string_view, 9> kModes{{
      "--abort-char-d800",
      "--abort-char-dfff",
      "--abort-char-110000",
      "--abort-char-200000",
      "--abort-char-max",
      "--abort-utf8-d800",
      "--abort-utf8-dfff",
      "--abort-utf8-110000",
      "--abort-utf8-max",
  }};
  mosa_test::check_abort_modes("atom", dir, kModes);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 2) return run_probe(argv[1]);
  const std::filesystem::path dir = mosa::path_from_utf8(MOSA_SOURCE_DIR) / "tests" / "tmp" / "atom_abort";
  check_scalar_boundaries();
  check_abort_probe_contract(dir);
  check_bad_scalar_aborts(dir);
  return mosa_test::failures();
}
