#pragma once

// std::abort() を意図的に踏む単体テストの共通補助。
// 子プロセス側で prepare_abort_probe() と到達印（ENTER）を出し、親側で「abort 終了コード」「ログが ENTER 1 行のみ」
// であることを完全一致ホワイトリストで検証する。

#include "harness.hpp"
#include "mosa/exe_path.hpp"
#include "mosa/path_text.hpp"
#include "mosa/process.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace mosa_test {

inline constexpr std::string_view kAbortEnterMarker = "MOSA_ABORT_ENTER";
inline constexpr std::string_view kAbortReturnedMarker = "MOSA_ABORT_RETURNED";
inline constexpr std::string_view kAbortThrewMarker = "MOSA_ABORT_THREW";

// 子プロセスで引数構築などの前準備を終えた直後、対象関数を呼ぶ直前に呼ぶ。
inline void enter_abort_probe() {
  mosa::prepare_abort_probe();
  std::cerr << kAbortEnterMarker << '\n';
  std::cerr.flush();
}

// 対象関数からの例外送出が std::terminate() 経由で std::abort() に化ける（特に Windows MSVC の無言 terminate）のを
// 防ぐため、try/catch で包んで例外と正常復帰を明確な非 abort 終了コードで区別する。
template <typename Fn>
inline int invoke_abort_target(Fn&& fn) {
  enter_abort_probe();
  try {
    fn();
  } catch (...) {
    std::cerr << kAbortThrewMarker << '\n';
    std::cerr.flush();
    return 4;
  }
  std::cerr << kAbortReturnedMarker << '\n';
  std::cerr.flush();
  return 0;
}

// 実行単位の一意な作業ディレクトリを tests/tmp 配下に作り、終了時に片付けて複数ビルド木の並行実行競合を防ぐ。
class ProbeDir {
 public:
  explicit ProbeDir(const std::filesystem::path& base) {
    static std::atomic<std::uint32_t> counter{0};
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string leaf = "run-" + std::to_string(ticks) + "-" + std::to_string(std::random_device{}()) + "-" +
                             std::to_string(counter++);
    path_ = base / leaf;
    std::filesystem::create_directories(path_, error_);
  }
  ProbeDir(const ProbeDir&) = delete;
  ProbeDir& operator=(const ProbeDir&) = delete;
  ~ProbeDir() {
    if (error_ || path_.empty()) return;
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }
  [[nodiscard]] bool ok() const { return !error_; }
  [[nodiscard]] const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
  std::error_code error_;
};

// 意図した std::abort() は prepare_abort_probe() の下で追加出力を出さない。ENTER 1 行との完全一致ホワイトリストで
// assert 失敗・std::terminate()・ASan/UBSan・libc ヒープ破損等の余分な診断をすべて確実に拒む。
inline bool is_clean_abort(const std::optional<int>& status, std::string_view log) {
  if (!status || !mosa::exited_by_abort(*status)) return false;
  if (!log.starts_with(kAbortEnterMarker)) return false;
  const std::string_view tail = log.substr(kAbortEnterMarker.size());
  return tail == "\n" || tail == "\r\n";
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
  std::string out;
  if (opened) {
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    opened = !in.bad();
  }
  return {status, out};
}

inline void check_abort_modes(std::string_view suite_name, const std::filesystem::path& dir,
                              std::span<const std::string_view> modes) {
  const auto self = mosa::executable_path();
  check(self.has_value(), std::string{suite_name} + ": executable_path is available");
  if (!self) return;
  ProbeDir run_dir(dir);
  check(run_dir.ok(), std::string{suite_name} + ": create_directories succeeded");
  if (!run_dir.ok()) return;
  for (const std::string_view mode : modes) {
    const std::string stem = mode.starts_with("--") ? std::string{mode.substr(2)} : std::string{mode};
    const std::filesystem::path log = run_dir.path() / (stem + ".log");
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
