// 通常ファイルの実体識別子の取得。OS ごとの分岐は src/platform/ だけに置く。
#include "mosa/file_identity.hpp"

#if defined(_WIN32)
#include <cstring>
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace mosa {

#if defined(_WIN32)

namespace {

// 生の HANDLE を漏れなく閉じるための薄い RAII ラッパー。
struct UniqueHandle {
  HANDLE handle = INVALID_HANDLE_VALUE;
  ~UniqueHandle() {
    if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
  }
};

}  // namespace

std::optional<FileIdentity> regular_file_identity(const std::filesystem::path& path) {
  // 属性照会だけなのでアクセス権は 0。全共有を付けて開いた read ストリームや rename と競合させない。
  // FILE_FLAG_OPEN_REPARSE_POINT を付けないことでシンボリックリンクの実体側を見る。
  UniqueHandle file{CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
  if (file.handle == INVALID_HANDLE_VALUE) return std::nullopt;
  // ディスク上の通常ファイル以外（名前付きパイプ・コンソール・デバイス・ディレクトリ）は対象外にする。
  if (GetFileType(file.handle) != FILE_TYPE_DISK) return std::nullopt;
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(file.handle, &info)) return std::nullopt;
  if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return std::nullopt;
  FILE_ID_INFO id_info{};
  if (GetFileInformationByHandleEx(file.handle, FileIdInfo, &id_info, sizeof(id_info))) {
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

std::optional<FileIdentity> regular_file_identity(const std::filesystem::path& path) {
  struct stat st{};
  // lstat ではなく stat を使い、シンボリックリンクが指す実体ファイルを識別する。
  if (stat(path.c_str(), &st) != 0) return std::nullopt;
  // FIFO・ソケット・デバイス・ディレクトリは切り詰め対象の通常ファイルではない。
  if (!S_ISREG(st.st_mode)) return std::nullopt;
  FileIdentity out;
  out.volume = static_cast<std::uint64_t>(st.st_dev);
  out.id_low = static_cast<std::uint64_t>(st.st_ino);
  return out;
}

#endif

}  // namespace mosa
