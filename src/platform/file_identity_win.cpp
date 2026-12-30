// ハンドル単位のファイル実体識別・読み取り・切り詰め・書き戻し（Windows 実装）。
// 800 行上限を守るため file_identity.cpp から分けた。OS 分岐は src/platform/ だけに置く。
#include "file_identity_internal.hpp"

#if defined(_WIN32)

#include <bit>
#include <cstring>
#include <limits>
#include <string>
#include <system_error>
#include <windows.h>

namespace mosa {

namespace {

using file_identity_detail::ProbeResult;
using file_identity_detail::run_probe_hook;

constexpr DWORD kWinShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

HANDLE to_handle(std::uintptr_t raw) noexcept { return std::bit_cast<HANDLE>(raw); }
std::uintptr_t from_handle(HANDLE handle) noexcept { return std::bit_cast<std::uintptr_t>(handle); }

// windows.h の min/max マクロ展開を避けつつ std::size_t を DWORD 上限へ丸める（P1-07）。
DWORD clamp_dword(std::size_t count) noexcept {
  constexpr std::size_t limit = static_cast<std::size_t>((std::numeric_limits<DWORD>::max)());
  return static_cast<DWORD>(count < limit ? count : limit);
}

// フックを経由せず開いた HANDLE 自身から通常・非通常・ディレクトリ・失敗の 4 状態を区別する（P1-03・P1-09）。
ProbeResult probe_handle_raw(HANDLE handle) noexcept {
  SetLastError(NO_ERROR);
  const DWORD type = GetFileType(handle);
  if (type == FILE_TYPE_UNKNOWN && GetLastError() != NO_ERROR) return {IdentityProbeStatus::Error, {}};
  if (type != FILE_TYPE_DISK) return {IdentityProbeStatus::NonRegular, {}};
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(handle, &info)) return {IdentityProbeStatus::Error, {}};
  if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return {IdentityProbeStatus::Directory, {}};
#if defined(_WIN32_WINNT) && _WIN32_WINNT >= 0x0602
  FILE_ID_INFO id_info{};
  if (GetFileInformationByHandleEx(handle, FileIdInfo, &id_info, sizeof(id_info))) {
    FileIdentity out;
    out.volume = static_cast<std::uint64_t>(id_info.VolumeSerialNumber);
    std::memcpy(&out.id_low, id_info.FileId.Identifier, sizeof(out.id_low));
    std::memcpy(&out.id_high, id_info.FileId.Identifier + sizeof(out.id_low), sizeof(out.id_high));
    out.extended_id = true;
    return {IdentityProbeStatus::Regular, out};
  }
#endif
  FileIdentity out;
  out.volume = static_cast<std::uint64_t>(info.dwVolumeSerialNumber);
  out.id_low = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) |
               static_cast<std::uint64_t>(info.nFileIndexLow);
  return {IdentityProbeStatus::Regular, out};
}

// フックを経由して開いた HANDLE を検査する。テストから強制 Error を注入する経路。
ProbeResult probe_handle(HANDLE handle) {
  if (const auto forced = run_probe_hook()) return *forced;
  return probe_handle_raw(handle);
}

// フックを経由せず開いている HANDLE 自身の実体 ID を取得する（失敗時の同一実体クリーンアップ用、P3-03）。
std::optional<FileIdentity> raw_regular_identity_win(HANDLE handle) noexcept {
  const ProbeResult probed = probe_handle_raw(handle);
  return probed.status == IdentityProbeStatus::Regular ? std::optional<FileIdentity>{probed.identity} : std::nullopt;
}

bool write_stream_handle(HANDLE handle, std::string_view data, std::size_t& written) {
  written = 0;
  while (written < data.size()) {
    const DWORD chunk = clamp_dword(data.size() - written);
    DWORD put = 0;
    if (!WriteFile(handle, data.data() + written, chunk, &put, nullptr) || put == 0) return false;
    written += static_cast<std::size_t>(put);
  }
  return true;
}

bool write_stream_handle_all(HANDLE handle, std::string_view data) {
  std::size_t written = 0;
  return write_stream_handle(handle, data, written);
}

// 追記前後のファイルサイズを確認し、外部追記等が挟まらず disk_base + on_disk から連続しているかを判定する。
bool append_handle_checked(HANDLE handle, std::string_view rest, std::size_t expected_before,
                           std::size_t expected_after, bool& contiguous) {
  if (rest.empty()) {
    contiguous = true;
    return true;
  }
  LARGE_INTEGER before_li{};
  const bool before_matches = GetFileSizeEx(handle, &before_li) != 0 && before_li.QuadPart >= 0 &&
                              static_cast<std::size_t>(before_li.QuadPart) == expected_before;
  if (!write_stream_handle_all(handle, rest)) return false;
  LARGE_INTEGER after_li{};
  contiguous = before_matches && GetFileSizeEx(handle, &after_li) != 0 && after_li.QuadPart >= 0 &&
               static_cast<std::size_t>(after_li.QuadPart) == expected_after;
  return true;
}

bool write_at_handle(HANDLE handle, std::size_t offset, std::string_view data) {
  LARGE_INTEGER pos{};
  pos.QuadPart = static_cast<LONGLONG>(offset);
  if (!SetFilePointerEx(handle, pos, nullptr, FILE_BEGIN)) return false;
  return write_stream_handle_all(handle, data);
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

std::wstring query_final_path(HANDLE handle, DWORD flags) {
  const DWORD need = GetFinalPathNameByHandleW(handle, nullptr, 0, flags);
  if (need == 0) return {};
  std::wstring buf(need, L'\0');
  const DWORD len = GetFinalPathNameByHandleW(handle, buf.data(), need, flags);
  if (len == 0 || len >= need) return {};
  buf.resize(len);
  return buf;
}

std::filesystem::path volume_root_from_final_path(std::wstring_view final_path) {
  if (final_path.empty()) return {};
  constexpr std::wstring_view kUncPrefix = L"\\\\?\\UNC\\";
  if (final_path.starts_with(kUncPrefix)) {
    const std::size_t server_end = final_path.find(L'\\', kUncPrefix.size());
    if (server_end == std::wstring_view::npos) return {};
    const std::size_t share_end = final_path.find(L'\\', server_end + 1);
    std::wstring root{share_end == std::wstring_view::npos ? final_path : final_path.substr(0, share_end + 1)};
    if (!root.ends_with(L'\\')) root.push_back(L'\\');
    return std::filesystem::path{std::move(root)};
  }
  constexpr std::wstring_view kExtPrefix = L"\\\\?\\";
  if (final_path.starts_with(kExtPrefix)) {
    const std::size_t sep = final_path.find(L'\\', kExtPrefix.size());
    if (sep == std::wstring_view::npos) return {};
    return std::filesystem::path{final_path.substr(0, sep + 1)};
  }
  return std::filesystem::path{final_path}.root_path();
}

std::filesystem::path final_volume_root(HANDLE handle) {
  // 親ディレクトリの列挙権限が無い場合でも解決できるよう FILE_NAME_OPENED を優先する。
  std::wstring path = query_final_path(handle, VOLUME_NAME_GUID | FILE_NAME_OPENED);
  if (path.empty()) path = query_final_path(handle, VOLUME_NAME_DOS | FILE_NAME_OPENED);
  if (path.empty()) path = query_final_path(handle, VOLUME_NAME_GUID);
  if (path.empty()) path = query_final_path(handle, VOLUME_NAME_DOS);
  return volume_root_from_final_path(path);
}

bool should_fallback_win_wronly(DWORD err) noexcept {
  return err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION || err == ERROR_INVALID_PARAMETER ||
         err == ERROR_INVALID_FUNCTION;
}

HANDLE open_write_handle_win(const std::filesystem::path& path, bool allow_non_regular, bool& can_read,
                             bool& created_new) {
  can_read = true;
  created_new = false;
  // OPEN_ALWAYS は既存ファイルを切り詰めずに開く。読み戻し可能な権限を優先し、書込専用や非通常デバイスでは書込専用へ戻す（M-13）。
  HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | FILE_READ_ATTRIBUTES, kWinShare, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle != INVALID_HANDLE_VALUE) {
    created_new = GetLastError() != ERROR_ALREADY_EXISTS;
    return handle;
  }
  if (!should_fallback_win_wronly(GetLastError())) return INVALID_HANDLE_VALUE;
  can_read = false;
  handle = CreateFileW(path.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES, kWinShare, nullptr, OPEN_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle != INVALID_HANDLE_VALUE) {
    created_new = GetLastError() != ERROR_ALREADY_EXISTS;
    return handle;
  }
  if (!allow_non_regular) return INVALID_HANDLE_VALUE;
  const DWORD err = GetLastError();
  // 名前付きパイプ（\\.\pipe\...）や一部キャラクタデバイスは OPEN_ALWAYS を拒むため OPEN_EXISTING で再試行する。
  if (err != ERROR_INVALID_PARAMETER && err != ERROR_ACCESS_DENIED && err != ERROR_INVALID_FUNCTION) {
    return INVALID_HANDLE_VALUE;
  }
  handle = CreateFileW(path.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES, kWinShare, nullptr, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED) {
    handle = CreateFileW(path.c_str(), GENERIC_WRITE, kWinShare, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                         nullptr);
  }
  return handle;
}

// 実ボリュームルートがあれば優先して開き、無ければ親ディレクトリが改名・削除されていても同一ボリューム上の既存祖先を hVolumeHint に使う（P2-08・M-13）。
HANDLE open_volume_hint(const std::filesystem::path& path, const std::filesystem::path& volume_root) {
  if (!volume_root.empty()) {
    const HANDLE hint = CreateFileW(volume_root.c_str(), FILE_READ_ATTRIBUTES, kWinShare, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (hint != INVALID_HANDLE_VALUE) return hint;
  }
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
    // テスト用 probe フックが有効な間でも、失敗時の 0B クリーンアップ自身は実体照合を正しく行う。
    const ProbeResult probed = probe_handle_raw(handle);
    ok = probed.status == IdentityProbeStatus::Regular && probed.identity == *expected;
  }
  if (ok) {
    FILE_DISPOSITION_INFO disp{};
    disp.DeleteFile = TRUE;
    (void)SetFileInformationByHandle(handle, FileDispositionInfo, &disp, sizeof(disp));
  }
  CloseHandle(handle);
}

// 新規作成した実体の最終パスをハンドルから直接取得する（L-10）。
// パス再問い合わせの TOCTOU を避け、親の列挙権限が無い環境やドライブ文字無しのマウント先でも実体だけを掃除する。
std::filesystem::path created_target_path(HANDLE handle) {
  if (GetFileType(handle) != FILE_TYPE_DISK) return {};
  std::wstring target = query_final_path(handle, VOLUME_NAME_DOS);
  if (target.empty()) target = query_final_path(handle, VOLUME_NAME_DOS | FILE_NAME_OPENED);
  if (target.empty()) target = query_final_path(handle, VOLUME_NAME_GUID);
  if (target.empty()) target = query_final_path(handle, VOLUME_NAME_GUID | FILE_NAME_OPENED);
  return target.empty() ? std::filesystem::path{} : std::filesystem::path{target};
}

// 改名された同一ボリューム上の実体を、実ボリュームルートまたは既存祖先ディレクトリをヒントに OpenFileById で開き直す（P1-12・P2-08・M-13）。
HANDLE open_by_id_handle(const std::filesystem::path& path, const std::filesystem::path& volume_root,
                         const FileIdentity& expected, DWORD desired_access) {
  const HANDLE hint = open_volume_hint(path, volume_root);
  if (hint == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
  FILE_ID_DESCRIPTOR desc{};
  desc.dwSize = sizeof(desc);
#if defined(_WIN32_WINNT) && _WIN32_WINNT >= 0x0602
  if (expected.extended_id) {
    desc.Type = ExtendedFileIdType;
    std::memcpy(desc.ExtendedFileId.Identifier, &expected.id_low, sizeof(expected.id_low));
    std::memcpy(desc.ExtendedFileId.Identifier + sizeof(expected.id_low), &expected.id_high, sizeof(expected.id_high));
  } else {
    desc.Type = FileIdType;
    desc.FileId.QuadPart = static_cast<LONGLONG>(expected.id_low);
  }
#else
  if (expected.extended_id) {
    CloseHandle(hint);
    return INVALID_HANDLE_VALUE;
  }
  desc.Type = FileIdType;
  desc.FileId.QuadPart = static_cast<LONGLONG>(expected.id_low);
#endif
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

// 元のパスをまず確認し、改名や入れ替えで別ファイルになっていれば OpenFileById で元実体へ書き戻す（P1-04・P1-12・M-13）。
HANDLE open_matching_handle(const std::filesystem::path& path, const std::filesystem::path& volume_root,
                            const FileIdentity& expected, DWORD desired_access) {
  const HANDLE handle = CreateFileW(path.c_str(), desired_access, kWinShare, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle != INVALID_HANDLE_VALUE) {
    const ProbeResult probed = probe_handle(handle);
    if (probed.status == IdentityProbeStatus::Regular && probed.identity == expected) return handle;
    CloseHandle(handle);
  }
  return open_by_id_handle(path, volume_root, expected, desired_access);
}

// 非 verbatim のデバイス・UNC パスは .. によるパイプ迂回も防ぐため GetFullPathNameW で正規化する。
// //?/... は GetFullPathNameW が \\?\... へ誤変換するため除外する。
std::wstring normalize_non_verbatim_win_path(const std::filesystem::path& path) {
  const std::wstring_view raw = path.native();
  if (raw.size() < 2 || !file_identity_detail::is_win_sep(raw[0]) || !file_identity_detail::is_win_sep(raw[1]) ||
      file_identity_detail::is_win_verbatim_prefix(raw) || (raw.size() >= 3 && raw[2] == L'?')) {
    return {};
  }
  const DWORD need = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
  if (need == 0) return {};
  std::wstring buf(need, L'\0');
  const DWORD len = GetFullPathNameW(path.c_str(), need, buf.data(), nullptr);
  if (len == 0 || len >= need) return {};
  buf.resize(len);
  return buf;
}

file_identity_detail::WinPipePath<wchar_t> resolve_win_pipe_path(const std::filesystem::path& path) {
  const std::wstring normalized = normalize_non_verbatim_win_path(path);
  return file_identity_detail::parse_win_pipe_path(normalized.empty() ? std::wstring_view{path.native()}
                                                                      : std::wstring_view{normalized});
}

// 名前付きパイプには GetFileAttributesW を使わず、サーバーへ接続しない WaitNamedPipeW(1ms) で存在だけを判定する。
// 空パイプ名や WaitNamedPipeW 非対応構文（wait_name 空）は即 Denied を返し、NPFS ルートが Missing に化けるのを防ぐ。
OpenReadStatus probe_win_pipe_exists(const file_identity_detail::WinPipePath<wchar_t>& pipe) {
  if (pipe.wait_name.empty()) return OpenReadStatus::Denied;
  if (WaitNamedPipeW(pipe.wait_name.c_str(), 1)) return OpenReadStatus::Ok;
  const DWORD err = GetLastError();
  if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) return OpenReadStatus::Missing;
  if (err == ERROR_SEM_TIMEOUT || err == ERROR_PIPE_BUSY) return OpenReadStatus::Ok;
  return OpenReadStatus::Denied;
}

// GetFileAttributesW がデバイス未対応エラーを返したパス（\\.\NUL・NUL・CON 等）のみ
// 読み取りオープンで実在と非ディレクトリを確認する。名前付きパイプは事前に除外済み。
OpenReadStatus probe_special_read_exists(const std::filesystem::path& path) {
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, kWinShare, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    const DWORD err = GetLastError();
    return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? OpenReadStatus::Missing
                                                                        : OpenReadStatus::Denied;
  }
  BY_HANDLE_FILE_INFORMATION info{};
  const bool is_dir = GetFileType(handle) == FILE_TYPE_DISK && GetFileInformationByHandle(handle, &info) != 0 &&
                      (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  CloseHandle(handle);
  return is_dir ? OpenReadStatus::Denied : OpenReadStatus::Ok;
}

// reposition(true) の read open で待機中の単一インスタンス名前付きパイプへ実接続→即切断しないよう事前判定する。
std::optional<OpenReadStatus> precheck_win_read_regular_only(const std::filesystem::path& path) {
  const auto pipe = resolve_win_pipe_path(path);
  if (!pipe.is_pipe_namespace) return std::nullopt;
  const OpenReadStatus exists = probe_win_pipe_exists(pipe);
  if (exists != OpenReadStatus::Ok) return exists;
  if (const auto forced = run_probe_hook(); forced && forced->status == IdentityProbeStatus::Error) {
    return OpenReadStatus::Error;
  }
  return OpenReadStatus::Denied;
}

// reposition(true) の write / append open で名前付きパイプ（UNC 含む）へ誤接続しないよう事前拒否する。
std::optional<OpenWriteStatus> precheck_win_write_regular_only(const std::filesystem::path& path) {
  const auto pipe = resolve_win_pipe_path(path);
  if (!pipe.is_pipe_namespace) return std::nullopt;
  if (probe_win_pipe_exists(pipe) == OpenReadStatus::Ok) {
    if (const auto forced = run_probe_hook(); forced && forced->status == IdentityProbeStatus::Error) {
      return OpenWriteStatus::Error;
    }
  }
  return OpenWriteStatus::Denied;
}

}  // namespace

namespace file_identity_detail {

void close_raw(std::uintptr_t raw, bool& open) noexcept {
  if (!open) return;
  open = false;
  CloseHandle(to_handle(raw));
}

}  // namespace file_identity_detail

OpenReadStatus ReadFileHandle::probe_read_exists(const std::filesystem::path& path) {
  const auto pipe = resolve_win_pipe_path(path);
  if (pipe.is_pipe_namespace) return probe_win_pipe_exists(pipe);
  const DWORD attrs = GetFileAttributesW(path.c_str());
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    const DWORD err = GetLastError();
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) return OpenReadStatus::Missing;
    if (err == ERROR_PIPE_BUSY) return OpenReadStatus::Ok;
    if (err == ERROR_INVALID_FUNCTION || err == ERROR_INVALID_PARAMETER || err == ERROR_NOT_SUPPORTED) {
      return probe_special_read_exists(path);
    }
    return OpenReadStatus::Denied;
  }
  // GetFileAttributesW はリパースポイント自身の属性を返すため、壊れたシンボリックリンク先不在を解決して判定する。
  if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
    const HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, kWinShare, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
      const DWORD err = GetLastError();
      return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? OpenReadStatus::Missing
                                                                          : OpenReadStatus::Denied;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    const bool is_dir =
        GetFileInformationByHandle(handle, &info) != 0 && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    CloseHandle(handle);
    return is_dir ? OpenReadStatus::Denied : OpenReadStatus::Ok;
  }
  return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 ? OpenReadStatus::Denied : OpenReadStatus::Ok;
}

ReadFileHandle::Opened ReadFileHandle::open(const std::filesystem::path& path, bool allow_non_regular) {
  if (!allow_non_regular) {
    if (const auto early = precheck_win_read_regular_only(path)) return {*early, nullptr};
  }
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, kWinShare, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    const DWORD err = GetLastError();
    const bool missing = err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
    return {missing ? OpenReadStatus::Missing : OpenReadStatus::Denied, nullptr};
  }
  const ProbeResult probed = probe_handle(handle);
  if (probed.status == IdentityProbeStatus::Directory ||
      (!allow_non_regular && probed.status == IdentityProbeStatus::NonRegular)) {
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

WriteTargetHandle::Opened WriteTargetHandle::open(const std::filesystem::path& path, bool allow_non_regular) {
  if (!allow_non_regular) {
    if (const auto early = precheck_win_write_regular_only(path)) return {*early, std::nullopt};
  }
  bool can_read = true;
  bool created_new = false;
  const HANDLE handle = open_write_handle_win(path, allow_non_regular, can_read, created_new);
  if (handle == INVALID_HANDLE_VALUE) return {OpenWriteStatus::Denied, std::nullopt};
  std::filesystem::path created_path = created_new ? created_target_path(handle) : std::filesystem::path{};
  const ProbeResult probed = probe_handle(handle);
  if (probed.status == IdentityProbeStatus::Directory || probed.status == IdentityProbeStatus::Error ||
      (!allow_non_regular && probed.status != IdentityProbeStatus::Regular)) {
    // probe フックが失敗を返しても実体 ID が取れるよう CloseHandle 前に取得し、差し替え誤削除を防ぐ（L-10）。
    const auto created_id = created_new ? raw_regular_identity_win(handle) : std::nullopt;
    CloseHandle(handle);
    if (created_new) delete_if_created_empty(created_path.empty() ? path : created_path, created_id);
    const auto status = probed.status == IdentityProbeStatus::Error ? OpenWriteStatus::Error : OpenWriteStatus::Denied;
    return {status, std::nullopt};
  }
  const bool is_regular = probed.status == IdentityProbeStatus::Regular;
  const std::optional<FileIdentity> id = is_regular ? std::optional<FileIdentity>{probed.identity} : std::nullopt;
  std::filesystem::path volume_root = is_regular ? final_volume_root(handle) : std::filesystem::path{};
  // NUL 等の非通常デバイスでは OPEN_ALWAYS が新規作成扱いになるため通常ファイルのみ created_new を保持する。
  return {OpenWriteStatus::Ok,
          WriteTargetHandle{from_handle(handle), id, is_regular && created_new, is_regular && can_read,
                            std::move(volume_root),
                            is_regular && created_new ? std::move(created_path) : std::filesystem::path{}}};
}

WriteTargetHandle::Opened WriteTargetHandle::open_append(const std::filesystem::path& path) {
  if (const auto early = precheck_win_write_regular_only(path)) return {*early, std::nullopt};
  // append は読み書き両用で開き、読み取り専用ファイルは open 時点で拒否する（P1-13）。
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | FILE_READ_ATTRIBUTES, kWinShare,
                                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return {OpenWriteStatus::Denied, std::nullopt};
  const bool created_new = GetLastError() != ERROR_ALREADY_EXISTS;
  std::filesystem::path created_path = created_new ? created_target_path(handle) : std::filesystem::path{};
  const ProbeResult probed = probe_handle(handle);
  if (probed.status != IdentityProbeStatus::Regular) {
    const auto created_id = created_new ? raw_regular_identity_win(handle) : std::nullopt;
    CloseHandle(handle);
    if (created_new) delete_if_created_empty(created_path.empty() ? path : created_path, created_id);
    const auto status = probed.status == IdentityProbeStatus::Error ? OpenWriteStatus::Error : OpenWriteStatus::Denied;
    return {status, std::nullopt};
  }
  return {OpenWriteStatus::Ok,
          WriteTargetHandle{from_handle(handle), probed.identity, created_new, true, final_volume_root(handle),
                            created_new ? std::move(created_path) : std::filesystem::path{}}};
}

ReadResult WriteTargetHandle::read_at(std::size_t offset, std::span<char> buffer) const {
  if (!open_ || !identity_) return {ReadStatus::Error, 0};
  if (buffer.empty()) return {ReadStatus::Ok, 0};
  return read_regular_handle(to_handle(raw_), offset, buffer);
}

bool WriteTargetHandle::read_prefix(const std::filesystem::path& path, std::span<char> buffer) const {
  if (buffer.empty()) return true;
  if (!identity_ || !can_read_prefix_) return false;
  const HANDLE handle = open_matching_handle(path, volume_root_, *identity_, GENERIC_READ | FILE_READ_ATTRIBUTES);
  if (handle == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size_li{};
  bool ok = GetFileSizeEx(handle, &size_li) != 0 && size_li.QuadPart >= 0 &&
            static_cast<std::size_t>(size_li.QuadPart) >= buffer.size();
  if (ok) {
    const ReadResult got = read_regular_handle(handle, 0, buffer);
    ok = got.status == ReadStatus::Ok && got.bytes == buffer.size();
  }
  CloseHandle(handle);
  return ok;
}

bool WriteTargetHandle::write_stream(std::string_view delta, std::size_t& written) {
  written = 0;
  if (!open_ || identity_.has_value()) return false;
  return write_stream_handle(to_handle(raw_), delta, written);
}

void WriteTargetHandle::finish_append_open() noexcept {
  created_new_ = false;
  created_path_.clear();
  file_identity_detail::close_raw(raw_, open_);
}

bool WriteTargetHandle::truncate_to_zero() {
  if (!open_) return false;
  if (!identity_) return true;
  const bool ok = resize_handle(to_handle(raw_), 0);
  if (ok) {
    created_new_ = false;
    created_path_.clear();
    file_identity_detail::close_raw(raw_, open_);
  }
  return ok;
}

bool WriteTargetHandle::write_all(const std::filesystem::path& path, std::string_view bytes) {
  if (!identity_) return false;
  const HANDLE handle = open_matching_handle(path, volume_root_, *identity_, GENERIC_WRITE | FILE_READ_ATTRIBUTES);
  if (handle == INVALID_HANDLE_VALUE) return false;
  const bool ok = write_at_handle(handle, 0, bytes) && resize_handle(handle, bytes.size());
  CloseHandle(handle);
  return ok;
}

bool WriteTargetHandle::write_rest(const std::filesystem::path& path, std::string_view bytes, std::size_t disk_base,
                                   std::size_t on_disk) {
  if (!identity_ || on_disk > bytes.size()) return false;
  if (disk_base > (std::numeric_limits<std::size_t>::max)() - on_disk) return false;
  if (disk_base > (std::numeric_limits<std::size_t>::max)() - bytes.size()) return false;
  const std::size_t file_offset = disk_base + on_disk;
  const std::size_t total_size = disk_base + bytes.size();
  const HANDLE handle = open_matching_handle(path, volume_root_, *identity_, GENERIC_WRITE | FILE_READ_ATTRIBUTES);
  if (handle == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size_li{};
  bool ok = GetFileSizeEx(handle, &size_li) != 0;
  const auto size = size_li.QuadPart < 0 ? std::size_t{0} : static_cast<std::size_t>(size_li.QuadPart);
  if (ok && size < file_offset) {
    // 回収済み先頭が失われた状態で WriteFile するとゼロ埋めされるため失敗させる（BUG-11 レビュー M1）。
    ok = disk_base == 0 && write_at_handle(handle, 0, bytes) && resize_handle(handle, bytes.size());
  } else if (ok) {
    ok = write_at_handle(handle, file_offset, bytes.substr(on_disk));
    if (ok && size > total_size) ok = resize_handle(handle, total_size);
  }
  CloseHandle(handle);
  return ok;
}

bool WriteTargetHandle::append_bytes(const std::filesystem::path& path, std::string_view bytes, std::size_t disk_base,
                                     std::size_t on_disk, bool& recreated, bool& contiguous) {
  recreated = false;
  contiguous = false;
  if (!identity_ || on_disk > bytes.size()) return false;
  if (disk_base > (std::numeric_limits<std::size_t>::max)() - bytes.size()) return false;
  const std::size_t expected_before = disk_base + on_disk;
  const std::size_t expected_after = disk_base + bytes.size();
  constexpr DWORD kAppendAccess = FILE_APPEND_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
  const HANDLE existing = open_matching_handle(path, volume_root_, *identity_, kAppendAccess);
  if (existing != INVALID_HANDLE_VALUE) {
    const bool ok = append_handle_checked(existing, bytes.substr(on_disk), expected_before, expected_after, contiguous);
    CloseHandle(existing);
    return ok;
  }
  // 元の実体が消え、同じパスにリンクも含め何も無ければ m5_tail_gone 互換で再作成する（H-6-1）。
  // symlink_status は非存在時に ec へ ENOENT 相当を入れつつ file_type::not_found を返すため、type で判定する。
  std::error_code ec;
  const auto status = std::filesystem::symlink_status(path, ec);
  if (status.type() != std::filesystem::file_type::not_found) return false;
  // 回収済み先頭が失われている場合は不完全な再作成をせず失敗させる（BUG-11 レビュー M1）。
  if (disk_base > 0) return false;
  // FILE_FLAG_OPEN_REPARSE_POINT で確認後の差し替え時にも壊れたリンク先への新規作成を防ぐ（H-6-1）。
  const HANDLE fresh = CreateFileW(path.c_str(), kAppendAccess | DELETE, kWinShare, nullptr, CREATE_NEW,
                                   FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (fresh == INVALID_HANDLE_VALUE) return false;
  const ProbeResult probed = probe_handle(fresh);
  if (probed.status != IdentityProbeStatus::Regular || !write_stream_handle_all(fresh, bytes)) {
    // パス経由の DeleteFileW は差し替え競合を起こすため、新規作成したハンドル自身へ削除属性を付与する（P3-03）。
    FILE_DISPOSITION_INFO disp{};
    disp.DeleteFile = TRUE;
    (void)SetFileInformationByHandle(fresh, FileDispositionInfo, &disp, sizeof(disp));
    CloseHandle(fresh);
    return false;
  }
  volume_root_ = final_volume_root(fresh);
  CloseHandle(fresh);
  can_read_prefix_ = true;
  identity_ = probed.identity;
  recreated = true;
  contiguous = true;
  return true;
}

bool WriteTargetHandle::rebind_matching(const std::filesystem::path& path, const FileIdentity& expected) {
  const HANDLE handle = open_matching_handle(path, volume_root_, expected, FILE_READ_ATTRIBUTES);
  if (handle == INVALID_HANDLE_VALUE) return false;
  volume_root_ = final_volume_root(handle);
  CloseHandle(handle);
  identity_ = expected;
  return true;
}

void WriteTargetHandle::discard_created(const std::filesystem::path& path) noexcept {
  file_identity_detail::close_raw(raw_, open_);
  const std::filesystem::path target = std::move(created_path_);
  created_path_.clear();
  if (created_new_) {
    created_new_ = false;
    delete_if_created_empty(target.empty() ? path : target, identity_);
  }
}

}  // namespace mosa

#endif
