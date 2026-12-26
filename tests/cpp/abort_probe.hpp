#pragma once

// std::abort() を意図的に踏む単体テストの共通補助。
// 子プロセス側で prepare_abort_probe() と到達印（ENTER）を出し、親側で「abort 終了コード」「ENTER 到達済み」
// 「RETURNED 不在」「Sanitizer 診断不在」をすべて確認する。

#include "harness.hpp"
#include "mosa/exe_path.hpp"
#include "mosa/path_text.hpp"
#include "mosa/process.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace mosa_test {

inline constexpr std::string_view kAbortEnterMarker = "MOSA_ABORT_ENTER";
inline constexpr std::string_view kAbortReturnedMarker = "MOSA_ABORT_RETURNED";

// 子プロセスで引数構築などの前準備を終えた直後、対象関数を呼ぶ直前に呼ぶ。
inline void enter_abort_probe() {
  mosa::prepare_abort_probe();
  std::cerr << kAbortEnterMarker << '\n';
  std::cerr.flush();
}

// ログと終了コードから「対象関数への到達後にクリーンに std::abort() した」ことだけを真とする。
inline bool is_clean_abort(const std::optional<int>& status, std::string_view log) {
  if (!status || !mosa::exited_by_abort(*status)) return false;
  if (log.find(kAbortEnterMarker) == std::string_view::npos) return false;
  return log.find(kAbortReturnedMarker) == std::string_view::npos &&
         log.find("Sanitizer") == std::string_view::npos &&
         log.find("runtime error:") == std::string_view::npos &&
         log.find("ERROR:") == std::string_view::npos &&
         log.find("SEGV") == std::string_view::npos &&
         log.find("FPE") == std::string_view::npos &&
         log.find("buffer-overflow") == std::string_view::npos;
}

inline std::pair<std::optional<int>, std::string> run_probe_once(const std::filesystem::path& exe,
                                                                 const std::filesystem::path& log,
                                                                 std::string_view mode, bool& opened) {
  std::error_code rm_ec;
  std::filesystem::remove(log, rm_ec);
  const std::array<std::string, 2> args{mosa::utf8_from_path(exe), std::string{mode}};
  const std::optional<int> status = mosa::run_process(args, log);
  std::ifstream in(log, std::ios::binary);
  opened = in.is_open();
  const std::string out = opened ? std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>())
                                 : std::string{};
  return {status, out};
}

inline void check_abort_modes(std::string_view suite_name, const std::filesystem::path& dir,
                              std::span<const std::string_view> modes) {
  const auto self = mosa::executable_path();
  check(self.has_value(), std::string{suite_name} + ": executable_path is available");
  if (!self) return;
  std::error_code dir_ec;
  std::filesystem::create_directories(dir, dir_ec);
  check(!dir_ec, std::string{suite_name} + ": create_directories succeeded");
  if (dir_ec) return;
  for (const std::string_view mode : modes) {
    const std::string stem = mode.starts_with("--") ? std::string{mode.substr(2)} : std::string{mode};
    const std::filesystem::path log = dir / (stem + ".log");
    bool opened = false;
    const auto [status, out] = run_probe_once(*self, log, mode, opened);
    const bool ok = opened && is_clean_abort(status, out);
    check(ok, std::string{suite_name} + " clean abort: " + std::string{mode});
    if (!ok) {
      std::cerr << "  opened=" << opened << " status=" << (status ? std::to_string(*status) : std::string{"nullopt"})
                << " log=[" << out << "]\n";
    }
  }
}

}  // namespace mosa_test
