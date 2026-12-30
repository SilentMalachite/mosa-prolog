// 子プロセスの起動と待ち合わせ（計画 Task 6、mosatest --bench。環境の受け渡しは Task 9）。OS ごとの分岐はここだけに書く。
// POSIX は posix_spawnp、Windows は CreateProcessW。どちらも PATH から探し、終わるまで待って終了コードを返す。
// 時間はここで測らない。呼び手（src/machine/bench.cpp）が起動から戻りまでを測る。
// 標準入力のファイルと親の環境の写し（environment_with）は mosatest --manual のため（リリース 0.1.0 Task 4）。
#include "mosa/process.hpp"

#include "mosa/char_class.hpp"
#include "mosa/path_text.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#include <cstdlib>
#include <limits>
#if defined(_DEBUG)
#include <crtdbg.h>
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
extern "C" char** environ;
#endif

namespace mosa {

namespace {

using Entry = std::pair<std::string, std::string>;

// "NAME=VALUE" を分ける。Windows の隠れた変数 "=C:=C:\x" は名前が = で始まるので、2 文字目から = を探す。
std::optional<Entry> split_entry(std::string_view text) {
  const std::size_t equals = text.find('=', 1);
  if (text.empty() || equals == std::string_view::npos) return std::nullopt;
  return Entry{std::string{text.substr(0, equals)}, std::string{text.substr(equals + 1)}};
}

// Windows 環境ブロックで無効な空名・単独 '='・2 文字目以降の '='・埋込 NUL を弾く。
// 先頭 '=' の "=C:" 形式はドライブごとの作業場所変数として有効なので許可する。
bool valid_win_env_entry(std::string_view name, std::string_view value) {
  if (name.empty() || name == "=") return false;
  if (name.find('=', 1) != std::string_view::npos) return false;
  return name.find('\0') == std::string_view::npos && value.find('\0') == std::string_view::npos;
}

struct Utf8Unit {
  char32_t code = 0xFFFD;
  unsigned char raw_invalid = 0;
  bool valid = false;
};

// UTF-8 を 1 単位復号する。不正バイト・冗長符号・サロゲート・範囲外は valid=false かつ raw_invalid 保持で返す。
Utf8Unit next_utf8_unit(std::string_view text, std::size_t& at) {
  const auto byte = static_cast<unsigned char>(text[at]);
  auto cont = [&](std::size_t off) {
    return at + off < text.size() && (static_cast<unsigned char>(text[at + off]) & 0xC0) == 0x80;
  };
  if (byte < 0x80) {
    ++at;
    return {byte, 0, true};
  }
  if ((byte & 0xE0) == 0xC0 && cont(1)) {
    const char32_t candidate = (static_cast<char32_t>(byte & 0x1F) << 6) |
                               static_cast<char32_t>(static_cast<unsigned char>(text[at + 1]) & 0x3F);
    if (candidate >= 0x80U) {
      at += 2;
      return {candidate, 0, true};
    }
  } else if ((byte & 0xF0) == 0xE0 && cont(1) && cont(2)) {
    const char32_t candidate = (static_cast<char32_t>(byte & 0x0F) << 12) |
                               (static_cast<char32_t>(static_cast<unsigned char>(text[at + 1]) & 0x3F) << 6) |
                               static_cast<char32_t>(static_cast<unsigned char>(text[at + 2]) & 0x3F);
    if (candidate >= 0x800U && (candidate < 0xD800U || candidate > 0xDFFFU)) {
      at += 3;
      return {candidate, 0, true};
    }
  } else if ((byte & 0xF8) == 0xF0 && cont(1) && cont(2) && cont(3)) {
    const char32_t candidate = (static_cast<char32_t>(byte & 0x07) << 18) |
                               (static_cast<char32_t>(static_cast<unsigned char>(text[at + 1]) & 0x3F) << 12) |
                               (static_cast<char32_t>(static_cast<unsigned char>(text[at + 2]) & 0x3F) << 6) |
                               static_cast<char32_t>(static_cast<unsigned char>(text[at + 3]) & 0x3F);
    if (candidate >= 0x10000U && candidate <= 0x10FFFFU) {
      at += 4;
      return {candidate, 0, true};
    }
  }
  ++at;
  return {0xFFFD, byte, false};
}

void append_codepoint_utf16(char32_t code, std::u16string& out) {
  if (code <= 0xFFFFU) {
    out.push_back(static_cast<char16_t>(code));
    return;
  }
  const char32_t shifted = code - 0x10000U;
  out.push_back(static_cast<char16_t>(0xD800U + (shifted >> 10)));
  out.push_back(static_cast<char16_t>(0xDC00U + (shifted & 0x3FFU)));
}

std::u16string utf16_from_utf8(std::string_view text) {
  std::u16string out;
  out.reserve(text.size());
  std::size_t at = 0;
  while (at < text.size()) append_codepoint_utf16(next_utf8_unit(text, at).code, out);
  return out;
}

bool is_valid_utf8(std::string_view text) {
  std::size_t at = 0;
  while (at < text.size()) {
    if (!next_utf8_unit(text, at).valid) return false;
  }
  return true;
}

// Windows の RtlUpcaseUnicodeChar 相当の単純大文字化（'A'..'Z' < '_' となる）。
char16_t upper_utf16_unit(char16_t unit) {
  if (unit >= 0xD800 && unit <= 0xDFFF) return unit;
  const char32_t upper = simple_upper(static_cast<char32_t>(unit));
  return upper <= 0xFFFFU ? static_cast<char16_t>(upper) : unit;
}

}  // namespace

#if defined(_WIN32)

namespace {

constexpr bool kFoldCase = true;

// CommandLineToArgvW の逆。空白か " を含む引数は " で囲み、" の前と末尾の \ は倍にする。
std::wstring quoted(const std::wstring& arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
  std::wstring out = L"\"";
  std::size_t backslashes = 0;
  for (const wchar_t unit : arg) {
    if (unit == L'\\') {
      ++backslashes;
      continue;
    }
    out.append(unit == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
    backslashes = 0;
    out += unit;
  }
  out.append(backslashes * 2, L'\\');
  return out + L"\"";
}

std::wstring to_wstring(std::u16string_view text) {
  std::wstring out;
  out.reserve(text.size());
  for (const char16_t unit : text) out.push_back(static_cast<wchar_t>(unit));
  return out;
}

// Windows の CreateProcessW（CREATE_UNICODE_ENVIRONMENT）が要求する大文字小文字無視の Unicode 比較（M-12）。
int compare_env_name_win(const std::wstring& left, const std::wstring& right) {
#if defined(_WIN32_WINNT) && _WIN32_WINNT >= 0x0600
  constexpr std::size_t kMaxInt = static_cast<std::size_t>((std::numeric_limits<int>::max)());
  if (left.size() <= kMaxInt && right.size() <= kMaxInt) {
    const int cmp = CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                         static_cast<int>(right.size()), TRUE);
    if (cmp != 0) return cmp == CSTR_LESS_THAN ? -1 : (cmp == CSTR_GREATER_THAN ? 1 : 0);
  }
#endif
  const std::size_t limit = left.size() < right.size() ? left.size() : right.size();
  for (std::size_t index = 0; index < limit; ++index) {
    const char16_t a = upper_utf16_unit(static_cast<char16_t>(left[index]));
    const char16_t b = upper_utf16_unit(static_cast<char16_t>(right[index]));
    if (a != b) return a < b ? -1 : 1;
  }
  if (left.size() != right.size()) return left.size() < right.size() ? -1 : 1;
  return 0;
}

bool same_env_name_u16_fold(std::u16string_view left, std::u16string_view right) {
  return compare_env_name_win(to_wstring(left), to_wstring(right)) == 0;
}

// CreateProcessW の環境の塊。変数名の大文字小文字無視 Unicode 昇順に並べ、重複名を後勝ち統合して NUL 区切りで返す。
std::wstring environment_block(std::span<const std::pair<std::string, std::string>> env) {
  std::vector<std::pair<std::wstring, std::wstring>> items;
  items.reserve(env.size());
  for (const auto& [name, value] : env) {
    if (!valid_win_env_entry(name, value)) continue;
    items.emplace_back(to_wstring(utf16_from_utf8(name)), to_wstring(utf16_from_utf8(value)));
  }
  // 空ブロックも CreateProcessW の終端規約に合わせ 2 個の UTF-16 NUL（4 バイトの 0）で返す。
  if (items.empty()) return std::wstring(2, L'\0');
  // NAME=VALUE 全体で並べると FOO-1 が FOO より前に来るため、必ず変数名だけで比べる（M-12）。
  std::stable_sort(items.begin(), items.end(),
                   [](const auto& a, const auto& b) { return compare_env_name_win(a.first, b.first) < 0; });
  // 直接 env が渡された場合でも大小違いの重複変数を環境ブロックへ残さない（先頭表記を保ち値は後勝ち）。
  std::size_t kept = 0;
  for (std::size_t index = 0; index < items.size(); ++index) {
    if (kept > 0 && compare_env_name_win(items[kept - 1].first, items[index].first) == 0) {
      items[kept - 1].second = std::move(items[index].second);
    } else {
      if (kept != index) items[kept] = std::move(items[index]);
      ++kept;
    }
  }
  items.resize(kept);
  std::wstring block;
  for (const auto& [name, value] : items) {
    block += name;
    block += L'=';
    block += value;
    block += L'\0';
  }
  block += L'\0';
  return block;
}

// 値は native の形のまま UTF-8 にする。utf8_from_path は区切りを / にそろえるので、PATH の \ を変えてしまう。
std::string utf8_native(const std::wstring& wide) {
  const std::u8string bytes = std::filesystem::path{wide}.u8string();
  std::string text;
  text.reserve(bytes.size());
  for (const char8_t byte : bytes) text.push_back(static_cast<char>(byte));
  return text;
}

// GetEnvironmentStringsW の塊は NAME=VALUE の NUL 終わりの並びで、空の項目で終わる。
std::vector<Entry> parent_environment() {
  std::vector<Entry> entries;
  const LPWCH block = GetEnvironmentStringsW();
  if (block == nullptr) return entries;
  for (const wchar_t* cursor = block; *cursor != L'\0';) {
    const std::wstring entry{cursor};
    cursor += entry.size() + 1;
    if (auto split = split_entry(utf8_native(entry))) entries.push_back(std::move(*split));
  }
  FreeEnvironmentStringsW(block);
  return entries;
}

// 子に継がせる取っ手でファイルを開く。開けなければ INVALID_HANDLE_VALUE。
HANDLE inheritable(const std::filesystem::path& path, DWORD access) {
  SECURITY_ATTRIBUTES inherit{};
  inherit.nLength = static_cast<DWORD>(sizeof(inherit));
  inherit.bInheritHandle = TRUE;
  if (access == GENERIC_READ) {
    // 書き込みや共有で開かれている入力ファイルも読めるよう FILE_SHARE_WRITE を併用する。
    return CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
  }
  // CREATE_ALWAYS には FILE_FLAG_OPEN_REPARSE_POINT を併用できない。切り詰める前に同じ取っ手で検査する。
  const HANDLE log = CreateFileW(path.c_str(), access, FILE_SHARE_READ, &inherit, OPEN_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (log == INVALID_HANDLE_VALUE) return log;
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(log, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
      !SetEndOfFile(log)) {
    CloseHandle(log);
    return INVALID_HANDLE_VALUE;
  }
  return log;
}

// NUL デバイスを継承可能で開く。GetFileInformationByHandle や SetEndOfFile は使えないため通常ファイルと分ける。
HANDLE inheritable_nul(DWORD access) {
  SECURITY_ATTRIBUTES inherit{};
  inherit.nLength = static_cast<DWORD>(sizeof(inherit));
  inherit.bInheritHandle = TRUE;
  return CreateFileW(L"NUL", access, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING,
                     FILE_ATTRIBUTE_NORMAL, nullptr);
}

// 親の標準ハンドルが非継承属性や無効ハンドルでも子へ安全に渡せるよう継承可能な複製を作る。失敗時だけ NUL に戻す（M-12）。
HANDLE inherit_std_handle(DWORD std_id, DWORD nul_access) {
  const HANDLE raw = GetStdHandle(std_id);
  if (raw != nullptr && raw != INVALID_HANDLE_VALUE) {
    HANDLE dup = INVALID_HANDLE_VALUE;
    if (DuplicateHandle(GetCurrentProcess(), raw, GetCurrentProcess(), &dup, 0, TRUE, DUPLICATE_SAME_ACCESS) != 0) {
      return dup;
    }
  }
  return inheritable_nul(nul_access);
}

// 子に渡したファイルの取っ手。親の側はどの道で戻っても閉じる。
struct Handles {
  Handles() = default;
  Handles(const Handles&) = delete;
  Handles& operator=(const Handles&) = delete;
  ~Handles() {
    if (output != INVALID_HANDLE_VALUE) CloseHandle(output);
    if (error != INVALID_HANDLE_VALUE) CloseHandle(error);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
  }
  HANDLE output = INVALID_HANDLE_VALUE;
  HANDLE error = INVALID_HANDLE_VALUE;
  HANDLE input = INVALID_HANDLE_VALUE;
};

// log と input を開いて info に載せる。空の側も非継承や NULL の親ハンドルに備えて継承可能に複製して渡す（M-12）。
bool attach(STARTUPINFOW& info, Handles& handles, const std::filesystem::path& log, const std::filesystem::path& input) {
  if (!log.empty()) {
    handles.output = inheritable(log, GENERIC_WRITE);
    if (handles.output == INVALID_HANDLE_VALUE) return false;
  } else {
    handles.output = inherit_std_handle(STD_OUTPUT_HANDLE, GENERIC_WRITE);
    handles.error = inherit_std_handle(STD_ERROR_HANDLE, GENERIC_WRITE);
    if (handles.output == INVALID_HANDLE_VALUE || handles.error == INVALID_HANDLE_VALUE) return false;
  }
  handles.input = input.empty() ? inherit_std_handle(STD_INPUT_HANDLE, GENERIC_READ) : inheritable(input, GENERIC_READ);
  if (handles.input == INVALID_HANDLE_VALUE) return false;
  info.dwFlags = STARTF_USESTDHANDLES;
  info.hStdInput = handles.input;
  info.hStdOutput = handles.output;
  info.hStdError = log.empty() ? handles.error : handles.output;
  return true;
}

std::optional<int> wait_for(PROCESS_INFORMATION& process) {
  WaitForSingleObject(process.hProcess, INFINITE);
  DWORD code = 0;
  const BOOL got = GetExitCodeProcess(process.hProcess, &code);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  if (got == 0) return std::nullopt;
  return static_cast<int>(code);
}

}  // namespace

std::optional<int> run_process(std::span<const std::string> argv, const std::filesystem::path& log,
                               std::span<const std::pair<std::string, std::string>> env,
                               const std::filesystem::path& input) {
  if (argv.empty()) return std::nullopt;
  // 引数は UTF-8 で受ける。path を通すと UTF-16 になる（path_text.hpp と同じ道）。
  std::wstring line;
  for (const std::string& arg : argv) {
    if (!line.empty()) line += L' ';
    line += quoted(path_from_utf8(arg).native());
  }
  STARTUPINFOW info{};
  info.cb = static_cast<DWORD>(sizeof(info));
  Handles handles;
  if (!attach(info, handles, log, input)) return std::nullopt;
  PROCESS_INFORMATION process{};
  std::wstring block = environment_block(env);
  const BOOL started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_UNICODE_ENVIRONMENT,
                                      env.empty() ? nullptr : block.data(), nullptr, &info, &process);
  if (started == 0) return std::nullopt;
  return wait_for(process);
}

// wait_for は DWORD の終了コードをそのまま int にするので、NTSTATUS のエラーは負の値で来る。
bool exited_abnormally(int code) { return static_cast<std::uint32_t>(code) >= 0xC0000000U; }

void prepare_abort_probe() {
  // 意図した std::abort() で WER（WerFault.exe）や Debug CRT のモーダルダイアログが出ないよう既存フラグを保って抑止する。
  SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  _set_abort_behavior(0U, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#if defined(_DEBUG)
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
}

bool exited_by_abort(int code) { return code == 3 || static_cast<std::uint32_t>(code) == 0x40000015U; }

// FILE_FLAG_OPEN_REPARSE_POINT は記号リンクを辿らずリンクそのものを開く（POSIX の O_NOFOLLOW）。付けないと CREATE_NEW は
// 先の無いリンクを辿って先にファイルを作った（CI の windows で見た）。
bool create_private_file(const std::filesystem::path& path) {
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  CloseHandle(handle);
  return true;
}

std::u16string windows_environment_block(std::span<const std::pair<std::string, std::string>> env) {
  const std::wstring block = environment_block(env);
  std::u16string out;
  out.reserve(block.size());
  for (const wchar_t unit : block) out.push_back(static_cast<char16_t>(unit));
  return out;
}

#else

namespace {

constexpr bool kFoldCase = false;

std::vector<Entry> parent_environment() {
  std::vector<Entry> entries;
  for (char** cursor = environ; cursor != nullptr && *cursor != nullptr; ++cursor) {
    if (auto split = split_entry(*cursor)) entries.push_back(std::move(*split));
  }
  return entries;
}

// 標準出力をログに開き、標準エラーもそこへ重ねる。記号リンクは辿らず、作るなら本人だけが読み書きできる形にする
// （レビュー M-41）。一時のログは capture が create_private_file で先に作る。
bool redirect(posix_spawn_file_actions_t& actions, const std::filesystem::path& log) {
  if (posix_spawn_file_actions_addopen(&actions, 1, log.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600) != 0) {
    return false;
  }
  return posix_spawn_file_actions_adddup2(&actions, 1, 2) == 0;
}

// 標準入力をファイルから読ませる。
bool redirect_input(posix_spawn_file_actions_t& actions, const std::filesystem::path& input) {
  return posix_spawn_file_actions_addopen(&actions, 0, input.c_str(), O_RDONLY, 0) == 0;
}

// posix_spawnp は書き込める char* の並びを取る。owned の写しを指す。
std::vector<char*> pointers_to(std::vector<std::string>& owned) {
  std::vector<char*> pointers;
  for (std::string& item : owned) pointers.push_back(item.data());
  pointers.push_back(nullptr);
  return pointers;
}

}  // namespace

std::optional<int> run_process(std::span<const std::string> argv, const std::filesystem::path& log,
                               std::span<const std::pair<std::string, std::string>> env,
                               const std::filesystem::path& input) {
  if (argv.empty()) return std::nullopt;
  std::vector<std::string> owned(argv.begin(), argv.end());
  std::vector<char*> pointers = pointers_to(owned);
  std::vector<std::string> entries;
  for (const auto& [name, value] : env) entries.push_back(name + "=" + value);
  std::vector<char*> env_pointers = pointers_to(entries);
  char** child_env = env.empty() ? environ : env_pointers.data();
  posix_spawn_file_actions_t actions;
  if (posix_spawn_file_actions_init(&actions) != 0) return std::nullopt;
  pid_t pid = 0;
  int spawned = -1;
  if ((log.empty() || redirect(actions, log)) && (input.empty() || redirect_input(actions, input))) {
    spawned = posix_spawnp(&pid, pointers.front(), &actions, nullptr, pointers.data(), child_env);
  }
  posix_spawn_file_actions_destroy(&actions);
  if (spawned != 0) return std::nullopt;
  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) return std::nullopt;
  }
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  // シグナルで死んだ子はシェルと同じく 128 + 番号にする。
  if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
  return std::nullopt;
}

bool exited_abnormally(int code) { return code > 128; }

void prepare_abort_probe() {
  // 意図した std::abort() でコアダンプを書き出さないよう上限を 0 に落とす。
  const rlimit zero{0, 0};
  if (setrlimit(RLIMIT_CORE, &zero) != 0) return;
}

bool exited_by_abort(int code) { return code == 128 + SIGABRT; }

bool create_private_file(const std::filesystem::path& path) {
  const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  close(fd);
  return true;
}

namespace {

int compare_env_name_u16(std::u16string_view left, std::u16string_view right) {
  const std::size_t limit = left.size() < right.size() ? left.size() : right.size();
  for (std::size_t index = 0; index < limit; ++index) {
    const char16_t a = upper_utf16_unit(left[index]);
    const char16_t b = upper_utf16_unit(right[index]);
    if (a != b) return a < b ? -1 : 1;
  }
  if (left.size() != right.size()) return left.size() < right.size() ? -1 : 1;
  return 0;
}

bool same_env_name_u16_fold(std::u16string_view left, std::u16string_view right) {
  return compare_env_name_u16(left, right) == 0;
}

}  // namespace

std::u16string windows_environment_block(std::span<const std::pair<std::string, std::string>> env) {
  std::vector<std::pair<std::u16string, std::u16string>> items;
  items.reserve(env.size());
  for (const auto& [name, value] : env) {
    if (!valid_win_env_entry(name, value)) continue;
    items.emplace_back(utf16_from_utf8(name), utf16_from_utf8(value));
  }
  if (items.empty()) return std::u16string(2, u'\0');
  std::stable_sort(items.begin(), items.end(),
                   [](const auto& a, const auto& b) { return compare_env_name_u16(a.first, b.first) < 0; });
  std::size_t kept = 0;
  for (std::size_t index = 0; index < items.size(); ++index) {
    if (kept > 0 && compare_env_name_u16(items[kept - 1].first, items[index].first) == 0) {
      items[kept - 1].second = std::move(items[index].second);
    } else {
      if (kept != index) items[kept] = std::move(items[index]);
      ++kept;
    }
  }
  items.resize(kept);
  std::u16string block;
  for (const auto& [name, value] : items) {
    block += name;
    block += u'=';
    block += value;
    block += u'\0';
  }
  block += u'\0';
  return block;
}

#endif

namespace {

// 大小無視の名前比較。有効 UTF-8 同士は一括比較し、不正 UTF-8 を含む場合は
// 異なる不正バイトや正当な U+FFFD が U+FFFD へ潰れて衝突しないよう 1 単位ずつ照合する。
bool same_env_name_fold(std::string_view left, std::string_view right) {
  if (is_valid_utf8(left) && is_valid_utf8(right)) {
    return same_env_name_u16_fold(utf16_from_utf8(left), utf16_from_utf8(right));
  }
  std::size_t at_left = 0;
  std::size_t at_right = 0;
  std::u16string unit_left;
  std::u16string unit_right;
  while (at_left < left.size() && at_right < right.size()) {
    const Utf8Unit a = next_utf8_unit(left, at_left);
    const Utf8Unit b = next_utf8_unit(right, at_right);
    if (!a.valid || !b.valid) {
      if (a.valid != b.valid || a.raw_invalid != b.raw_invalid) return false;
      continue;
    }
    unit_left.clear();
    unit_right.clear();
    append_codepoint_utf16(a.code, unit_left);
    append_codepoint_utf16(b.code, unit_right);
    if (!same_env_name_u16_fold(unit_left, unit_right)) return false;
  }
  return at_left == left.size() && at_right == right.size();
}

bool same_name(std::string_view left, std::string_view right, bool fold_case) {
  return fold_case ? same_env_name_fold(left, right) : left == right;
}

}  // namespace

// 親の並びを保ち、set の名前は値だけを差し替える。親に無い set の名前は後ろに足す。
std::vector<std::pair<std::string, std::string>> merge_environment(
    std::span<const std::pair<std::string, std::string>> parent,
    std::span<const std::pair<std::string, std::string>> set, std::span<const std::string> unset, bool fold_case) {
  std::vector<Entry> out;
  out.reserve(parent.size() + set.size());
  std::vector<bool> used(set.size(), false);
  for (const Entry& base : parent) {
    bool removed = false;
    for (const std::string& name : unset) removed = removed || same_name(base.first, name, fold_case);
    if (removed) continue;
    Entry entry = base;
    for (std::size_t index = 0; index < set.size(); ++index) {
      if (!same_name(entry.first, set[index].first, fold_case)) continue;
      entry.second = set[index].second;
      used[index] = true;
    }
    const auto existing = std::find_if(
        out.begin(), out.end(), [&](const Entry& item) { return same_name(item.first, entry.first, fold_case); });
    if (existing != out.end()) {
      existing->second = std::move(entry.second);
    } else {
      out.push_back(std::move(entry));
    }
  }
  for (std::size_t index = 0; index < set.size(); ++index) {
    if (used[index]) continue;
    const auto existing = std::find_if(
        out.begin(), out.end(), [&](const Entry& item) { return same_name(item.first, set[index].first, fold_case); });
    if (existing != out.end()) {
      existing->second = set[index].second;
    } else {
      out.push_back(set[index]);
    }
  }
  return out;
}

std::vector<std::pair<std::string, std::string>> environment_with(
    std::span<const std::pair<std::string, std::string>> set, std::span<const std::string> unset) {
  const auto parent = parent_environment();
  return merge_environment(parent, set, unset, kFoldCase);
}

}
