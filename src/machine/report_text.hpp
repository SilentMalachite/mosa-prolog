#pragma once

// 報告書を書く側（diff_report.cpp、bench_report.cpp、iso_suite.cpp）が共に使う字面。テストランナーの
// 外には出さない。テスト: tests/cpp/agreement_json_test.cpp、tests/cpp/bench_report_test.cpp、
// tests/cpp/conformance_badge_test.cpp

#include "mosa/path_text.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace mosa {

// JSON の文字列（RFC 8259 の 7 節）。" と \ のほか U+0000..U+001F も逃がす。前は " と \ だけを逃がし、タブや改行の
// 入ったディレクトリの名前で JSON が読めなくなった（レビュー L-39）。
[[nodiscard]] inline std::string json_quote(std::string_view text) {
  constexpr std::string_view digits = "0123456789abcdef";
  std::string out = "\"";
  for (const char unit : text) {
    const auto byte = static_cast<unsigned char>(unit);
    if (unit == '"' || unit == '\\') {
      out.push_back('\\');
      out.push_back(unit);
    } else if (unit == '\n') {
      out += "\\n";
    } else if (unit == '\t') {
      out += "\\t";
    } else if (unit == '\r') {
      out += "\\r";
    } else if (byte < 0x20U) {
      out += "\\u00";
      out.push_back(digits[byte >> 4U]);
      out.push_back(digits[byte & 0x0FU]);
    } else {
      out.push_back(unit);
    }
  }
  return out + "\"";
}

// 拡張子が lower（. 付きの小文字）か。ASCII の大小は区別しない。macOS と Windows の既定のファイルシステムでは
// X.JSON と X.json が同じファイルになる。
[[nodiscard]] inline bool extension_is(const std::filesystem::path& path, std::string_view lower) {
  std::string text = utf8_from_path(path.extension());
  for (char& unit : text) {
    if (unit >= 'A' && unit <= 'Z') unit = static_cast<char>(unit - 'A' + 'a');
  }
  return text == lower;
}

[[nodiscard]] inline bool same_report_file(const std::filesystem::path& left, const std::filesystem::path& right) {
  std::error_code error;
  const bool same = std::filesystem::equivalent(left, right, error);
  return !error && same;
}

// 末尾スラッシュ付きや . / .. のようにファイル名を持たないパスは報告出力先として拒否する。
[[nodiscard]] inline bool has_report_filename(const std::filesystem::path& path) {
  const std::filesystem::path name = path.filename();
  return !name.empty() && name != "." && name != "..";
}

// 既存の JSON 報告ファイルの上書き可否を先頭バイトだけで判定する（BUG-15B/C）。
// 未存在または 0 バイト空ファイルは許可し、記号リンク・非通常ファイル・状態不明・非互換ヘッダは拒否する。
[[nodiscard]] inline bool can_overwrite_json_report(const std::filesystem::path& path,
                                                    std::span<const std::string_view> prefixes) {
  if (!has_report_filename(path)) return false;
  std::error_code error;
  const auto status = std::filesystem::symlink_status(path, error);
  if (status.type() == std::filesystem::file_type::not_found || error == std::errc::not_a_directory) return true;
  if (!std::filesystem::status_known(status)) return false;
  if (std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status)) return false;
  std::ifstream in{path, std::ios::binary};
  if (!in) return false;
  int first = in.get();
  if (first == std::char_traits<char>::eof()) return !in.bad();
  std::size_t skipped = 0;
  while (first == ' ' || first == '\t' || first == '\r' || first == '\n') {
    if (++skipped > 4096) return false;
    first = in.get();
  }
  if (first == std::char_traits<char>::eof() || in.bad()) return false;
  std::size_t max_len = 0;
  for (const std::string_view prefix : prefixes) max_len = std::max(max_len, prefix.size());
  if (max_len == 0) return false;
  std::string head(max_len, '\0');
  head[0] = static_cast<char>(first);
  if (max_len > 1) in.read(head.data() + 1, static_cast<std::streamsize>(max_len - 1));
  if (in.bad()) return false;
  const std::size_t got = 1 + static_cast<std::size_t>(max_len > 1 ? in.gcount() : 0);
  const std::string_view view{head.data(), got};
  for (const std::string_view prefix : prefixes) {
    if (!prefix.empty() && view.starts_with(prefix)) return true;
  }
  return false;
}

// 暗黙に隣へ書く Markdown 報告の上書き可否。未存在か生成ヘッダ付き通常ファイルのみ許可し、空ファイルも保護する。
[[nodiscard]] inline bool can_overwrite_markdown_report(const std::filesystem::path& path,
                                                        std::span<const std::string_view> prefixes) {
  if (!has_report_filename(path)) return false;
  std::error_code error;
  const auto status = std::filesystem::symlink_status(path, error);
  if (status.type() == std::filesystem::file_type::not_found || error == std::errc::not_a_directory) return true;
  if (!std::filesystem::status_known(status)) return false;
  if (std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status)) return false;
  std::ifstream in{path, std::ios::binary};
  if (!in) return false;
  std::size_t max_len = 0;
  for (const std::string_view prefix : prefixes) max_len = std::max(max_len, prefix.size());
  if (max_len == 0) return false;
  std::string head(max_len, '\0');
  in.read(head.data(), static_cast<std::streamsize>(max_len));
  if (in.bad()) return false;
  const std::string_view view{head.data(), static_cast<std::size_t>(in.gcount())};
  for (const std::string_view prefix : prefixes) {
    if (!prefix.empty() && view.starts_with(prefix)) return true;
  }
  return false;
}

}  // namespace mosa
