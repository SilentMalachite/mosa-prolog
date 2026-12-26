#pragma once

// 通常ファイルの実体識別子とハンドル単位の読み書き操作。
// 開いたハンドル自身から実体 ID を取り、切り詰めも同一ハンドルで行うことで TOCTOU を防ぐ。
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>

namespace mosa {

struct FileIdentity {
  std::uint64_t volume = 0;
  std::uint64_t id_low = 0;
  std::uint64_t id_high = 0;

  bool operator==(const FileIdentity&) const = default;
};

enum class OpenReadStatus { Ok, Missing, Denied };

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
  ~ReadFileHandle();
  ReadFileHandle(const ReadFileHandle&) = delete;
  ReadFileHandle& operator=(const ReadFileHandle&) = delete;

  [[nodiscard]] static Opened open(const std::filesystem::path& path);
  [[nodiscard]] const std::optional<FileIdentity>& identity() const { return identity_; }
  // 通常ファイルは offset から buffer を埋めるか EOF まで読む。非通常ファイル（パイプ等）は現在位置から読む。
  [[nodiscard]] std::size_t read_at(std::size_t offset, std::span<char> buffer) const;

 private:
  std::uintptr_t raw_ = 0;
  bool open_ = false;
  std::optional<FileIdentity> identity_;
};

// 書き込み用に切り詰めずに開いた OS ファイルハンドル。先読み完了後に同一ハンドルを 0 バイトへ切り詰める。
class WriteTargetHandle {
 public:
  WriteTargetHandle() = default;
  ~WriteTargetHandle();
  WriteTargetHandle(const WriteTargetHandle&) = delete;
  WriteTargetHandle& operator=(const WriteTargetHandle&) = delete;
  WriteTargetHandle(WriteTargetHandle&& other) noexcept;
  WriteTargetHandle& operator=(WriteTargetHandle&& other) noexcept;

  [[nodiscard]] static std::optional<WriteTargetHandle> open(const std::filesystem::path& path);
  [[nodiscard]] const std::optional<FileIdentity>& identity() const { return identity_; }
  // 通常ファイルだけを 0 バイトへ切り詰める。非通常ファイル（FIFO 等）は切り詰めずに成功を返す。
  [[nodiscard]] bool truncate_to_zero();
  void close() noexcept;

 private:
  WriteTargetHandle(std::uintptr_t raw, std::optional<FileIdentity> identity) noexcept
      : raw_(raw), open_(true), identity_(identity) {}

  std::uintptr_t raw_ = 0;
  bool open_ = false;
  std::optional<FileIdentity> identity_;
};

}  // namespace mosa
