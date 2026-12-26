// ハンドル単位のファイル実体識別・読み取り・切り詰め。OS ごとの分岐は src/platform/ だけに置く。
#include "mosa/file_identity.hpp"

#include <algorithm>
#include <utility>

#if defined(_WIN32)
#include <bit>
#include <cstring>
#include <limits>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace mosa {

namespace {

#if defined(_WIN32)

HANDLE to_handle(std::uintptr_t raw) noexcept { return std::bit_cast<HANDLE>(raw); }
std::uintptr_t from_handle(HANDLE handle) noexcept { return std::bit_cast<std::uintptr_t>(handle); }

void close_raw(std::uintptr_t raw, bool& open) noexcept {
  if (!open) return;
  open = false;
  CloseHandle(to_handle(raw));
}

// 開いた HANDLE 自身から通常ファイルの実体識別子を取る（パス名の再参照を行わず TOCTOU を防ぐ）。
std::optional<FileIdentity> regular_identity_handle(HANDLE handle, bool& is_dir) {
  if (GetFileType(handle) != FILE_TYPE_DISK) return std::nullopt;
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(handle, &info)) return std::nullopt;
  is_dir = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  if (is_dir) return std::nullopt;
  FILE_ID_INFO id_info{};
  if (GetFileInformationByHandleEx(handle, FileIdInfo, &id_info, sizeof(id_info))) {
    FileIdentity out;
    out.volume = static_cast<std::uint64_t>(id_info.VolumeSerialNumber);
    std::memcpy(&out.id_low, id_info.FileId.Identifier, sizeof(out.id_low));
    std::memcpy(&out.id_high, id_info.FileId.Identifier + sizeof(out.id_low), sizeof(out.id_high));
    return out;
  }
  FileIdentity out;
  out.volume = static_cast<std::uint64_t>(info.dwVolumeSerialNumber);
  out.id_low = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) |
               static_cast<std::uint64_t>(info.nFileIndexLow);
  return out;
}

#else

int to_fd(std::uintptr_t raw) noexcept { return static_cast<int>(raw); }

void close_raw(std::uintptr_t raw, bool& open) noexcept {
  if (!open) return;
  open = false;
  ::close(to_fd(raw));
}

// 開いた fd 自身から fstat で通常ファイルの実体識別子を取る（パス差し替えによる TOCTOU を防ぐ）。
std::optional<FileIdentity> regular_identity_fd(int fd, bool& is_dir) {
  struct stat st{};
  if (::fstat(fd, &st) != 0) return std::nullopt;
  is_dir = S_ISDIR(st.st_mode);
  if (!S_ISREG(st.st_mode)) return std::nullopt;
  FileIdentity out;
  out.volume = static_cast<std::uint64_t>(st.st_dev);
  out.id_low = static_cast<std::uint64_t>(st.st_ino);
  return out;
}

#endif

}  // namespace

ReadFileHandle::~ReadFileHandle() { close_raw(raw_, open_); }

WriteTargetHandle::~WriteTargetHandle() { close_raw(raw_, open_); }

WriteTargetHandle::WriteTargetHandle(WriteTargetHandle&& other) noexcept
    : raw_(other.raw_), open_(std::exchange(other.open_, false)), identity_(other.identity_) {}

WriteTargetHandle& WriteTargetHandle::operator=(WriteTargetHandle&& other) noexcept {
  if (this == &other) return *this;
  close_raw(raw_, open_);
  raw_ = other.raw_;
  open_ = std::exchange(other.open_, false);
  identity_ = other.identity_;
  return *this;
}

void WriteTargetHandle::close() noexcept { close_raw(raw_, open_); }

#if defined(_WIN32)

ReadFileHandle::Opened ReadFileHandle::open(const std::filesystem::path& path) {
  constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, kShare, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    const DWORD err = GetLastError();
    const bool missing = err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
    return {missing ? OpenReadStatus::Missing : OpenReadStatus::Denied, nullptr};
  }
  bool is_dir = false;
  const std::optional<FileIdentity> id = regular_identity_handle(handle, is_dir);
  if (is_dir) {
    CloseHandle(handle);
    return {OpenReadStatus::Denied, nullptr};
  }
  return {OpenReadStatus::Ok, std::make_unique<ReadFileHandle>(PrivateTag{}, from_handle(handle), id)};
}

std::size_t ReadFileHandle::read_at(std::size_t offset, std::span<char> buffer) const {
  if (!open_ || buffer.empty()) return 0;
  const HANDLE handle = to_handle(raw_);
  if (!identity_) {
    const DWORD want = static_cast<DWORD>(std::min<std::size_t>(buffer.size(), std::numeric_limits<DWORD>::max()));
    DWORD got = 0;
    return ReadFile(handle, buffer.data(), want, &got, nullptr) ? static_cast<std::size_t>(got) : 0;
  }
  LARGE_INTEGER pos{};
  pos.QuadPart = static_cast<LONGLONG>(offset);
  if (!SetFilePointerEx(handle, pos, nullptr, FILE_BEGIN)) return 0;
  std::size_t total = 0;
  while (total < buffer.size()) {
    const DWORD want =
        static_cast<DWORD>(std::min<std::size_t>(buffer.size() - total, std::numeric_limits<DWORD>::max()));
    DWORD got = 0;
    if (!ReadFile(handle, buffer.data() + total, want, &got, nullptr) || got == 0) break;
    total += static_cast<std::size_t>(got);
  }
  return total;
}

std::optional<WriteTargetHandle> WriteTargetHandle::open(const std::filesystem::path& path) {
  constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
  // OPEN_ALWAYS は既存ファイルを切り詰めずに開く。先読み完了後に truncate_to_zero() で同一ハンドルを切り詰める。
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, kShare, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return std::nullopt;
  bool is_dir = false;
  const std::optional<FileIdentity> id = regular_identity_handle(handle, is_dir);
  if (is_dir) {
    CloseHandle(handle);
    return std::nullopt;
  }
  return WriteTargetHandle{from_handle(handle), id};
}

bool WriteTargetHandle::truncate_to_zero() {
  if (!open_) return false;
  if (!identity_) return true;
  const HANDLE handle = to_handle(raw_);
  LARGE_INTEGER zero{};
  return SetFilePointerEx(handle, zero, nullptr, FILE_BEGIN) != 0 && SetEndOfFile(handle) != 0;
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
  bool is_dir = false;
  const std::optional<FileIdentity> id = regular_identity_fd(fd, is_dir);
  if (is_dir) {
    ::close(fd);
    return {OpenReadStatus::Denied, nullptr};
  }
  return {OpenReadStatus::Ok, std::make_unique<ReadFileHandle>(PrivateTag{}, static_cast<std::uintptr_t>(fd), id)};
}

std::size_t ReadFileHandle::read_at(std::size_t offset, std::span<char> buffer) const {
  if (!open_ || buffer.empty()) return 0;
  const int fd = to_fd(raw_);
  if (!identity_) {
    ssize_t got = 0;
    do {
      got = ::read(fd, buffer.data(), buffer.size());
    } while (got < 0 && errno == EINTR);
    return got > 0 ? static_cast<std::size_t>(got) : 0;
  }
  std::size_t total = 0;
  while (total < buffer.size()) {
    ssize_t got = 0;
    do {
      got = ::pread(fd, buffer.data() + total, buffer.size() - total, static_cast<off_t>(offset + total));
    } while (got < 0 && errno == EINTR);
    if (got <= 0) break;
    total += static_cast<std::size_t>(got);
  }
  return total;
}

std::optional<WriteTargetHandle> WriteTargetHandle::open(const std::filesystem::path& path) {
  int fd = -1;
  // O_TRUNC を付けずに開き、同一 fd の fstat・先読み後に ftruncate(fd, 0) で切り詰める。
  do {
    fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
  } while (fd < 0 && errno == EINTR);
  if (fd < 0) return std::nullopt;
  bool is_dir = false;
  const std::optional<FileIdentity> id = regular_identity_fd(fd, is_dir);
  if (is_dir) {
    ::close(fd);
    return std::nullopt;
  }
  return WriteTargetHandle{static_cast<std::uintptr_t>(fd), id};
}

bool WriteTargetHandle::truncate_to_zero() {
  if (!open_) return false;
  // 非通常ファイル（FIFO・/dev/null 等）は切り詰め不要なので成功として扱う。
  if (!identity_) return true;
  int rc = 0;
  do {
    rc = ::ftruncate(to_fd(raw_), 0);
  } while (rc != 0 && errno == EINTR);
  return rc == 0;
}

#endif

}  // namespace mosa
