#pragma once

// 通常ファイルの実体識別子。ファイル名変更やシンボリックリンクの付け替え後でも同じ実体かを比べる。
#include <cstdint>
#include <filesystem>
#include <optional>

namespace mosa {

struct FileIdentity {
  std::uint64_t volume = 0;
  std::uint64_t id_low = 0;
  std::uint64_t id_high = 0;

  bool operator==(const FileIdentity&) const = default;
};

// path が通常ファイル（シンボリックリンクの実体を含む）を指すときだけ実体識別子を返す。
// ディレクトリ・名前付きパイプ・デバイス・存在しないパスでは nullopt。
[[nodiscard]] std::optional<FileIdentity> regular_file_identity(const std::filesystem::path& path);

}  // namespace mosa
