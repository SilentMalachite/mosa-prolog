#pragma once

// file_identity.cpp と file_identity_win.cpp（および単体テスト）が共有する内部宣言。
// OS ごとの分岐は src/platform/ だけに置く。
#include "mosa/file_identity.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace mosa::file_identity_detail {

struct ProbeResult {
  IdentityProbeStatus status = IdentityProbeStatus::Error;
  FileIdentity identity{};
};

std::optional<ProbeResult> run_probe_hook() noexcept;
void close_raw(std::uintptr_t raw, bool& open) noexcept;

template <class CharT>
constexpr bool is_win_sep(CharT ch) noexcept {
  return ch == static_cast<CharT>('\\') || ch == static_cast<CharT>('/');
}

template <class CharT>
constexpr bool iequal_ascii_lower(std::basic_string_view<CharT> text, std::string_view lower_literal) noexcept {
  if (text.size() != lower_literal.size()) return false;
  for (std::size_t index = 0; index < text.size(); ++index) {
    CharT ch = text[index];
    if (ch >= static_cast<CharT>('A') && ch <= static_cast<CharT>('Z')) {
      ch = static_cast<CharT>(ch + (static_cast<CharT>('a') - static_cast<CharT>('A')));
    }
    if (ch != static_cast<CharT>(lower_literal[index])) return false;
  }
  return true;
}

template <class CharT>
constexpr bool next_win_segment(std::basic_string_view<CharT> path, std::size_t& pos,
                                std::basic_string_view<CharT>& segment) noexcept {
  if (pos >= path.size()) return false;
  const std::size_t start = pos;
  while (pos < path.size() && !is_win_sep(path[pos])) ++pos;
  if (pos == start || pos >= path.size()) return false;
  segment = path.substr(start, pos - start);
  ++pos;
  return true;
}

// \\.\pipe\...、\\?\pipe\...、\\server\pipe\...、\\?\UNC\server\pipe\...、\\.\UNC\server\pipe\... を判定する。
// Windows 実機以外の単体テストでも検証できるよう OS 非依存ヘルパーとしてここに置く。
template <class CharT>
constexpr bool is_win_pipe_path_impl(std::basic_string_view<CharT> path) noexcept {
  if (path.size() < 9 || !is_win_sep(path[0]) || !is_win_sep(path[1])) return false;
  std::size_t pos = 2;
  std::basic_string_view<CharT> host;
  std::basic_string_view<CharT> share;
  if (!next_win_segment(path, pos, host) || !next_win_segment(path, pos, share)) return false;
  if (iequal_ascii_lower(share, "pipe")) return true;
  if (host.size() == 1 && (host[0] == static_cast<CharT>('.') || host[0] == static_cast<CharT>('?')) &&
      iequal_ascii_lower(share, "unc")) {
    std::basic_string_view<CharT> server;
    std::basic_string_view<CharT> unc_share;
    return next_win_segment(path, pos, server) && next_win_segment(path, pos, unc_share) &&
           iequal_ascii_lower(unc_share, "pipe");
  }
  return false;
}

inline constexpr bool is_win_pipe_path(std::string_view path) noexcept { return is_win_pipe_path_impl(path); }
inline constexpr bool is_win_pipe_path(std::wstring_view path) noexcept { return is_win_pipe_path_impl(path); }

}  // namespace mosa::file_identity_detail
