#pragma once

// file_identity.cpp と file_identity_win.cpp（および単体テスト）が共有する内部宣言。
// OS ごとの分岐は src/platform/ だけに置く。
#include "mosa/file_identity.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace mosa::file_identity_detail {

struct ProbeResult {
  IdentityProbeStatus status = IdentityProbeStatus::Error;
  FileIdentity identity{};
};

std::optional<ProbeResult> run_probe_hook() noexcept;
void close_raw(std::uintptr_t raw, bool& open) noexcept;

template <class CharT>
struct WinPipePath {
  bool is_pipe_namespace = false;
  std::basic_string<CharT> wait_name;
};

template <class CharT>
constexpr bool is_win_sep(CharT ch) noexcept {
  return ch == static_cast<CharT>('\\') || ch == static_cast<CharT>('/');
}

template <class CharT>
constexpr bool is_win_verbatim_prefix(std::basic_string_view<CharT> path) noexcept {
  return path.size() >= 4 && path[0] == static_cast<CharT>('\\') && path[1] == static_cast<CharT>('\\') &&
         path[2] == static_cast<CharT>('?') && path[3] == static_cast<CharT>('\\');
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
constexpr bool next_win_segment(std::basic_string_view<CharT> path, std::size_t& pos, bool verbatim,
                                std::basic_string_view<CharT>& segment) noexcept {
  if (pos >= path.size()) return false;
  const std::size_t start = pos;
  while (pos < path.size() && (verbatim ? path[pos] != static_cast<CharT>('\\') : !is_win_sep(path[pos]))) ++pos;
  if (pos == start || pos >= path.size()) return false;
  segment = path.substr(start, pos - start);
  if (verbatim) {
    ++pos;
  } else {
    while (pos < path.size() && is_win_sep(path[pos])) ++pos;
  }
  return true;
}

template <class CharT>
std::basic_string<CharT> build_win_wait_name(std::basic_string_view<CharT> server,
                                             std::basic_string_view<CharT> rest, bool verbatim) {
  constexpr auto kSlash = static_cast<CharT>('/');
  constexpr auto kBack = static_cast<CharT>('\\');
  if (verbatim) {
    if (rest.empty() || server.find(kSlash) != std::basic_string_view<CharT>::npos ||
        rest.find(kSlash) != std::basic_string_view<CharT>::npos) {
      return {};
    }
  } else {
    while (!rest.empty() && is_win_sep(rest.front())) rest.remove_prefix(1);
    if (rest.empty()) return {};
  }
  std::basic_string<CharT> out;
  out.reserve(8 + server.size() + rest.size());
  out.push_back(kBack);
  out.push_back(kBack);
  out.append(server);
  for (const char ch : std::string_view{"\\pipe\\"}) out.push_back(static_cast<CharT>(ch));
  if (verbatim) {
    out.append(rest);
    return out;
  }
  bool prev_sep = false;
  for (const CharT ch : rest) {
    if (is_win_sep(ch)) {
      if (!prev_sep) out.push_back(kBack);
      prev_sep = true;
    } else {
      out.push_back(ch);
      prev_sep = false;
    }
  }
  return out;
}

template <class CharT>
WinPipePath<CharT> parse_unc_pipe_tail(std::basic_string_view<CharT> path, std::size_t pos, bool verbatim) {
  std::basic_string_view<CharT> server;
  std::basic_string_view<CharT> unc_share;
  if (!next_win_segment(path, pos, verbatim, server) || !next_win_segment(path, pos, verbatim, unc_share) ||
      !iequal_ascii_lower(unc_share, "pipe")) {
    return {};
  }
  const bool local_alias =
      server.size() == 1 && (server[0] == static_cast<CharT>('.') || server[0] == static_cast<CharT>('?'));
  if (local_alias) return {true, {}};
  return {true, build_win_wait_name(server, path.substr(pos), verbatim)};
}

// \\.\pipe\...、\\?\pipe\...、\\server\pipe\...、\\?\UNC\server\pipe\...、\\.\UNC\server\pipe\... を判定し、
// WaitNamedPipeW が受理する標準形（\\<server>\pipe\<name>）へ正規化する。
// Windows 実機以外の単体テストでも検証できるよう OS 非依存ヘルパーとしてここに置く。
template <class CharT>
WinPipePath<CharT> parse_win_pipe_path_impl(std::basic_string_view<CharT> path) {
  if (path.size() < 9) return {};
  constexpr auto kDot = static_cast<CharT>('.');
  constexpr auto kQuest = static_cast<CharT>('?');
  if (is_win_verbatim_prefix(path)) {
    std::size_t pos = 4;
    std::basic_string_view<CharT> share;
    if (!next_win_segment(path, pos, true, share)) return {};
    if (iequal_ascii_lower(share, "pipe")) {
      return {true, build_win_wait_name(std::basic_string_view<CharT>{&kDot, 1}, path.substr(pos), true)};
    }
    if (iequal_ascii_lower(share, "unc")) return parse_unc_pipe_tail(path, pos, true);
    return {};
  }
  if (!is_win_sep(path[0]) || !is_win_sep(path[1])) return {};
  std::size_t pos = 2;
  std::basic_string_view<CharT> host;
  if (!next_win_segment(path, pos, false, host)) return {};
  if (host.size() == 1 && host[0] == kQuest) return {};
  const bool local_dev = host.size() == 1 && host[0] == kDot;
  std::basic_string_view<CharT> share;
  if (!next_win_segment(path, pos, false, share)) return {};
  if (local_dev) {
    while (share.size() == 1 && share[0] == kDot) {
      if (!next_win_segment(path, pos, false, share)) return {};
    }
  }
  if (iequal_ascii_lower(share, "pipe")) return {true, build_win_wait_name(host, path.substr(pos), false)};
  if (local_dev && iequal_ascii_lower(share, "unc")) return parse_unc_pipe_tail(path, pos, false);
  return {};
}

inline WinPipePath<char> parse_win_pipe_path(std::string_view path) { return parse_win_pipe_path_impl(path); }
inline WinPipePath<wchar_t> parse_win_pipe_path(std::wstring_view path) { return parse_win_pipe_path_impl(path); }
inline bool is_win_pipe_path(std::string_view path) { return parse_win_pipe_path(path).is_pipe_namespace; }
inline bool is_win_pipe_path(std::wstring_view path) { return parse_win_pipe_path(path).is_pipe_namespace; }

}  // namespace mosa::file_identity_detail
