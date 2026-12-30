// ハンドル単位のファイル実体識別・読み取り・切り詰め・書き戻し（共通部と POSIX 実装）。
// 800 行上限を守るため Windows 実装は file_identity_win.cpp へ分けた。OS 分岐は src/platform/ だけに置く。
#include "file_identity_internal.hpp"

#include <atomic>
#include <limits>
#include <system_error>
#include <utility>

#if !defined(_WIN32)
#include <cerrno>
#include <climits>
#include <ctime>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace mosa {

namespace {

std::atomic<IdentityProbeHook> g_probe_hook{nullptr};

}  // namespace

namespace file_identity_detail {

std::optional<ProbeResult> run_probe_hook() noexcept {
  const IdentityProbeHook hook = g_probe_hook.load(std::memory_order_acquire);
  if (hook == nullptr) return std::nullopt;
  if (const auto forced = hook()) return ProbeResult{*forced, {}};
  return std::nullopt;
}

}  // namespace file_identity_detail

ReadFileHandle::~ReadFileHandle() { file_identity_detail::close_raw(raw_, open_); }

WriteTargetHandle::~WriteTargetHandle() { file_identity_detail::close_raw(raw_, open_); }

WriteTargetHandle::WriteTargetHandle(WriteTargetHandle&& other) noexcept
    : raw_(other.raw_),
      open_(std::exchange(other.open_, false)),
      created_new_(std::exchange(other.created_new_, false)),
      can_read_prefix_(std::exchange(other.can_read_prefix_, false)),
      identity_(other.identity_),
      volume_root_(std::move(other.volume_root_)),
      created_path_(std::move(other.created_path_)) {}

WriteTargetHandle& WriteTargetHandle::operator=(WriteTargetHandle&& other) noexcept {
  if (this == &other) return *this;
  file_identity_detail::close_raw(raw_, open_);
  raw_ = other.raw_;
  open_ = std::exchange(other.open_, false);
  created_new_ = std::exchange(other.created_new_, false);
  can_read_prefix_ = std::exchange(other.can_read_prefix_, false);
  identity_ = other.identity_;
  volume_root_ = std::move(other.volume_root_);
  created_path_ = std::move(other.created_path_);
  return *this;
}

void WriteTargetHandle::close() noexcept { file_identity_detail::close_raw(raw_, open_); }

IdentityProbeHook set_identity_probe_hook(IdentityProbeHook hook) noexcept {
  return g_probe_hook.exchange(hook, std::memory_order_acq_rel);
}

#if !defined(_WIN32)

namespace {

using file_identity_detail::ProbeResult;
using file_identity_detail::run_probe_hook;

// Darwin の read/pread/write/pwrite は 1 回が INT_MAX を超えると EINVAL になるため 64 MiB で分割する（P3-01）。
constexpr std::size_t kPosixChunk = 64 * 1024 * 1024;
// パイプ・FIFO で PIPE_BUF を超える 1 回の write() は、macOS (XNU) 等で途中 EPIPE 時に
// 既に転送したバイト数を返さず -1 を返す。PIPE_BUF 単位の原子的書込なら送出済みバイト数と一致する。
#if defined(PIPE_BUF)
constexpr std::size_t kPipeWriteChunk = static_cast<std::size_t>(PIPE_BUF);
#else
constexpr std::size_t kPipeWriteChunk = 512;
#endif

int to_fd(std::uintptr_t raw) noexcept { return static_cast<int>(raw); }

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

enum class SymlinkTargetKind { Missing, Exists, Error };

struct SymlinkTarget {
  SymlinkTargetKind kind = SymlinkTargetKind::Error;
  std::filesystem::path path;
  int err = 0;
};

// 壊れたシンボリックリンクの最終先を上限 40 段で辿る。新規作成した実体パスを覚えて失敗時の 0B 掃除に使う（L-10）。
SymlinkTarget resolve_symlink_target(const std::filesystem::path& path) {
  std::filesystem::path current = path;
  for (int depth = 0; depth < 40; ++depth) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(current, ec);
    if (status.type() == std::filesystem::file_type::not_found) {
      return {SymlinkTargetKind::Missing, std::move(current), 0};
    }
    if (ec) return {SymlinkTargetKind::Error, {}, ec.value() != 0 ? ec.value() : EIO};
    if (status.type() != std::filesystem::file_type::symlink) {
      return {SymlinkTargetKind::Exists, {}, 0};
    }
    const auto next = std::filesystem::read_symlink(current, ec);
    if (ec || next.empty()) {
      return {SymlinkTargetKind::Error, {}, (ec && ec.value() != 0) ? ec.value() : ENOENT};
    }
    current = next.is_absolute() ? next : current.parent_path() / next;
  }
  return {SymlinkTargetKind::Error, {}, ELOOP};
}

enum class BrokenLinkOpen { Created, Retry, Error };

// 壊れたシンボリックリンクの最終先へ O_CREAT|O_EXCL で作成し、失敗時の errno をローカル破棄を跨いで保持する。
BrokenLinkOpen open_broken_symlink_target(const std::filesystem::path& path, int open_flags, int& fd_out,
                                          std::filesystem::path& created_path, int& err_out) {
  SymlinkTarget resolved = resolve_symlink_target(path);
  if (resolved.kind == SymlinkTargetKind::Error) {
    err_out = resolved.err != 0 ? resolved.err : EIO;
    return BrokenLinkOpen::Error;
  }
  if (resolved.kind == SymlinkTargetKind::Exists) return BrokenLinkOpen::Retry;
  int fd = -1;
  do {
    fd = ::open(resolved.path.c_str(), open_flags | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
  } while (fd < 0 && errno == EINTR);
  if (fd >= 0) {
    fd_out = fd;
    created_path = std::move(resolved.path);
    return BrokenLinkOpen::Created;
  }
  const int saved_errno = errno;
  if (saved_errno == EEXIST) return BrokenLinkOpen::Retry;
  err_out = saved_errno;
  return BrokenLinkOpen::Error;
}

// 既存オープンと O_CREAT|O_EXCL を分け、この呼び出しが新規作成したかを原子的に判別する（P2-06）。
int open_creating_fd(const std::filesystem::path& path, int open_flags, bool& created_new,
                     std::filesystem::path& created_path) {
  created_new = false;
  created_path.clear();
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
    // 壊れたシンボリックリンクは O_CREAT|O_EXCL で EEXIST になるため、最終先へ O_CREAT|O_EXCL で作成する（L-10）。
    std::error_code ec;
    if (std::filesystem::symlink_status(path, ec).type() == std::filesystem::file_type::symlink) {
      int err = 0;
      const BrokenLinkOpen outcome = open_broken_symlink_target(path, open_flags, fd, created_path, err);
      if (outcome == BrokenLinkOpen::Created) {
        created_new = true;
        return fd;
      }
      if (outcome == BrokenLinkOpen::Retry) continue;
      // ローカルの path 破棄後に errno を復元し、呼び出し元の should_fallback_wronly(errno) へ正確に伝える。
      errno = err;
      return -1;
    }
  }
  errno = EEXIST;
  return -1;
}

void clear_nonblock(int fd) noexcept {
  const int flags = ::fcntl(fd, F_GETFL);
  if (flags >= 0 && (flags & O_NONBLOCK) != 0) (void)::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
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

bool write_all_fd(int fd, std::string_view data, std::size_t max_chunk, std::size_t& written) {
  written = 0;
  while (written < data.size()) {
    const std::size_t left = data.size() - written;
    const std::size_t step = left < max_chunk ? left : max_chunk;
    ssize_t put = 0;
    do {
      errno = 0;
      put = ::write(fd, data.data() + written, step);
    } while (put < 0 && errno == EINTR);
    if (put <= 0) return false;
    written += static_cast<std::size_t>(put);
  }
  return true;
}

std::optional<OpenReadStatus> precheck_read_regular_only(const std::filesystem::path& path) {
  struct stat st{};
  if (::stat(path.c_str(), &st) != 0) {
    return (errno == ENOENT || errno == ENOTDIR) ? OpenReadStatus::Missing : OpenReadStatus::Denied;
  }
  if (S_ISREG(st.st_mode)) return std::nullopt;
  if (const auto forced = run_probe_hook(); forced && forced->status == IdentityProbeStatus::Error) {
    return OpenReadStatus::Error;
  }
  return OpenReadStatus::Denied;
}

std::optional<OpenWriteStatus> precheck_write_regular_only(const std::filesystem::path& path) {
  struct stat st{};
  if (::stat(path.c_str(), &st) != 0) return std::nullopt;
  if (S_ISREG(st.st_mode)) return std::nullopt;
  if (const auto forced = run_probe_hook(); forced && forced->status == IdentityProbeStatus::Error) {
    return OpenWriteStatus::Error;
  }
  return OpenWriteStatus::Denied;
}

bool is_fifo_path(const std::filesystem::path& path) noexcept {
  struct stat st{};
  return ::stat(path.c_str(), &st) == 0 && S_ISFIFO(st.st_mode);
}

bool is_fifo_fd(int fd) noexcept {
  struct stat st{};
  return ::fstat(fd, &st) == 0 && S_ISFIFO(st.st_mode);
}

void enable_nosigpipe(int fd) noexcept {
#if defined(F_SETNOSIGPIPE)
  (void)::fcntl(fd, F_SETNOSIGPIPE, 1);
#else
  (void)fd;
#endif
}

// 非通常ファイル書込時の SIGPIPE によるプロセス終了を抑止し、EPIPE を呼び出し元の system_error へ変換する。
bool write_all_nosigpipe(int fd, std::string_view data, std::size_t max_chunk, std::size_t& written) {
#if defined(F_SETNOSIGPIPE)
  return write_all_fd(fd, data, max_chunk, written);
#else
  sigset_t pipe_set;
  sigemptyset(&pipe_set);
  sigaddset(&pipe_set, SIGPIPE);
  sigset_t old_mask;
  const bool masked = ::pthread_sigmask(SIG_BLOCK, &pipe_set, &old_mask) == 0;
  bool was_pending = false;
  if (masked) {
    sigset_t pending;
    sigemptyset(&pending);
    was_pending = ::sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE) == 1;
  }
  const bool ok = write_all_fd(fd, data, max_chunk, written);
  const int saved_errno = errno;
  if (masked) {
    if (!ok && saved_errno == EPIPE && !was_pending) {
      const struct timespec zero{0, 0};
      int rc = 0;
      do {
        rc = ::sigtimedwait(&pipe_set, nullptr, &zero);
      } while (rc < 0 && errno == EINTR);
    }
    (void)::pthread_sigmask(SIG_SETMASK, &old_mask, nullptr);
  }
  errno = saved_errno;
  return ok;
#endif
}

// 共有 fd に O_APPEND を一時付与してカーネル原子的末尾追記を行い、後続の pwrite（write_all）を妨げない。
bool append_fd_atomic(int fd, std::string_view data) {
  if (data.empty()) return true;
  const int flags = ::fcntl(fd, F_GETFL);
  if (flags < 0) return false;
  if ((flags & O_APPEND) == 0 && ::fcntl(fd, F_SETFL, flags | O_APPEND) != 0) return false;
  std::size_t written = 0;
  const bool ok = write_all_fd(fd, data, kPosixChunk, written);
  if ((flags & O_APPEND) == 0) (void)::fcntl(fd, F_SETFL, flags);
  return ok;
}

// 追記前後のファイルサイズを確認し、外部追記等が挟まらず disk_base + on_disk から連続しているかを判定する。
bool append_fd_checked(int fd, std::string_view rest, bool before_matches, std::size_t expected_after,
                       bool& contiguous) {
  if (rest.empty()) {
    contiguous = true;
    return true;
  }
  if (!append_fd_atomic(fd, rest)) return false;
  struct stat after{};
  contiguous = before_matches && ::fstat(fd, &after) == 0 && after.st_size >= 0 &&
               static_cast<std::size_t>(after.st_size) == expected_after;
  return true;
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

bool should_fallback_wronly(int err) noexcept {
  return err == EACCES || err == EPERM || err == ENXIO || err == EOPNOTSUPP || err == EINVAL;
}

// unlink 済み append 先のパスが元実体への追記フォールバックを拒否すべき差し替え先か判定する（H-6-1）。
// lstat 失敗・ディレクトリ・壊れた／循環／解決不能／ディレクトリ先のシンボリックリンクでは false でなく失敗させる。
bool path_rejects_append_fallback(const std::filesystem::path& path, std::filesystem::file_type ltype,
                                  std::error_code lstat_ec) {
  if (lstat_ec || ltype == std::filesystem::file_type::directory) return true;
  if (ltype != std::filesystem::file_type::symlink) return false;
  std::error_code target_ec;
  const auto tstatus = std::filesystem::status(path, target_ec);
  return target_ec || tstatus.type() == std::filesystem::file_type::not_found ||
         tstatus.type() == std::filesystem::file_type::directory;
}

}  // namespace

namespace file_identity_detail {

void close_raw(std::uintptr_t raw, bool& open) noexcept {
  if (!open) return;
  open = false;
  ::close(to_fd(raw));
}

}  // namespace file_identity_detail

OpenReadStatus ReadFileHandle::probe_read_exists(const std::filesystem::path& path) {
  struct stat st{};
  if (::stat(path.c_str(), &st) != 0) {
    return (errno == ENOENT || errno == ENOTDIR) ? OpenReadStatus::Missing : OpenReadStatus::Denied;
  }
  return S_ISDIR(st.st_mode) ? OpenReadStatus::Denied : OpenReadStatus::Ok;
}

ReadFileHandle::Opened ReadFileHandle::open(const std::filesystem::path& path, bool allow_non_regular) {
  if (!allow_non_regular) {
    if (const auto early = precheck_read_regular_only(path)) return {*early, nullptr};
  }
  const int flags = allow_non_regular ? (O_RDONLY | O_CLOEXEC) : (O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  int fd = -1;
  do {
    fd = ::open(path.c_str(), flags);
  } while (fd < 0 && errno == EINTR);
  if (fd < 0) {
    const bool missing = errno == ENOENT || errno == ENOTDIR;
    return {missing ? OpenReadStatus::Missing : OpenReadStatus::Denied, nullptr};
  }
  const ProbeResult probed = probe_fd(fd);
  if (probed.status == IdentityProbeStatus::Directory ||
      (!allow_non_regular && probed.status == IdentityProbeStatus::NonRegular)) {
    ::close(fd);
    return {OpenReadStatus::Denied, nullptr};
  }
  if (probed.status == IdentityProbeStatus::Error) {
    ::close(fd);
    return {OpenReadStatus::Error, nullptr};
  }
  if (!allow_non_regular) clear_nonblock(fd);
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

WriteTargetHandle::Opened WriteTargetHandle::open(const std::filesystem::path& path, bool allow_non_regular) {
  if (!allow_non_regular) {
    if (const auto early = precheck_write_regular_only(path)) return {*early, std::nullopt};
  }
  bool created_new = false;
  std::filesystem::path created_path;
  // FIFO は最初から O_WRONLY で開き、O_RDWR の自己読込による EPIPE 抑止・偽 EOF・満杯デッドロックを防ぐ。
  bool can_read = !allow_non_regular || !is_fifo_path(path);
  const int fallback_flags = allow_non_regular ? O_WRONLY : (O_WRONLY | O_NONBLOCK);
  // 回収済み先頭の読み戻し（BUG-11 レビュー H1/H2）のため通常ファイル等は O_RDWR|O_NONBLOCK を優先し、
  // 書き込み専用ファイルや非通常デバイスで開けないときだけ O_WRONLY へ戻す。
  int fd = open_creating_fd(path, can_read ? (O_RDWR | O_NONBLOCK) : O_WRONLY, created_new, created_path);
  if (fd < 0 && can_read && should_fallback_wronly(errno)) {
    can_read = false;
    fd = open_creating_fd(path, fallback_flags, created_new, created_path);
  }
  if (fd < 0) return {OpenWriteStatus::Denied, std::nullopt};
  // stat と open の間で FIFO へ差し替わった場合も O_WRONLY で開き直す。
  if (allow_non_regular && can_read && is_fifo_fd(fd)) {
    ::close(fd);
    can_read = false;
    created_new = false;
    created_path.clear();
    fd = open_creating_fd(path, O_WRONLY, created_new, created_path);
    if (fd < 0) return {OpenWriteStatus::Denied, std::nullopt};
  }
  const ProbeResult probed = probe_fd(fd);
  if (probed.status == IdentityProbeStatus::Directory || probed.status == IdentityProbeStatus::Error ||
      (!allow_non_regular && probed.status != IdentityProbeStatus::Regular)) {
    // probe フックが失敗を返しても実体 ID が取れるよう close 前に raw_regular_identity_fd で取得する（L-10）。
    const auto created_id = created_new ? raw_regular_identity_fd(fd) : std::nullopt;
    ::close(fd);
    if (created_new) unlink_if_created_empty(created_path.empty() ? path : created_path, created_id);
    const auto status = probed.status == IdentityProbeStatus::Error ? OpenWriteStatus::Error : OpenWriteStatus::Denied;
    return {status, std::nullopt};
  }
  // 通常・非通常を問わず、確認後に O_NONBLOCK を解除して FIFO 等の書込時 EAGAIN を防ぐ（H-2）。
  clear_nonblock(fd);
  const bool is_regular = probed.status == IdentityProbeStatus::Regular;
  if (!is_regular) enable_nosigpipe(fd);
  const std::optional<FileIdentity> id = is_regular ? std::optional<FileIdentity>{probed.identity} : std::nullopt;
  return {OpenWriteStatus::Ok,
          WriteTargetHandle{static_cast<std::uintptr_t>(fd), id, is_regular && created_new, is_regular && can_read,
                            {}, is_regular && created_new ? std::move(created_path) : std::filesystem::path{}}};
}

WriteTargetHandle::Opened WriteTargetHandle::open_append(const std::filesystem::path& path) {
  if (const auto early = precheck_write_regular_only(path)) return {*early, std::nullopt};
  bool created_new = false;
  std::filesystem::path created_path;
  // FIFO でブロックしないよう O_NONBLOCK で開き、通常ファイル確認後に通常モードへ戻す（P1-10・P1-13）。
  const int fd = open_creating_fd(path, O_RDWR | O_NONBLOCK, created_new, created_path);
  if (fd < 0) return {OpenWriteStatus::Denied, std::nullopt};
  const ProbeResult probed = probe_fd(fd);
  if (probed.status != IdentityProbeStatus::Regular) {
    const auto created_id = created_new ? raw_regular_identity_fd(fd) : std::nullopt;
    ::close(fd);
    if (created_new) unlink_if_created_empty(created_path.empty() ? path : created_path, created_id);
    const auto status = probed.status == IdentityProbeStatus::Error ? OpenWriteStatus::Error : OpenWriteStatus::Denied;
    return {status, std::nullopt};
  }
  clear_nonblock(fd);
  return {OpenWriteStatus::Ok,
          WriteTargetHandle{static_cast<std::uintptr_t>(fd), probed.identity, created_new, true, {},
                            created_new ? std::move(created_path) : std::filesystem::path{}}};
}

ReadResult WriteTargetHandle::read_at(std::size_t offset, std::span<char> buffer) const {
  if (!open_ || !identity_) return {ReadStatus::Error, 0};
  if (buffer.empty()) return {ReadStatus::Ok, 0};
  return pread_regular_fd(to_fd(raw_), offset, buffer);
}

bool WriteTargetHandle::read_prefix(const std::filesystem::path& path, std::span<char> buffer) const {
  if (buffer.empty()) return true;
  if (!open_ || !identity_ || !can_read_prefix_) return false;
  const int fd = to_fd(raw_);
  if (fd_replaced_by_dir(fd, path)) return false;
  struct stat st{};
  if (::fstat(fd, &st) != 0) return false;
  if (st.st_size < 0 || static_cast<std::size_t>(st.st_size) < buffer.size()) return false;
  const ReadResult got = pread_regular_fd(fd, 0, buffer);
  return got.status == ReadStatus::Ok && got.bytes == buffer.size();
}

bool WriteTargetHandle::write_stream(std::string_view delta, std::size_t& written) {
  written = 0;
  if (!open_ || identity_.has_value()) return false;
  const int fd = to_fd(raw_);
  const std::size_t max_chunk = is_fifo_fd(fd) ? kPipeWriteChunk : kPosixChunk;
  return write_all_nosigpipe(fd, delta, max_chunk, written);
}

void WriteTargetHandle::finish_append_open() noexcept {
  created_new_ = false;
  created_path_.clear();
}

bool WriteTargetHandle::truncate_to_zero() {
  if (!open_) return false;
  // 非通常ファイル（FIFO・/dev/null 等）は切り詰め不要なので成功として扱う。
  if (!identity_) return true;
  const bool ok = ftruncate_fd(to_fd(raw_), 0);
  if (ok) {
    created_new_ = false;
    created_path_.clear();
  }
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
  if (!open_ || !identity_ || on_disk > bytes.size()) return false;
  if (disk_base > std::numeric_limits<std::size_t>::max() - on_disk) return false;
  if (disk_base > std::numeric_limits<std::size_t>::max() - bytes.size()) return false;
  const std::size_t file_offset = disk_base + on_disk;
  const std::size_t total_size = disk_base + bytes.size();
  const int fd = to_fd(raw_);
  if (fd_replaced_by_dir(fd, path)) return false;
  struct stat st{};
  if (::fstat(fd, &st) != 0) return false;
  const auto size = st.st_size < 0 ? std::size_t{0} : static_cast<std::size_t>(st.st_size);
  if (size < file_offset) {
    // 回収済み先頭が失われた状態で pwrite すると NUL ホールになるため失敗させる（BUG-11 レビュー M1）。
    if (disk_base > 0) return false;
    return pwrite_all_fd(fd, 0, bytes) && ftruncate_fd(fd, bytes.size());
  }
  if (!pwrite_all_fd(fd, file_offset, bytes.substr(on_disk))) return false;
  if (size > total_size) return ftruncate_fd(fd, total_size);
  return true;
}

bool WriteTargetHandle::append_bytes(const std::filesystem::path& path, std::string_view bytes, std::size_t disk_base,
                                     std::size_t on_disk, bool& recreated, bool& contiguous) {
  recreated = false;
  contiguous = false;
  if (!open_ || !identity_ || on_disk > bytes.size()) return false;
  if (disk_base > std::numeric_limits<std::size_t>::max() - bytes.size()) return false;
  const std::size_t expected_before = disk_base + on_disk;
  const std::size_t expected_after = disk_base + bytes.size();
  const int fd = to_fd(raw_);
  struct stat st{};
  if (::fstat(fd, &st) != 0) return false;
  const bool before_matches = st.st_size >= 0 && static_cast<std::size_t>(st.st_size) == expected_before;
  if (st.st_nlink > 0) return append_fd_checked(fd, bytes.substr(on_disk), before_matches, expected_after, contiguous);
  std::error_code lstat_ec;
  const auto lstatus = std::filesystem::symlink_status(path, lstat_ec);
  if (lstatus.type() == std::filesystem::file_type::not_found) {
    // 元の実体が削除済みで回収済み先頭も失われている場合、不完全な再作成はせず失敗させる（BUG-11 レビュー M1）。
    if (disk_base > 0) return false;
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
    file_identity_detail::close_raw(raw_, open_);
    raw_ = static_cast<std::uintptr_t>(fresh);
    open_ = true;
    can_read_prefix_ = true;
    identity_ = probed.identity;
    recreated = true;
    contiguous = true;
    return true;
  }
  if (path_rejects_append_fallback(path, lstatus.type(), lstat_ec)) return false;
  // 別ファイルへ差し替わった場合は、入れ替え先を汚染せず開いている元の実体へ追記する。
  return append_fd_checked(fd, bytes.substr(on_disk), before_matches, expected_after, contiguous);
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
  clear_nonblock(fd);
  file_identity_detail::close_raw(raw_, open_);
  raw_ = static_cast<std::uintptr_t>(fd);
  open_ = true;
  can_read_prefix_ = true;
  identity_ = expected;
  return true;
}

void WriteTargetHandle::discard_created(const std::filesystem::path& path) noexcept {
  bool nonempty = false;
  if (open_) {
    struct stat st{};
    if (::fstat(to_fd(raw_), &st) == 0 && st.st_size != 0) nonempty = true;
  }
  file_identity_detail::close_raw(raw_, open_);
  const std::filesystem::path target = std::move(created_path_);
  created_path_.clear();
  if (created_new_) {
    created_new_ = false;
    if (!nonempty) unlink_if_created_empty(target.empty() ? path : target, identity_);
  }
}

#endif

}  // namespace mosa
