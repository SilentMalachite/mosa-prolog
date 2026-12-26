#pragma once

// 通常ファイルの実体識別子とハンドル単位の読み書き操作。
// 開いたハンドル自身から実体 ID を取り、切り詰めと保存も同一実体で行うことで TOCTOU を防ぐ。
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace mosa {

struct FileIdentity {
  std::uint64_t volume = 0;
  std::uint64_t id_low = 0;
  std::uint64_t id_high = 0;

  bool operator==(const FileIdentity&) const = default;
};

enum class OpenReadStatus { Ok, Missing, Denied };

enum class ReadStatus { Ok, Eof, Error };

struct ReadResult {
  ReadStatus status = ReadStatus::Eof;
  std::size_t bytes = 0;
};

// 読み取り用に開いた OS ファイルハンドル。開いた瞬間の実体 ID を保持し、通常ファイルは offset 指定で読む。
class ReadFileHandle {
  struct PrivateTag {};

 public:
  struct Opened {
    OpenReadStatus status = OpenReadStatus::Missing;
    std::unique_ptr<ReadFileHandle> handle;
  };

  ReadFileHandle(PrivateTag, std::uintptr_t raw, std::optional<FileIdentity> identity) noexcept
      : raw_(raw), open_(true), identity_(identity) {}
  virtual ~ReadFileHandle();
  ReadFileHandle(const ReadFileHandle&) = delete;
  ReadFileHandle& operator=(const ReadFileHandle&) = delete;

  [[nodiscard]] static Opened open(const std::filesystem::path& path);
  [[nodiscard]] const std::optional<FileIdentity>& identity() const noexcept { return identity_; }
  // 通常ファイルは offset から buffer を埋めるか EOF まで読む。I/O 障害は ReadStatus::Error で EOF と区別する。
  [[nodiscard]] virtual ReadResult read_at(std::size_t offset, std::span<char> buffer) const;

 protected:
  explicit ReadFileHandle(std::optional<FileIdentity> identity) noexcept : identity_(identity) {}

 private:
  std::uintptr_t raw_ = 0;
  bool open_ = false;
  std::optional<FileIdentity> identity_;
};

// 書き込み用に切り詰めずに開いた OS ファイルハンドル。切り詰めから保存まで同一の実体に対して操作する。
class WriteTargetHandle {
 public:
  WriteTargetHandle() noexcept = default;
  ~WriteTargetHandle();
  WriteTargetHandle(const WriteTargetHandle&) = delete;
  WriteTargetHandle& operator=(const WriteTargetHandle&) = delete;
  WriteTargetHandle(WriteTargetHandle&& other) noexcept;
  WriteTargetHandle& operator=(WriteTargetHandle&& other) noexcept;

  [[nodiscard]] static std::optional<WriteTargetHandle> open(const std::filesystem::path& path);
  [[nodiscard]] const std::optional<FileIdentity>& identity() const noexcept { return identity_; }
  // 通常ファイルだけを 0 バイトへ切り詰める。非通常ファイル（FIFO 等）は切り詰めずに成功を返す。
  [[nodiscard]] bool truncate_to_zero();
  // 開いた同一実体へ全量または on_disk 以降の差分を書き戻す。path がディレクトリへ変わった場合は拒否する。
  [[nodiscard]] bool write_all(const std::filesystem::path& path, std::string_view bytes);
  [[nodiscard]] bool write_rest(const std::filesystem::path& path, std::string_view bytes, std::size_t on_disk);
  void close() noexcept;

 private:
  WriteTargetHandle(std::uintptr_t raw, std::optional<FileIdentity> identity) noexcept
      : raw_(raw), open_(true), identity_(identity) {}

  std::uintptr_t raw_ = 0;
  bool open_ = false;
  std::optional<FileIdentity> identity_;
};

}  // namespace mosa
