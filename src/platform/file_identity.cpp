// ハンドル単位のファイル実体識別・読み取り・切り詰め・書き戻し。OS ごとの分岐は src/platform/ だけに置く。
#include "mosa/file_identity.hpp"

#include <atomic>
#include <limits>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#include <bit>
#include <cstring>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace mosa {

namespace {

struct ProbeResult {
  IdentityProbeStatus status = IdentityProbeStatus::Error;
  FileIdentity identity{};
};

std::atomic<IdentityProbeHook> g_probe_hook{nullptr};

std::optional<ProbeResult> run_probe_hook() noexcept {
  const IdentityProbeHook hook = g_probe_hook.load(std::memory_order_acquire);
  if (hook == nullptr) return std::nullopt;
  if (const auto forced = hook()) return ProbeResult{*forced, {}};
  return std::nullopt;
}

#if defined(_WIN32)

constexpr DWORD kWinShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

HANDLE to_handle(std::uintptr_t raw) noexcept { return std::bit_cast<HANDLE>(raw); }
std::uintptr_t from_handle(HANDLE handle) noexcept { return std::bit_cast<std::uintptr_t>(handle); }

// windows.h の min/max マクロ展開を避けつつ std::size_t を DWORD 上限へ丸める（P1-07）。
DWORD clamp_dword(std::size_t count) noexcept {
  constexpr std::size_t limit = static_cast<std::size_t>((std::numeric_limits<DWORD>::max)());
  return static_cast<DWORD>(count < limit ? count : limit);
}

void close_raw(std::uintptr_t raw, bool& open) noexcept {
  if (!open) return;
  open = false;
  CloseHandle(to_handle(raw));
}

// 開いた HANDLE 自身から通常・非通常・ディレクトリ・失敗の 4 状態を区別する（P1-03・P1-09）。
ProbeResult probe_handle(HANDLE handle) {
  if (const auto forced = run_probe_hook()) return *forced;
  SetLastError(NO_ERROR);
  const DWORD type = GetFileType(handle);
  if (type == FILE_TYPE_UNKNOWN && GetLastError() != NO_ERROR) return {IdentityProbeStatus::Error, {}};
  if (type != FILE_TYPE_DISK) return {IdentityProbeStatus::NonRegular, {}};
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(handle, &info)) return {IdentityProbeStatus::Error, {}};
  if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return {IdentityProbeStatus::Directory, {}};
  FILE_ID_INFO id_info{};
  if (GetFileInformationByHandleEx(handle, FileIdInfo, &id_info, sizeof(id_info))) {
    FileIdentity out;
    out.volume = static_cast<std::uint64_t>(id_info.VolumeSerialNumber);
    std::memcpy(&out.id_low, id_info.FileId.Identifier, sizeof(out.id_low));
    std::memcpy(&out.id_high, id_info.FileId.Identifier + sizeof(out.id_low), sizeof(out.id_high));
    out.extended_id = true;
    return {IdentityProbeStatus::Regular, out};
  }
  FileIdentity out;
  out.volume = static_cast<std::uint64_t>(info.dwVolumeSerialNumber);
  out.id_low = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) |
               static_cast<std::uint64_t>(info.nFileIndexLow);
  return {IdentityProbeStatus::Regular, out};
}

bool write_stream_handle(HANDLE handle, std::string_view data) {
  std::size_t written = 0;
  while (written < data.size()) {
    const DWORD chunk = clamp_dword(data.size() - written);
    DWORD put = 0;
    if (!WriteFile(handle, data.data() + written, chunk, &put, nullptr) || put == 0) return false;
    written += static_cast<std::size_t>(put);
  }
  return true;
}

bool write_at_handle(HANDLE handle, std::size_t offset, std::string_view data) {
  LARGE_INTEGER pos{};
  pos.QuadPart = static_cast<LONGLONG>(offset);
  if (!SetFilePointerEx(handle, pos, nullptr, FILE_BEGIN)) return false;
  return write_stream_handle(handle, data);
}

ReadResult read_regular_handle(HANDLE handle, std::size_t offset, std::span<char> buffer) {
  LARGE_INTEGER pos{};
  pos.QuadPart = static_cast<LONGLONG>(offset);
  if (!SetFilePointerEx(handle, pos, nullptr, FILE_BEGIN)) return {ReadStatus::Error, 0};
  std::size_t total = 0;
  while (total < buffer.size()) {
    const DWORD want = clamp_dword(buffer.size() - total);
    DWORD got = 0;
    if (!ReadFile(handle, buffer.data() + total, want, &got, nullptr)) {
      if (GetLastError() == ERROR_HANDLE_EOF) break;
      return {ReadStatus::Error, total};
    }
    if (got == 0) break;
    total += static_cast<std::size_t>(got);
  }
  return total == 0 ? ReadResult{ReadStatus::Eof, 0} : ReadResult{ReadStatus::Ok, total};
}

bool resize_handle(HANDLE handle, std::size_t size) {
  LARGE_INTEGER pos{};
  pos.QuadPart = static_cast<LONGLONG>(size);
  return SetFilePointerEx(handle, pos, nullptr, FILE_BEGIN) != 0 && SetEndOfFile(handle) != 0;
}

// 親ディレクトリが改名・削除されていても同一ボリューム上の既存祖先（最終的に C:\ 等）を hVolumeHint に使う（P2-08）。
HANDLE open_volume_hint(const std::filesystem::path& path) {
  std::error_code ec;
  std::filesystem::path cur = std::filesystem::absolute(path, ec);
  if (ec || cur.empty()) cur = path;
  cur = cur.parent_path();
  while (!cur.empty()) {
    const HANDLE hint = CreateFileW(cur.c_str(), FILE_READ_ATTRIBUTES, kWinShare, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (hint != INVALID_HANDLE_VALUE) return hint;
    const auto next = cur.parent_path();
    if (next == cur) break;
    cur = next;
  }
  return CreateFileW(L".", FILE_READ_ATTRIBUTES, kWinShare, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS,
                     nullptr);
}

// リパースポイントでない 0B 通常ファイル（かつ expected 一致）だけをハンドル経由で安全に削除する（P1-15）。
void delete_if_created_empty(const std::filesystem::path& path, const std::optional<FileIdentity>& expected) noexcept {
  const HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | DELETE, kWinShare, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return;
  BY_HANDLE_FILE_INFORMATION info{};
  bool ok = GetFileType(handle) == FILE_TYPE_DISK && GetFileInformationByHandle(handle, &info) != 0 &&
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0 &&
            info.nFileSizeHigh == 0 && info.nFileSizeLow == 0;
  if (ok && expected) {
    const ProbeResult probed = probe_handle(handle);
    ok = probed.status == IdentityProbeStatus::Regular && probed.identity == *expected;
  }
  if (ok) {
    FILE_DISPOSITION_INFO disp{};
    disp.DeleteFile = TRUE;
    (void)SetFileInformationByHandle(handle, FileDispositionInfo, &disp, sizeof(disp));
  }
  CloseHandle(handle);
}

// 改名された同一ボリューム上の実体を、既存祖先ディレクトリをヒントに OpenFileById で開き直す（P1-12・P2-08）。
HANDLE open_by_id_handle(const std::filesystem::path& path, const FileIdentity& expected, DWORD desired_access) {
  const HANDLE hint = open_volume_hint(path);
  if (hint == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
  FILE_ID_DESCRIPTOR desc{};
  desc.dwSize = sizeof(desc);
  if (expected.extended_id) {
    desc.Type = ExtendedFileIdType;
    std::memcpy(desc.ExtendedFileId.Identifier, &expected.id_low, sizeof(expected.id_low));
    std::memcpy(desc.ExtendedFileId.Identifier + sizeof(expected.id_low), &expected.id_high, sizeof(expected.id_high));
  } else {
    desc.Type = FileIdType;
    desc.FileId.QuadPart = static_cast<LONGLONG>(expected.id_low);
  }
  const HANDLE handle = OpenFileById(hint, &desc, desired_access, kWinShare, nullptr, 0);
  CloseHandle(hint);
  if (handle == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
  const ProbeResult probed = probe_handle(handle);
  if (probed.status != IdentityProbeStatus::Regular || probed.identity != expected) {
    CloseHandle(handle);
    return INVALID_HANDLE_VALUE;
  }
  return handle;
}

// 元のパスをまず確認し、改名や入れ替えで別ファイルになっていれば OpenFileById で元実体へ書き戻す（P1-04・P1-12）。
HANDLE open_matching_handle(const std::filesystem::path& path, const FileIdentity& expected, DWORD desired_access) {
  const HANDLE handle = CreateFileW(path.c_str(), desired_access, kWinShare, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle != INVALID_HANDLE_VALUE) {
    const ProbeResult probed = probe_handle(handle);
    if (probed.status == IdentityProbeStatus::Regular && probed.identity == expected) return handle;
    CloseHandle(handle);
  }
  return open_by_id_handle(path, expected, desired_access);
}

#else

// Darwin の read/pread/write/pwrite は 1 回が INT_MAX を超えると EINVAL になるため 64 MiB で分割する（P3-01）。
constexpr std::size_t kPosixChunk = 64 * 1024 * 1024;

int to_fd(std::uintptr_t raw) noexcept { return static_cast<int>(raw); }

void close_raw(std::uintptr_t raw, bool& open) noexcept {
  if (!open) return;
  open = false;
  ::close(to_fd(raw));
}

// 開いた fd 自身から fstat で通常・非通常・ディレクトリ・失敗の 4 状態を区別する（P1-03・P1-09）。
ProbeResult probe_fd(int fd) {
  if (const auto forced = run_probe_hook()) return *forced;
  struct stat st{};
  if (::fstat(fd, &st) != 0) return {IdentityProbeStatus::Error, {}};
  if (S_ISDIR(st.st_mode)) return {IdentityProbeStatus::Directory, {}};
  if (!S_ISREG(st.st_mode)) return {IdentityProbeStatus::NonRegular, {}};
  FileIdentity out;
  out.volume = static_cast<std::uint64_t>(st.st_dev);
  out.id_low = static_cast<std::uint64_t>(st.st_ino);
  return {IdentityProbeStatus::Regular, out};
}

// 既存オープンと O_CREAT|O_EXCL を分け、この呼び出しが新規作成したかを原子的に判別する（P2-06）。
int open_creating_fd(const std::filesystem::path& path, int open_flags, bool& created_new) {
  created_new = false;
  for (int attempt = 0; attempt < 8; ++attempt) {
    int fd = -1;
    do {
      fd = ::open(path.c_str(), open_flags | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd >= 0) return fd;
    if (errno != ENOENT) return -1;
    do {
      fd = ::open(path.c_str(), open_flags | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    } while (fd < 0 && errno == EINTR);
    if (fd >= 0) {
      created_new = true;
      return fd;
    }
    if (errno != EEXIST) return -1;
    // 壊れたシンボリックリンクは O_CREAT|O_EXCL で EEXIST になるため、そのままリンク先を作成する。
    std::error_code ec;
    if (std::filesystem::is_symlink(path, ec) && !ec) {
      do {
        fd = ::open(path.c_str(), open_flags | O_CREAT | O_CLOEXEC, 0666);
      } while (fd < 0 && errno == EINTR);
      return fd;
    }
  }
  return -1;
}

ReadResult pread_regular_fd(int fd, std::size_t offset, std::span<char> buffer) {
  std::size_t total = 0;
  while (total < buffer.size()) {
    const std::size_t left = buffer.size() - total;
    const std::size_t step = left < kPosixChunk ? left : kPosixChunk;
    ssize_t got = 0;
    do {
      got = ::pread(fd, buffer.data() + total, step, static_cast<off_t>(offset + total));
    } while (got < 0 && errno == EINTR);
    if (got < 0) return {ReadStatus::Error, total};
    if (got == 0) break;
    total += static_cast<std::size_t>(got);
  }
  return total == 0 ? ReadResult{ReadStatus::Eof, 0} : ReadResult{ReadStatus::Ok, total};
}

bool pwrite_all_fd(int fd, std::size_t offset, std::string_view data) {
  std::size_t written = 0;
  while (written < data.size()) {
    const std::size_t left = data.size() - written;
    const std::size_t step = left < kPosixChunk ? left : kPosixChunk;
    ssize_t put = 0;
    do {
      put = ::pwrite(fd, data.data() + written, step, static_cast<off_t>(offset + written));
    } while (put < 0 && errno == EINTR);
    if (put <= 0) return false;
    written += static_cast<std::size_t>(put);
  }
  return true;
}

bool write_all_fd(int fd, std::string_view data) {
  std::size_t written = 0;
  while (written < data.size()) {
    const std::size_t left = data.size() - written;
    const std::size_t step = left < kPosixChunk ? left : kPosixChunk;
    ssize_t put = 0;
    do {
      put = ::write(fd, data.data() + written, step);
    } while (put < 0 && errno == EINTR);
    if (put <= 0) return false;
    written += static_cast<std::size_t>(put);
  }
  return true;
}

// 共有 fd に O_APPEND を一時付与してカーネル原子的末尾追記を行い、後続の pwrite（write_all）を妨げない。
bool append_fd_atomic(int fd, std::string_view data) {
  if (data.empty()) return true;
  const int flags = ::fcntl(fd, F_GETFL);
  if (flags < 0) return false;
  if ((flags & O_APPEND) == 0 && ::fcntl(fd, F_SETFL, flags | O_APPEND) != 0) return false;
  const bool ok = write_all_fd(fd, data);
  if ((flags & O_APPEND) == 0) (void)::fcntl(fd, F_SETFL, flags);
  return ok;
}

// 保持中の fd が unlink 済み（st_nlink == 0）でパスがディレクトリへ変わったときだけ拒否する（check_flush_failure 互換）。
// 改名等で実体が生存中（st_nlink >= 1）なら、元のパスがディレクトリでも書き戻しを許可する（P1-11）。
bool fd_replaced_by_dir(int fd, const std::filesystem::path& path) {
  struct stat st{};
  if (::fstat(fd, &st) != 0) return true;
  if (st.st_nlink > 0) return false;
  std::error_code code;
  return std::filesystem::is_directory(path, code) && !code;
}

bool ftruncate_fd(int fd, std::size_t size) {
  int rc = 0;
  do {
    rc = ::ftruncate(fd, static_cast<off_t>(size));
  } while (rc != 0 && errno == EINTR);
  return rc == 0;
}

// フックを経由せず開いている fd 自身の実体 ID を取得する（失敗時の同一実体クリーンアップ用、P3-03）。
std::optional<FileIdentity> raw_regular_identity_fd(int fd) noexcept {
  struct stat st{};
  if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) return std::nullopt;
  FileIdentity out;
  out.volume = static_cast<std::uint64_t>(st.st_dev);
  out.id_low = static_cast<std::uint64_t>(st.st_ino);
  return out;
}

// 指定パスが通常ファイル（非シンボリックリンク）かつ実体条件を満たすときだけ削除する（P1-15・P3-03）。
void unlink_if_matching_regular(const std::filesystem::path& path, const std::optional<FileIdentity>& expected,
                                bool require_empty) noexcept {
  struct stat st{};
  if (::lstat(path.c_str(), &st) != 0) return;
  if (!S_ISREG(st.st_mode)) return;
  if (require_empty && st.st_size != 0) return;
  if (expected) {
    if (static_cast<std::uint64_t>(st.st_dev) != expected->volume ||
        static_cast<std::uint64_t>(st.st_ino) != expected->id_low) {
      return;
    }
  }
  (void)::unlink(path.c_str());
}

// 自分が新規作成した 0B 通常ファイルが同一実体のまま残っているときだけ削除する（P1-15）。
// 差し替えられた別ファイル・外部書き込み済みファイル・シンボリックリンク自体は絶対に削除しない。
void unlink_if_created_empty(const std::filesystem::path& path, const std::optional<FileIdentity>& expected) noexcept {
  unlink_if_matching_regular(path, expected, true);
}

#endif

}  // namespace

ReadFileHandle::~ReadFileHandle() { close_raw(raw_, open_); }

WriteTargetHandle::~WriteTargetHandle() { close_raw(raw_, open_); }

WriteTargetHandle::WriteTargetHandle(WriteTargetHandle&& other) noexcept
    : raw_(other.raw_),
      open_(std::exchange(other.open_, false)),
      created_new_(std::exchange(other.created_new_, false)),
      identity_(other.identity_) {}

WriteTargetHandle& WriteTargetHandle::operator=(WriteTargetHandle&& other) noexcept {
  if (this == &other) return *this;
  close_raw(raw_, open_);
  raw_ = other.raw_;
  open_ = std::exchange(other.open_, false);
  created_new_ = std::exchange(other.created_new_, false);
  identity_ = other.identity_;
  return *this;
}

void WriteTargetHandle::close() noexcept { close_raw(raw_, open_); }

IdentityProbeHook set_identity_probe_hook(IdentityProbeHook hook) noexcept {
  return g_probe_hook.exchange(hook, std::memory_order_acq_rel);
}

#if defined(_WIN32)

ReadFileHandle::Opened ReadFileHandle::open(const std::filesystem::path& path) {
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, kWinShare, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    const DWORD err = GetLastError();
    const bool missing = err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
    return {missing ? OpenReadStatus::Missing : OpenReadStatus::Denied, nullptr};
  }
  const ProbeResult probed = probe_handle(handle);
  if (probed.status == IdentityProbeStatus::Directory) {
    CloseHandle(handle);
    return {OpenReadStatus::Denied, nullptr};
  }
  if (probed.status == IdentityProbeStatus::Error) {
    CloseHandle(handle);
    return {OpenReadStatus::Error, nullptr};
  }
  const std::optional<FileIdentity> id =
      probed.status == IdentityProbeStatus::Regular ? std::optional<FileIdentity>{probed.identity} : std::nullopt;
  return {OpenReadStatus::Ok, std::make_unique<ReadFileHandle>(PrivateTag{}, from_handle(handle), id)};
}

ReadResult ReadFileHandle::read_at(std::size_t offset, std::span<char> buffer) const {
  if (!open_) return {ReadStatus::Error, 0};
  if (buffer.empty()) return {ReadStatus::Ok, 0};
  const HANDLE handle = to_handle(raw_);
  if (!identity_) {
    const DWORD want = clamp_dword(buffer.size());
    DWORD got = 0;
    if (!ReadFile(handle, buffer.data(), want, &got, nullptr)) {
      const DWORD err = GetLastError();
      if (err == ERROR_BROKEN_PIPE || err == ERROR_HANDLE_EOF) return {ReadStatus::Eof, 0};
      return {ReadStatus::Error, 0};
    }
    return got == 0 ? ReadResult{ReadStatus::Eof, 0} : ReadResult{ReadStatus::Ok, static_cast<std::size_t>(got)};
  }
  return read_regular_handle(handle, offset, buffer);
}

WriteTargetHandle::Opened WriteTargetHandle::open(const std::filesystem::path& path) {
  // OPEN_ALWAYS は既存ファイルを切り詰めずに開く。先読み完了後に truncate_to_zero() で同一ハンドルを切り詰める。
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES, kWinShare, nullptr,
                                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return {OpenWriteStatus::Denied, std::nullopt};
  const bool created_new = GetLastError() != ERROR_ALREADY_EXISTS;
  const ProbeResult probed = probe_handle(handle);
  if (probed.status == IdentityProbeStatus::Directory || probed.status == IdentityProbeStatus::Error) {
    CloseHandle(handle);
    if (created_new) delete_if_created_empty(path, std::nullopt);
    const auto status = probed.status == IdentityProbeStatus::Error ? OpenWriteStatus::Error : OpenWriteStatus::Denied;
    return {status, std::nullopt};
  }
  const std::optional<FileIdentity> id =
      probed.status == IdentityProbeStatus::Regular ? std::optional<FileIdentity>{probed.identity} : std::nullopt;
  return {OpenWriteStatus::Ok, WriteTargetHandle{from_handle(handle), id, created_new}};
}

WriteTargetHandle::Opened WriteTargetHandle::open_append(const std::filesystem::path& path) {
  // append は読み書き両用で開き、読み取り専用ファイルは open 時点で拒否する（P1-13）。
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | FILE_READ_ATTRIBUTES, kWinShare,
                                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return {OpenWriteStatus::Denied, std::nullopt};
  const bool created_new = GetLastError() != ERROR_ALREADY_EXISTS;
  const ProbeResult probed = probe_handle(handle);
  if (probed.status != IdentityProbeStatus::Regular) {
    CloseHandle(handle);
    if (created_new) delete_if_created_empty(path, std::nullopt);
    const auto status = probed.status == IdentityProbeStatus::Error ? OpenWriteStatus::Error : OpenWriteStatus::Denied;
    return {status, std::nullopt};
  }
  return {OpenWriteStatus::Ok, WriteTargetHandle{from_handle(handle), probed.identity, created_new}};
}

ReadResult WriteTargetHandle::read_at(std::size_t offset, std::span<char> buffer) const {
  if (!open_ || !identity_) return {ReadStatus::Error, 0};
  if (buffer.empty()) return {ReadStatus::Ok, 0};
  return read_regular_handle(to_handle(raw_), offset, buffer);
}

void WriteTargetHandle::finish_append_open() noexcept {
  created_new_ = false;
  close_raw(raw_, open_);
}

bool WriteTargetHandle::truncate_to_zero() {
  if (!open_) return false;
  if (!identity_) return true;
  const bool ok = resize_handle(to_handle(raw_), 0);
  if (ok) {
    created_new_ = false;
    close_raw(raw_, open_);
  }
  return ok;
}

bool WriteTargetHandle::write_all(const std::filesystem::path& path, std::string_view bytes) {
  if (!identity_) return false;
  const HANDLE handle = open_matching_handle(path, *identity_, GENERIC_WRITE | FILE_READ_ATTRIBUTES);
  if (handle == INVALID_HANDLE_VALUE) return false;
  const bool ok = write_at_handle(handle, 0, bytes) && resize_handle(handle, bytes.size());
  CloseHandle(handle);
  return ok;
}

bool WriteTargetHandle::write_rest(const std::filesystem::path& path, std::string_view bytes, std::size_t disk_base,
                                   std::size_t on_disk) {
  if (!identity_) return false;
  if (disk_base > std::numeric_limits<std::size_t>::max() - on_disk) return false;
  if (disk_base > std::numeric_limits<std::size_t>::max() - bytes.size()) return false;
  const std::size_t file_offset = disk_base + on_disk;
  const std::size_t total_size = disk_base + bytes.size();
  const HANDLE handle = open_matching_handle(path, *identity_, GENERIC_WRITE | FILE_READ_ATTRIBUTES);
  if (handle == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size_li{};
  bool ok = GetFileSizeEx(handle, &size_li) != 0;
  const auto size = size_li.QuadPart < 0 ? std::size_t{0} : static_cast<std::size_t>(size_li.QuadPart);
  if (ok && disk_base == 0 && size < on_disk) {
    ok = write_at_handle(handle, 0, bytes) && resize_handle(handle, bytes.size());
  } else if (ok) {
    ok = write_at_handle(handle, file_offset, bytes.substr(on_disk));
    if (ok && size > total_size) ok = resize_handle(handle, total_size);
  }
  CloseHandle(handle);
  return ok;
}

bool WriteTargetHandle::append_bytes(const std::filesystem::path& path, std::string_view bytes, std::size_t on_disk,
                                     bool& recreated) {
  recreated = false;
  if (!identity_) return false;
  constexpr DWORD kAppendAccess = FILE_APPEND_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
  const HANDLE existing = open_matching_handle(path, *identity_, kAppendAccess);
  if (existing != INVALID_HANDLE_VALUE) {
    const bool ok = write_stream_handle(existing, bytes.substr(on_disk));
    CloseHandle(existing);
    return ok;
  }
  // 元の実体が消え、同じパスにも別ファイルやディレクトリが無ければ m5_tail_gone 互換で再作成する。
  std::error_code ec;
  if (std::filesystem::exists(path, ec) || ec) return false;
  const HANDLE fresh = CreateFileW(path.c_str(), kAppendAccess | DELETE, kWinShare, nullptr, CREATE_NEW,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
  if (fresh == INVALID_HANDLE_VALUE) return false;
  const ProbeResult probed = probe_handle(fresh);
  if (probed.status != IdentityProbeStatus::Regular || !write_stream_handle(fresh, bytes)) {
    // パス経由の DeleteFileW は差し替え競合を起こすため、新規作成したハンドル自身へ削除属性を付与する（P3-03）。
    FILE_DISPOSITION_INFO disp{};
    disp.DeleteFile = TRUE;
    (void)SetFileInformationByHandle(fresh, FileDispositionInfo, &disp, sizeof(disp));
    CloseHandle(fresh);
    return false;
  }
  CloseHandle(fresh);
  identity_ = probed.identity;
  recreated = true;
  return true;
}

bool WriteTargetHandle::rebind_matching(const std::filesystem::path& path, const FileIdentity& expected) {
  const HANDLE handle = open_matching_handle(path, expected, FILE_READ_ATTRIBUTES);
  if (handle == INVALID_HANDLE_VALUE) return false;
  CloseHandle(handle);
  identity_ = expected;
  return true;
}

void WriteTargetHandle::discard_created(const std::filesystem::path& path) noexcept {
  close_raw(raw_, open_);
  if (created_new_) {
    created_new_ = false;
    delete_if_created_empty(path, identity_);
  }
}

#else

ReadFileHandle::Opened ReadFileHandle::open(const std::filesystem::path& path) {
  int fd = -1;
  do {
    fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  } while (fd < 0 && errno == EINTR);
  if (fd < 0) {
    const bool missing = errno == ENOENT || errno == ENOTDIR;
    return {missing ? OpenReadStatus::Missing : OpenReadStatus::Denied, nullptr};
  }
  const ProbeResult probed = probe_fd(fd);
  if (probed.status == IdentityProbeStatus::Directory) {
    ::close(fd);
    return {OpenReadStatus::Denied, nullptr};
  }
  if (probed.status == IdentityProbeStatus::Error) {
    ::close(fd);
    return {OpenReadStatus::Error, nullptr};
  }
  const std::optional<FileIdentity> id =
      probed.status == IdentityProbeStatus::Regular ? std::optional<FileIdentity>{probed.identity} : std::nullopt;
  return {OpenReadStatus::Ok, std::make_unique<ReadFileHandle>(PrivateTag{}, static_cast<std::uintptr_t>(fd), id)};
}

ReadResult ReadFileHandle::read_at(std::size_t offset, std::span<char> buffer) const {
  if (!open_) return {ReadStatus::Error, 0};
  if (buffer.empty()) return {ReadStatus::Ok, 0};
  const int fd = to_fd(raw_);
  if (!identity_) {
    const std::size_t step = buffer.size() < kPosixChunk ? buffer.size() : kPosixChunk;
    ssize_t got = 0;
    do {
      got = ::read(fd, buffer.data(), step);
    } while (got < 0 && errno == EINTR);
    if (got < 0) return {ReadStatus::Error, 0};
    if (got == 0) return {ReadStatus::Eof, 0};
    return {ReadStatus::Ok, static_cast<std::size_t>(got)};
  }
  return pread_regular_fd(fd, offset, buffer);
}

WriteTargetHandle::Opened WriteTargetHandle::open(const std::filesystem::path& path) {
  bool created_new = false;
  // O_TRUNC を付けずに開き、同一 fd の fstat・先読み後に ftruncate(fd, 0) で切り詰める。
  const int fd = open_creating_fd(path, O_WRONLY, created_new);
  if (fd < 0) return {OpenWriteStatus::Denied, std::nullopt};
  const ProbeResult probed = probe_fd(fd);
  if (probed.status == IdentityProbeStatus::Directory || probed.status == IdentityProbeStatus::Error) {
    ::close(fd);
    if (created_new) unlink_if_created_empty(path, std::nullopt);
    const auto status = probed.status == IdentityProbeStatus::Error ? OpenWriteStatus::Error : OpenWriteStatus::Denied;
    return {status, std::nullopt};
  }
  const std::optional<FileIdentity> id =
      probed.status == IdentityProbeStatus::Regular ? std::optional<FileIdentity>{probed.identity} : std::nullopt;
  return {OpenWriteStatus::Ok, WriteTargetHandle{static_cast<std::uintptr_t>(fd), id, created_new}};
}

WriteTargetHandle::Opened WriteTargetHandle::open_append(const std::filesystem::path& path) {
  bool created_new = false;
  // FIFO でブロックしないよう O_NONBLOCK で開き、通常ファイル確認後に通常モードへ戻す（P1-10・P1-13）。
  const int fd = open_creating_fd(path, O_RDWR | O_NONBLOCK, created_new);
  if (fd < 0) return {OpenWriteStatus::Denied, std::nullopt};
  const ProbeResult probed = probe_fd(fd);
  if (probed.status != IdentityProbeStatus::Regular) {
    ::close(fd);
    if (created_new) unlink_if_created_empty(path, std::nullopt);
    const auto status = probed.status == IdentityProbeStatus::Error ? OpenWriteStatus::Error : OpenWriteStatus::Denied;
    return {status, std::nullopt};
  }
  const int flags = ::fcntl(fd, F_GETFL);
  if (flags >= 0 && (flags & O_NONBLOCK) != 0) (void)::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
  return {OpenWriteStatus::Ok, WriteTargetHandle{static_cast<std::uintptr_t>(fd), probed.identity, created_new}};
}

ReadResult WriteTargetHandle::read_at(std::size_t offset, std::span<char> buffer) const {
  if (!open_ || !identity_) return {ReadStatus::Error, 0};
  if (buffer.empty()) return {ReadStatus::Ok, 0};
  return pread_regular_fd(to_fd(raw_), offset, buffer);
}

void WriteTargetHandle::finish_append_open() noexcept { created_new_ = false; }

bool WriteTargetHandle::truncate_to_zero() {
  if (!open_) return false;
  // 非通常ファイル（FIFO・/dev/null 等）は切り詰め不要なので成功として扱う。
  if (!identity_) return true;
  const bool ok = ftruncate_fd(to_fd(raw_), 0);
  if (ok) created_new_ = false;
  return ok;
}

bool WriteTargetHandle::write_all(const std::filesystem::path& path, std::string_view bytes) {
  if (!open_ || !identity_) return false;
  const int fd = to_fd(raw_);
  if (fd_replaced_by_dir(fd, path)) return false;
  return pwrite_all_fd(fd, 0, bytes) && ftruncate_fd(fd, bytes.size());
}

bool WriteTargetHandle::write_rest(const std::filesystem::path& path, std::string_view bytes, std::size_t disk_base,
                                   std::size_t on_disk) {
  if (!open_ || !identity_) return false;
  if (disk_base > std::numeric_limits<std::size_t>::max() - on_disk) return false;
  if (disk_base > std::numeric_limits<std::size_t>::max() - bytes.size()) return false;
  const std::size_t file_offset = disk_base + on_disk;
  const std::size_t total_size = disk_base + bytes.size();
  const int fd = to_fd(raw_);
  if (fd_replaced_by_dir(fd, path)) return false;
  struct stat st{};
  if (::fstat(fd, &st) != 0) return false;
  const auto size = st.st_size < 0 ? std::size_t{0} : static_cast<std::size_t>(st.st_size);
  if (disk_base == 0 && size < on_disk) return pwrite_all_fd(fd, 0, bytes) && ftruncate_fd(fd, bytes.size());
  if (!pwrite_all_fd(fd, file_offset, bytes.substr(on_disk))) return false;
  if (size > total_size) return ftruncate_fd(fd, total_size);
  return true;
}

bool WriteTargetHandle::append_bytes(const std::filesystem::path& path, std::string_view bytes, std::size_t on_disk,
                                     bool& recreated) {
  recreated = false;
  if (!open_ || !identity_) return false;
  const int fd = to_fd(raw_);
  struct stat st{};
  if (::fstat(fd, &st) != 0) return false;
  if (st.st_nlink > 0) return append_fd_atomic(fd, bytes.substr(on_disk));
  std::error_code ec;
  const bool exists = std::filesystem::exists(path, ec);
  if (!ec && !exists) {
    // 元の実体が削除済みで同じパスにも別ファイルが無ければ、m5_tail_gone 互換で O_EXCL 新規作成して復元する。
    int fresh = -1;
    do {
      fresh = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    } while (fresh < 0 && errno == EINTR);
    if (fresh < 0) return false;
    const ProbeResult probed = probe_fd(fresh);
    if (probed.status != IdentityProbeStatus::Regular || !append_fd_atomic(fresh, bytes)) {
      const auto created_id =
          probed.status == IdentityProbeStatus::Regular ? std::optional<FileIdentity>{probed.identity}
                                                        : raw_regular_identity_fd(fresh);
      ::close(fresh);
      // 実体 ID が取れれば同一実体のみ削除し（途中書き込み時も掃除）、取れなければ 0B 通常ファイルのみ削除する（P3-03）。
      unlink_if_matching_regular(path, created_id, !created_id.has_value());
      return false;
    }
    close_raw(raw_, open_);
    raw_ = static_cast<std::uintptr_t>(fresh);
    open_ = true;
    identity_ = probed.identity;
    recreated = true;
    return true;
  }
  if (std::filesystem::is_directory(path, ec) && !ec) return false;
  // 別ファイルへ差し替わった場合は、入れ替え先を汚染せず開いている元の実体へ追記する。
  return append_fd_atomic(fd, bytes.substr(on_disk));
}

bool WriteTargetHandle::rebind_matching(const std::filesystem::path& path, const FileIdentity& expected) {
  int fd = -1;
  do {
    fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
  } while (fd < 0 && errno == EINTR);
  if (fd < 0) return false;
  const ProbeResult probed = probe_fd(fd);
  if (probed.status != IdentityProbeStatus::Regular || probed.identity != expected) {
    ::close(fd);
    return false;
  }
  const int flags = ::fcntl(fd, F_GETFL);
  if (flags >= 0 && (flags & O_NONBLOCK) != 0) (void)::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
  close_raw(raw_, open_);
  raw_ = static_cast<std::uintptr_t>(fd);
  open_ = true;
  identity_ = expected;
  return true;
}

void WriteTargetHandle::discard_created(const std::filesystem::path& path) noexcept {
  bool nonempty = false;
  if (open_) {
    struct stat st{};
    if (::fstat(to_fd(raw_), &st) == 0 && st.st_size != 0) nonempty = true;
  }
  close_raw(raw_, open_);
  if (created_new_) {
    created_new_ = false;
    if (!nonempty) unlink_if_created_empty(path, identity_);
  }
}

#endif

}  // namespace mosa
