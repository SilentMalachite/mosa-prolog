// ハンドル単位のファイル実体識別・読み取り・切り詰め・書き戻し。OS ごとの分岐は src/platform/ だけに置く。
#include "mosa/file_identity.hpp"

#include <atomic>
#include <system_error>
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
    return {IdentityProbeStatus::Regular, out};
  }
  FileIdentity out;
  out.volume = static_cast<std::uint64_t>(info.dwVolumeSerialNumber);
  out.id_low = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) |
               static_cast<std::uint64_t>(info.nFileIndexLow);
  return {IdentityProbeStatus::Regular, out};
}

bool write_at_handle(HANDLE handle, std::size_t offset, std::string_view data) {
  LARGE_INTEGER pos{};
  pos.QuadPart = static_cast<LONGLONG>(offset);
  if (!SetFilePointerEx(handle, pos, nullptr, FILE_BEGIN)) return false;
  std::size_t written = 0;
  while (written < data.size()) {
    const DWORD chunk = clamp_dword(data.size() - written);
    DWORD put = 0;
    if (!WriteFile(handle, data.data() + written, chunk, &put, nullptr) || put == 0) return false;
    written += static_cast<std::size_t>(put);
  }
  return true;
}

bool resize_handle(HANDLE handle, std::size_t size) {
  LARGE_INTEGER pos{};
  pos.QuadPart = static_cast<LONGLONG>(size);
  return SetFilePointerEx(handle, pos, nullptr, FILE_BEGIN) != 0 && SetEndOfFile(handle) != 0;
}

// Windows では削除後の同名ディレクトリ作成（check_flush_failure）と競合しないよう保存時に開き直し、
// 開いたハンドル自身の FileIdentity が一致するときだけ書き込みを許可して別ファイル破壊を防ぐ。
HANDLE open_matching_handle(const std::filesystem::path& path, const FileIdentity& expected) {
  // GetFileInformationByHandle / GetFileSizeEx は FILE_READ_ATTRIBUTES を要求するため併用する。
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES, kWinShare, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
  const ProbeResult probed = probe_handle(handle);
  if (probed.status != IdentityProbeStatus::Regular || probed.identity != expected) {
    CloseHandle(handle);
    return INVALID_HANDLE_VALUE;
  }
  return handle;
}

#else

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

bool pwrite_all_fd(int fd, std::size_t offset, std::string_view data) {
  std::size_t written = 0;
  while (written < data.size()) {
    ssize_t put = 0;
    do {
      put = ::pwrite(fd, data.data() + written, data.size() - written, static_cast<off_t>(offset + written));
    } while (put < 0 && errno == EINTR);
    if (put <= 0) return false;
    written += static_cast<std::size_t>(put);
  }
  return true;
}

bool ftruncate_fd(int fd, std::size_t size) {
  int rc = 0;
  do {
    rc = ::ftruncate(fd, static_cast<off_t>(size));
  } while (rc != 0 && errno == EINTR);
  return rc == 0;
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

WriteTargetHandle::Opened WriteTargetHandle::open(const std::filesystem::path& path) {
  // OPEN_ALWAYS は既存ファイルを切り詰めずに開く。先読み完了後に truncate_to_zero() で同一ハンドルを切り詰める。
  // GetFileInformationByHandle / FileIdInfo 取得のため FILE_READ_ATTRIBUTES を併用する。
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES, kWinShare, nullptr,
                                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return {OpenWriteStatus::Denied, std::nullopt};
  const ProbeResult probed = probe_handle(handle);
  if (probed.status == IdentityProbeStatus::Directory) {
    CloseHandle(handle);
    return {OpenWriteStatus::Denied, std::nullopt};
  }
  if (probed.status == IdentityProbeStatus::Error) {
    CloseHandle(handle);
    return {OpenWriteStatus::Error, std::nullopt};
  }
  const std::optional<FileIdentity> id =
      probed.status == IdentityProbeStatus::Regular ? std::optional<FileIdentity>{probed.identity} : std::nullopt;
  return {OpenWriteStatus::Ok, WriteTargetHandle{from_handle(handle), id}};
}

bool WriteTargetHandle::truncate_to_zero() {
  if (!open_) return false;
  if (!identity_) return true;
  const bool ok = resize_handle(to_handle(raw_), 0);
  if (ok) close_raw(raw_, open_);
  return ok;
}

bool WriteTargetHandle::write_all(const std::filesystem::path& path, std::string_view bytes) {
  if (!identity_) return false;
  const HANDLE handle = open_matching_handle(path, *identity_);
  if (handle == INVALID_HANDLE_VALUE) return false;
  const bool ok = write_at_handle(handle, 0, bytes) && resize_handle(handle, bytes.size());
  CloseHandle(handle);
  return ok;
}

bool WriteTargetHandle::write_rest(const std::filesystem::path& path, std::string_view bytes, std::size_t on_disk) {
  if (!identity_) return false;
  const HANDLE handle = open_matching_handle(path, *identity_);
  if (handle == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size_li{};
  bool ok = GetFileSizeEx(handle, &size_li) != 0;
  const auto size = size_li.QuadPart < 0 ? std::size_t{0} : static_cast<std::size_t>(size_li.QuadPart);
  if (ok && size < on_disk) {
    ok = write_at_handle(handle, 0, bytes) && resize_handle(handle, bytes.size());
  } else if (ok) {
    ok = write_at_handle(handle, on_disk, bytes.substr(on_disk));
    if (ok && size > bytes.size()) ok = resize_handle(handle, bytes.size());
  }
  CloseHandle(handle);
  return ok;
}

std::optional<FileIdentity> probe_regular_identity(const std::filesystem::path& path) {
  const HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, kWinShare, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return std::nullopt;
  const ProbeResult probed = probe_handle(handle);
  CloseHandle(handle);
  if (probed.status != IdentityProbeStatus::Regular) return std::nullopt;
  return probed.identity;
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
    ssize_t got = 0;
    do {
      got = ::read(fd, buffer.data(), buffer.size());
    } while (got < 0 && errno == EINTR);
    if (got < 0) return {ReadStatus::Error, 0};
    if (got == 0) return {ReadStatus::Eof, 0};
    return {ReadStatus::Ok, static_cast<std::size_t>(got)};
  }
  std::size_t total = 0;
  while (total < buffer.size()) {
    ssize_t got = 0;
    do {
      got = ::pread(fd, buffer.data() + total, buffer.size() - total, static_cast<off_t>(offset + total));
    } while (got < 0 && errno == EINTR);
    if (got < 0) return {ReadStatus::Error, total};
    if (got == 0) break;
    total += static_cast<std::size_t>(got);
  }
  return total == 0 ? ReadResult{ReadStatus::Eof, 0} : ReadResult{ReadStatus::Ok, total};
}

WriteTargetHandle::Opened WriteTargetHandle::open(const std::filesystem::path& path) {
  int fd = -1;
  // O_TRUNC を付けずに開き、同一 fd の fstat・先読み後に ftruncate(fd, 0) で切り詰める。
  do {
    fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
  } while (fd < 0 && errno == EINTR);
  if (fd < 0) return {OpenWriteStatus::Denied, std::nullopt};
  const ProbeResult probed = probe_fd(fd);
  if (probed.status == IdentityProbeStatus::Directory) {
    ::close(fd);
    return {OpenWriteStatus::Denied, std::nullopt};
  }
  if (probed.status == IdentityProbeStatus::Error) {
    ::close(fd);
    return {OpenWriteStatus::Error, std::nullopt};
  }
  const std::optional<FileIdentity> id =
      probed.status == IdentityProbeStatus::Regular ? std::optional<FileIdentity>{probed.identity} : std::nullopt;
  return {OpenWriteStatus::Ok, WriteTargetHandle{static_cast<std::uintptr_t>(fd), id}};
}

bool WriteTargetHandle::truncate_to_zero() {
  if (!open_) return false;
  // 非通常ファイル（FIFO・/dev/null 等）は切り詰め不要なので成功として扱う。
  if (!identity_) return true;
  return ftruncate_fd(to_fd(raw_), 0);
}

bool WriteTargetHandle::write_all(const std::filesystem::path& path, std::string_view bytes) {
  if (!open_ || !identity_) return false;
  // 開いた後に同じパスがディレクトリへ変わった場合は書き戻し失敗にする（check_flush_failure 互換）。
  std::error_code code;
  if (std::filesystem::is_directory(path, code) && !code) return false;
  const int fd = to_fd(raw_);
  return pwrite_all_fd(fd, 0, bytes) && ftruncate_fd(fd, bytes.size());
}

bool WriteTargetHandle::write_rest(const std::filesystem::path& path, std::string_view bytes, std::size_t on_disk) {
  if (!open_ || !identity_) return false;
  std::error_code code;
  if (std::filesystem::is_directory(path, code) && !code) return false;
  const int fd = to_fd(raw_);
  struct stat st{};
  if (::fstat(fd, &st) != 0) return false;
  const auto size = st.st_size < 0 ? std::size_t{0} : static_cast<std::size_t>(st.st_size);
  if (size < on_disk) return pwrite_all_fd(fd, 0, bytes) && ftruncate_fd(fd, bytes.size());
  if (!pwrite_all_fd(fd, on_disk, bytes.substr(on_disk))) return false;
  if (size > bytes.size()) return ftruncate_fd(fd, bytes.size());
  return true;
}

std::optional<FileIdentity> probe_regular_identity(const std::filesystem::path& path) {
  int fd = -1;
  do {
    fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  } while (fd < 0 && errno == EINTR);
  if (fd < 0) return std::nullopt;
  const ProbeResult probed = probe_fd(fd);
  ::close(fd);
  if (probed.status != IdentityProbeStatus::Regular) return std::nullopt;
  return probed.identity;
}

#endif

}  // namespace mosa
