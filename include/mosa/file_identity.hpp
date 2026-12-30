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
  // Windows の FileIdInfo（128 bit ExtendedFileId）由来か、従来の 64 bit FileId 由来かを区別する（P1-12）。
  bool extended_id = false;

  bool operator==(const FileIdentity&) const = default;
};

enum class OpenReadStatus { Ok, Missing, Denied, Error };

enum class OpenWriteStatus { Ok, Denied, Error };

enum class IdentityProbeStatus { Regular, NonRegular, Directory, Error };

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

  [[nodiscard]] static Opened open(const std::filesystem::path& path, bool allow_non_regular = true);
  // Read モードで既開 alias 衝突が確定しているときに、FIFO 等をブロッキング open せずに不在・不可・存在だけを判定する。
  [[nodiscard]] static OpenReadStatus probe_read_exists(const std::filesystem::path& path);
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
  struct Opened;

  WriteTargetHandle() noexcept = default;
  ~WriteTargetHandle();
  WriteTargetHandle(const WriteTargetHandle&) = delete;
  WriteTargetHandle& operator=(const WriteTargetHandle&) = delete;
  WriteTargetHandle(WriteTargetHandle&& other) noexcept;
  WriteTargetHandle& operator=(WriteTargetHandle&& other) noexcept;

  [[nodiscard]] static Opened open(const std::filesystem::path& path, bool allow_non_regular = true);
  // append モード専用。読み書き両用で開き、通常ファイル確認・書き込み権限検査・既存読込を単一ハンドルで行う（P1-10・P1-13）。
  [[nodiscard]] static Opened open_append(const std::filesystem::path& path);
  [[nodiscard]] const std::optional<FileIdentity>& identity() const noexcept { return identity_; }
  // 予算逼迫で回収した先頭領域を同一実体から読み戻す権限があるか（書込専用時は false、M-13）。
  [[nodiscard]] bool can_read_prefix() const noexcept { return can_read_prefix_; }
  // open_append で開いた直後の既存データ読み込みに使う。
  [[nodiscard]] ReadResult read_at(std::size_t offset, std::span<char> buffer) const;
  // append の既存読込完了後に呼ぶ（Windows は削除・改名競合を避けるため HANDLE を閉じ、ID だけ保持する）。
  void finish_append_open() noexcept;
  // 通常ファイルだけを 0 バイトへ切り詰める。非通常ファイル（FIFO 等）は切り詰めずに成功を返す。
  [[nodiscard]] bool truncate_to_zero();
  // 予算逼迫で回収した先頭領域 [0, buffer.size()) を同一実体から読み戻す（BUG-11 レビュー H1/H2）。
  [[nodiscard]] bool read_prefix(const std::filesystem::path& path, std::span<char> buffer) const;
  // 非通常ファイル（FIFO・/dev/null・キャラクタデバイス）へ未保存差分だけを順次書き出し、途中失敗時も含め実際に書き出せたバイト数を written に返す（H-2）。
  [[nodiscard]] bool write_stream(std::string_view delta, std::size_t& written);
  // 開いた同一実体へ全量または on_disk 以降の差分を書き戻す。
  [[nodiscard]] bool write_all(const std::filesystem::path& path, std::string_view bytes);
  [[nodiscard]] bool write_rest(const std::filesystem::path& path, std::string_view bytes, std::size_t disk_base,
                                std::size_t on_disk);
  // append モードの末尾追記を同一実体へ行う。実体が削除済みかつパス非存在（m5_tail_gone）のときだけ再作成する。
  // disk_base > 0 のときは回収済み先頭が失われるため再作成せず false を返す（BUG-11 レビュー M1）。
  // 追記前後のファイルサイズが disk_base + on_disk および disk_base + bytes.size() と一致すれば contiguous = true。
  [[nodiscard]] bool append_bytes(const std::filesystem::path& path, std::string_view bytes, std::size_t disk_base,
                                  std::size_t on_disk, bool& recreated, bool& contiguous);
  // 他ストリームが削除後再作成した新実体へ、同僚 append ストリームを付け替える（P2-05）。
  [[nodiscard]] bool rebind_matching(const std::filesystem::path& path, const FileIdentity& expected);
  // このハンドルが新規作成したファイルを、open 失敗時に削除して空ファイルを残さない（P2-06）。
  void discard_created(const std::filesystem::path& path) noexcept;
  void close() noexcept;

 private:
  WriteTargetHandle(std::uintptr_t raw, std::optional<FileIdentity> identity, bool created_new, bool can_read_prefix,
                    std::filesystem::path volume_root = {}, std::filesystem::path created_path = {}) noexcept
      : raw_(raw),
        open_(true),
        created_new_(created_new),
        can_read_prefix_(can_read_prefix),
        identity_(identity),
        volume_root_(std::move(volume_root)),
        created_path_(std::move(created_path)) {}

  std::uintptr_t raw_ = 0;
  bool open_ = false;
  bool created_new_ = false;
  bool can_read_prefix_ = false;
  std::optional<FileIdentity> identity_;
  // Windows でボリューム跨ぎシンボリックリンク先が改名されても OpenFileById できるよう実ボリュームルートを保持（M-13）。
  std::filesystem::path volume_root_;
  // 壊れたシンボリックリンク経由で新規作成した実体パス。失敗時の 0B 掃除でリンク自身でなく作成先を削除する（L-10）。
  std::filesystem::path created_path_;
};

struct WriteTargetHandle::Opened {
  OpenWriteStatus status = OpenWriteStatus::Denied;
  std::optional<WriteTargetHandle> handle;
};

// テストで fstat / GetFileInformationByHandle の失敗（P1-09）を再現するためのフック。既定は nullptr。
using IdentityProbeHook = std::optional<IdentityProbeStatus> (*)();
IdentityProbeHook set_identity_probe_hook(IdentityProbeHook hook) noexcept;

}  // namespace mosa
