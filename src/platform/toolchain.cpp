// C++ コンパイラと CMake の検出（SPEC 第6節「Toolchain handling」、計画 Task 8）。OS の分岐は host_os だけで、
// 残りは HostOs を引数に取る普通のコードにする。Windows の道も macOS でコンパイルされ、文字列処理はテストで引ける。
// 子プロセスは process.cpp の run_process だけで起こす（出力はログファイル経由で読む）。
// テスト: tests/cpp/toolchain_test.cpp
#include "mosa/toolchain.hpp"

#include "../core/utf8.hpp"
#include "mosa/exe_path.hpp"
#include "mosa/path_text.hpp"
#include "mosa/process.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <random>
#include <span>
#include <system_error>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace mosa {

#if defined(_WIN32)
HostOs host_os() { return HostOs::windows; }
#elif defined(__APPLE__)
HostOs host_os() { return HostOs::macos; }
#else
HostOs host_os() { return HostOs::linux; }
#endif

// 実行時ライブラリの置き場所 <OS>-<arch>-<compiler> の arch（計画 Task 10）。綴りは本体の CMakeLists.txt が
// CMAKE_SYSTEM_PROCESSOR から作る物と同じにする。交差コンパイルは目標外なので、mosac 自身の arch でよい。
#if defined(__aarch64__) || defined(_M_ARM64)
std::string_view host_arch() { return "arm64"; }
#elif defined(__x86_64__) || defined(_M_X64)
std::string_view host_arch() { return "x86_64"; }
#else
std::string_view host_arch() { return "unknown"; }
#endif

namespace {

using Environment = std::vector<std::pair<std::string, std::string>>;

bool is_file(const std::filesystem::path& path) {
  std::error_code error;
  return std::filesystem::is_regular_file(path, error) && !error;
}

// POSIX のシェルと同じく、実行できない同名のファイルは選ばず、PATH の次の項目を見る（レビュー M-45）。前は 0644 の
// clang++ が PATH の前にあると、そこで探すのをやめた。Windows は .exe の拡張子で決まるので見ない。
bool executable([[maybe_unused]] const std::filesystem::path& path, HostOs os) {
  if (os == HostOs::windows) return true;
#if defined(_WIN32)
  return true;
#else
  return access(path.c_str(), X_OK) == 0;
#endif
}

// 名前の比べ方は Windows に合わせる（ファイル名も環境変数名も大文字小文字を区別しない）。ASCII だけを畳む。
bool same_name(std::string_view left, std::string_view right) {
  const auto lower = [](char letter) {
    return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
  };
  if (left.size() != right.size()) return false;
  for (std::size_t index = 0; index < left.size(); ++index) {
    if (lower(left[index]) != lower(right[index])) return false;
  }
  return true;
}

// Windows は拡張子が .exe でない名前に .exe を補う（cl や clang-cl-18.1 でも .exe を見つける、L-10）。
// CreateProcessW と同じく、拡張子の無いファイルそのものは起こせないので選ばない。PATHEXT の他の拡張子は要らない。
std::optional<std::filesystem::path> existing(const std::filesystem::path& path, HostOs os) {
  std::filesystem::path found = path;
  if (os == HostOs::windows && !same_name(utf8_from_path(path.extension()), ".exe")) found += ".exe";
  if (!is_file(found) || !executable(found, os)) return std::nullopt;
  // 相対の PATH の項目や --cxx bin/g++ で見つけたものも、作業場所を移して起こすビルドで同じものを指すよう絶対にする。
  std::error_code error;
  const std::filesystem::path absolute = std::filesystem::absolute(found, error);
  return error ? found : absolute;
}

// ディレクトリを含む名前はそのパスだけを見る。素の名前だけを PATH の前から順に探す（シェルと同じ）。
std::optional<std::filesystem::path> resolve_program(std::string_view name, std::span<const std::filesystem::path> dirs,
                                                     HostOs os) {
  if (name.empty()) return std::nullopt;
  const std::filesystem::path program = path_from_utf8(name);
  if (program.has_parent_path()) return existing(program, os);
  for (const std::filesystem::path& dir : dirs) {
    if (auto found = existing(dir / program, os)) return found;
  }
  return std::nullopt;
}

std::vector<std::string_view> default_compilers(HostOs os) {
  switch (os) {
    case HostOs::macos:
      return {"clang++"};
    case HostOs::linux:
      return {"g++", "clang++"};
    case HostOs::windows:
      return {"cl"};
  }
  return {};
}

std::string trimmed(std::string_view line) {
  constexpr std::string_view kSpace = " \t\r\n";
  const auto begin = line.find_first_not_of(kSpace);
  if (begin == std::string_view::npos) return {};
  const auto end = line.find_last_not_of(kSpace);
  return std::string{line.substr(begin, end - begin + 1)};
}

// 行ごとに f を呼ぶ。行末の \r は切る（Windows の出力も同じ道で読む）。
template <typename F>
void each_line(std::string_view text, F&& f) {
  while (!text.empty()) {
    const auto end = text.find('\n');
    std::string_view line = text.substr(0, end);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    f(line);
    if (end == std::string_view::npos) break;
    text.remove_prefix(end + 1);
  }
}

std::string first_nonempty_line(std::string_view text) {
  std::string first;
  each_line(text, [&](std::string_view line) {
    if (first.empty()) first = trimmed(line);
  });
  return first;
}

// make_preferred() で区切りを書き換えずに UTF-8 文字列へ戻す。
// PATH の ;\\server\share を壊さず、MOSA_CXX や CXX の / 指定も診断表示用にそのまま保つため（M-12）。
std::string raw_path_text(const std::filesystem::path& path) {
  const std::u8string bytes = path.u8string();
  std::string text;
  text.reserve(bytes.size());
  for (const char8_t byte : bytes) text.push_back(static_cast<char>(byte));
  return text;
}

}  // namespace

std::filesystem::path default_runtime_dir() {
  const auto self = executable_path();
  return self ? self->parent_path() : std::filesystem::path{};
}

std::optional<NamedCompiler> named_compiler(const ToolchainSearch& search) {
  if (search.cxx_flag) return NamedCompiler{*search.cxx_flag, "--cxx"};
  if (search.mosa_cxx) return NamedCompiler{*search.mosa_cxx, "MOSA_CXX"};
  if (search.cxx_env) return NamedCompiler{*search.cxx_env, "CXX"};
  return std::nullopt;
}

std::optional<Toolchain> find_toolchain_in(const ToolchainSearch& search) {
  Toolchain toolchain;
  // 名前を与えられた最初のものだけを見る。見つからないときに既定へ落ちると、頼んでいないコンパイラでビルドしてしまう。
  std::optional<std::filesystem::path> cxx;
  if (const auto named = named_compiler(search)) {
    cxx = resolve_program(named->program, search.path, search.os);
  } else {
    for (const std::string_view name : default_compilers(search.os)) {
      if ((cxx = resolve_program(name, search.path, search.os))) break;
    }
  }
  if (!cxx) return std::nullopt;
  toolchain.cxx = *cxx;
  toolchain.cmake = resolve_program("cmake", search.path, search.os);
  toolchain.runtime_dir = search.runtime_dir;
  return toolchain;
}

std::vector<std::filesystem::path> split_path_list(std::string_view text, HostOs os) {
  const char separator = os == HostOs::windows ? ';' : ':';
  std::vector<std::filesystem::path> dirs;
  while (true) {
    const auto end = text.find(separator);
    std::string entry = trimmed(text.substr(0, end));
    // Windows の PATH は空白を含む項目を "..." で囲むことがある。
    if (os == HostOs::windows && entry.size() >= 2 && entry.front() == '"' && entry.back() == '"') {
      entry = entry.substr(1, entry.size() - 2);
    }
    // 空の項目（POSIX では作業場所の意味）はわざと捨てる。どこで動かしたかでコンパイラが変わらないように。
    if (!entry.empty()) dirs.push_back(path_from_utf8(entry));
    if (end == std::string_view::npos) break;
    text.remove_prefix(end + 1);
  }
  return dirs;
}

std::optional<std::filesystem::path> parse_vswhere_output(std::string_view text) {
  const std::string first = first_nonempty_line(text);
  if (first.empty()) return std::nullopt;
  return path_from_utf8(first);
}

std::vector<std::pair<std::string, std::string>> parse_set_dump(std::string_view text) {
  Environment env;
  each_line(text, [&](std::string_view line) {
    // =C:=C:\work のような項目はドライブごとの作業場所で、名前ではない。値の中の = は残すので最初の = で切る。
    if (line.empty() || line.front() == '=') return;
    const auto equals = line.find('=');
    if (equals == std::string_view::npos) return;
    env.emplace_back(std::string{line.substr(0, equals)}, std::string{line.substr(equals + 1)});
  });
  return env;
}

// cmd は / を切り替えの印と読み、C:/a/b.bat を命令 C: と引数に分ける（CI run 40890625972 の Windows で vcvarsall の
// set が空になり cl が見つからなかった）。cmd に渡すパスだけは OS の区切りのまま出す。
// 環境変数から作ったパス（TMP=C:/Temp など）は / を含みうるので、写しを make_preferred で OS の区切りにする。
std::string native_path_text(const std::filesystem::path& path) {
  std::filesystem::path native = path;
  native.make_preferred();
  return raw_path_text(native);
}

// cl を引数なしで起こしてファイルに向けると、使い方の行が見出しより先に出る。Microsoft で始まる最初の行を見出しとし、
// 無ければ最初の空でない行。
std::string msvc_banner_line(std::string_view text) {
  std::string banner;
  each_line(text, [&](std::string_view line) {
    if (banner.empty() && trimmed(line).starts_with("Microsoft")) banner = trimmed(line);
  });
  return banner.empty() ? first_nonempty_line(text) : banner;
}

namespace {

struct Captured {
  int code = 0;
  std::string text;
};

// 同時に動く mosac どうしで名前がぶつからないよう、時刻と乱数と回数を混ぜる。
// 一時の場所が取れなければ nullopt。作業場所に相対の名前で書き散らさない。
std::optional<std::filesystem::path> scratch_file(std::string_view extension) {
  static std::atomic<std::uint32_t> counter{0};
  std::error_code error;
  const std::filesystem::path dir = std::filesystem::temp_directory_path(error);
  if (error || dir.empty()) return std::nullopt;
  const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
  const std::string name = "mosac-" + std::to_string(ticks) + "-" + std::to_string(std::random_device{}()) + "-" +
                           std::to_string(counter++) + std::string{extension};
  return dir / name;
}

// run_process は出力をファイルにしか向けられない。そこへ書かせて読み、消す。
std::optional<Captured> capture(std::span<const std::string> argv, const Environment& env = {}) {
  const auto scratch = scratch_file(".log");
  // 名前を先に自分のファイルとして取る。同じ名前のファイルか記号リンクが置かれていれば諦める（レビュー M-41）。
  if (!scratch || !create_private_file(*scratch)) return std::nullopt;
  const std::filesystem::path& log = *scratch;
  const std::optional<int> code = run_process(argv, log, env);
  Captured captured;
  {
    std::ifstream in{log, std::ios::binary};
    captured.text.assign(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
  }
  std::error_code error;
  std::filesystem::remove(log, error);
  if (!code) return std::nullopt;
  captured.code = *code;
  return captured;
}

// gcc と clang は --version の 1 行目。cl は --version を知らず、引数なしで標準エラーに使い方と見出しを出して 0 以外で
// 終わるので、異常終了だけを除き見出しの行（msvc_banner_line）を取る。起こせないか 0 以外で終わる gcc/clang は
// 使えないものとして扱う（macOS の /usr/bin/clang++ は Command Line Tools が無いと案内を出して失敗するだけの殻）。
std::optional<std::string> probe_version(const std::filesystem::path& cxx, const Environment& env) {
  const bool msvc = is_msvc(cxx);
  std::vector<std::string> argv{utf8_from_path(cxx)};
  if (!msvc) argv.emplace_back("--version");
  const auto captured = capture(argv, env);
  if (!captured || exited_abnormally(captured->code) || (!msvc && captured->code != 0)) return std::nullopt;
  std::string line = msvc ? msvc_banner_line(captured->text) : first_nonempty_line(captured->text);
  if (line.empty()) return std::nullopt;
  return line;
}

}  // namespace

bool is_msvc(const std::filesystem::path& cxx) { return same_name(utf8_from_path(cxx.stem()), "cl"); }

bool is_clang_cl(const std::filesystem::path& cxx) {
  std::string name = utf8_from_path(cxx.filename());
  for (char& ch : name) {
    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
  }
  if (name.ends_with(".exe")) name.resize(name.size() - 4);
  if (name == "clang-cl") return true;
  if (!name.starts_with("clang-cl-") || name.size() == 9) return false;
  const std::string_view suffix{name.data() + 9, name.size() - 9};
  const auto is_digit = [](char ch) { return ch >= '0' && ch <= '9'; };
  if (!is_digit(suffix.front()) || !is_digit(suffix.back())) return false;
  if (suffix.find("..") != std::string_view::npos) return false;
  return std::all_of(suffix.begin(), suffix.end(), [&](char ch) { return is_digit(ch) || ch == '.'; });
}

bool uses_msvc_cli(const std::filesystem::path& cxx) { return is_msvc(cxx) || is_clang_cl(cxx); }

// Windows の CMake は -G 省略時に Visual Studio 生成器を選び、-DCMAKE_CXX_COMPILER を無視する（BUG-10A）。
// 非 MSVC や clang-cl では PATH とコンパイラの隣から対応するビルドツールを探して -G を明示する。
std::optional<std::vector<std::string>> runtime_cmake_generator(
    const std::filesystem::path& cxx, HostOs os, std::span<const std::filesystem::path> dirs) {
  if (os != HostOs::windows) return std::vector<std::string>{};
  if (is_msvc(cxx)) {
    return std::vector<std::string>{"-G", "NMake Makefiles", "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded"};
  }
  // PATH 上の別系統ツールより、指定されたコンパイラと同居するビルドツールを優先する。
  std::vector<std::filesystem::path> search_dirs;
  if (cxx.has_parent_path()) search_dirs.push_back(cxx.parent_path());
  search_dirs.insert(search_dirs.end(), dirs.begin(), dirs.end());
  const bool clang_cl = is_clang_cl(cxx);
  const auto with_mt = [&](std::vector<std::string> args) {
    if (clang_cl) args.emplace_back("-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded");
    return args;
  };
  if (const auto ninja = resolve_program("ninja.exe", search_dirs, os)) {
    return with_mt({"-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=" + utf8_from_path(*ninja)});
  }
  if (clang_cl) {
    if (const auto nmake = resolve_program("nmake.exe", search_dirs, os)) {
      return with_mt({"-G", "NMake Makefiles", "-DCMAKE_MAKE_PROGRAM=" + utf8_from_path(*nmake)});
    }
    return std::nullopt;
  }
  for (const std::string_view name : {"mingw32-make.exe", "make.exe"}) {
    if (const auto make = resolve_program(name, search_dirs, os)) {
      return std::vector<std::string>{"-G", "MinGW Makefiles", "-DCMAKE_MAKE_PROGRAM=" + utf8_from_path(*make)};
    }
  }
  return std::nullopt;
}

namespace {

bool same_env_key(std::string_view left, std::string_view right, HostOs os) {
  return os == HostOs::windows ? same_name(left, right) : left == right;
}

std::string env_path_entry(const std::filesystem::path& dir, HostOs os) {
  std::string text = utf8_from_path(dir);
  if (os == HostOs::windows) std::replace(text.begin(), text.end(), '/', '\\');
  return text;
}

std::string normalized_dir_key(const std::filesystem::path& dir, HostOs os) {
  std::string text = utf8_from_path(dir);
  if (os == HostOs::windows) {
    std::replace(text.begin(), text.end(), '\\', '/');
    for (char& ch : text) {
      if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
  }
  while (text.size() > 1 && text.back() == '/' && !(os == HostOs::windows && text.size() == 3 && text[1] == ':')) {
    text.pop_back();
  }
  return text;
}

bool path_starts_with_dir(std::string_view path_value, const std::filesystem::path& dir, HostOs os) {
  const auto entries = split_path_list(path_value, os);
  return !entries.empty() && normalized_dir_key(entries.front(), os) == normalized_dir_key(dir, os);
}

// 別系統の DLL やツールを先に拾わないよう、重複を除いたうえで dir を PATH の先頭へ移す。
std::string move_dir_to_front(std::string_view path_value, const std::filesystem::path& dir, HostOs os) {
  const char sep = os == HostOs::windows ? ';' : ':';
  const std::string wanted = normalized_dir_key(dir, os);
  std::string result = env_path_entry(dir, os);
  while (!path_value.empty()) {
    const auto end = path_value.find(sep);
    const std::string raw = trimmed(path_value.substr(0, end));
    std::string unquoted = raw;
    if (os == HostOs::windows && unquoted.size() >= 2 && unquoted.front() == '"' && unquoted.back() == '"') {
      unquoted = unquoted.substr(1, unquoted.size() - 2);
    }
    if (!unquoted.empty() && normalized_dir_key(path_from_utf8(unquoted), os) != wanted) {
      result += sep;
      result += raw;
    }
    if (end == std::string_view::npos) break;
    path_value.remove_prefix(end + 1);
  }
  return result;
}

}  // namespace

std::vector<std::pair<std::string, std::string>> prepend_path_in_env(
    std::span<const std::pair<std::string, std::string>> env, const std::filesystem::path& dir, HostOs os) {
  Environment out(env.begin(), env.end());
  if (dir.empty()) return out;
  const std::string added = env_path_entry(dir, os);
  for (auto& [key, value] : out) {
    if (!same_env_key(key, "PATH", os)) continue;
    if (!path_starts_with_dir(value, dir, os)) value = move_dir_to_front(value, dir, os);
    return out;
  }
  out.emplace_back("PATH", added);
  return out;
}

std::vector<std::pair<std::string, std::string>> build_process_env(const Toolchain& toolchain) {
  if (host_os() != HostOs::windows || !toolchain.cxx.has_parent_path()) return toolchain.env;
  const std::filesystem::path dir = toolchain.cxx.parent_path();
  if (toolchain.env.empty()) {
    const auto path = environment_path("PATH");
    // utf8_from_path は generic_u8string() で UNC の \\server\share を /server/share に潰すため raw_path_text を使う（M-12）。
    if (path && path_starts_with_dir(raw_path_text(*path), dir, HostOs::windows)) return {};
    return prepend_path_in_env(environment_with({}, {}), dir, HostOs::windows);
  }
  return prepend_path_in_env(toolchain.env, dir, HostOs::windows);
}

// 名指しの cl は vcvarsall を通さない（持ち主の決定 A、2026-10-30）。INCLUDE が無ければ標準ヘッダが見つからず、
// コンパイルの失敗が「内部エラー」に見えるので、その前に開発者用のプロンプトを案内する。
bool needs_developer_prompt(const std::filesystem::path& cxx, bool has_vcvars_env, bool include_set) {
  return is_msvc(cxx) && !has_vcvars_env && !include_set;
}

// cmd は引用の中でも %NAME% を展開し、" は引用を閉じるので、この 2 つを含むパスは .bat に書けない。
// ( ) & は call の行の引用の中なら文字のまま渡り、実際の VS は Program Files (x86) の下にあるので拒まない。
bool cmd_quotable_path(const std::filesystem::path& path) {
  return native_path_text(path).find_first_of("%\"") == std::string::npos;
}

// cmd /c は & ^ ( ) % ! < > | @ を命令や制御として読み、; , = を区切りとして読む（レビュー M-41・L-10）。
bool cmd_safe_script_path(const std::filesystem::path& path) {
  return native_path_text(path).find_first_of("&^()%!<>|;,=@\"") == std::string::npos;
}

// cmd は .bat を OEM の符号ページで読むが、中身は ASCII の命令と vcvarsall のパスだけである。set の出力は
// cmd /u で UTF-16LE にさせて読む（vcvars_environment）。OEM のままだと日本語の TEMP や USERPROFILE が化ける。
// run_process は stdout と stderr を同じ記録に書く。vcvarsall が起こす道具の stderr は自分の符号ページで出るので、
// 奇数のバイトが混じると後の UTF-16 の単位がすべてずれる。2>&1 で捨て、失敗は if errorlevel 1 で見る。
// VsDevCmd.bat が裏で起こす telemetry の powershell は、呼び手から継いだハンドル（mosac の標準出力など）を mosac より
// 長く掴み、出力を向けたファイルを呼び手が書けなくする。VSCMD_SKIP_SENDTELEMETRY=1 で起こさせない。
std::string vcvars_script(const std::filesystem::path& vcvarsall) {
  return "@echo off\r\nset VSCMD_SKIP_SENDTELEMETRY=1\r\ncall \"" + native_path_text(vcvarsall) +
         "\" x64 >nul 2>&1\r\nif errorlevel 1 exit /b 1\r\nset\r\n";
}

// 対になっていないサロゲートは U+FFFD にする。奇数の長さの最後の 1 バイトは捨てる。
std::string utf8_from_utf16le(std::string_view bytes) {
  std::string out;
  const auto unit_at = [&](std::size_t index) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[index])) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[index + 1])) << 8;
  };
  for (std::size_t at = 0; at + 1 < bytes.size(); at += 2) {
    std::uint32_t code = unit_at(at);
    const bool high = code >= 0xD800 && code < 0xDC00;
    const std::uint32_t next = at + 3 < bytes.size() ? unit_at(at + 2) : 0;
    if (high && next >= 0xDC00 && next < 0xE000) {
      code = 0x10000 + ((code - 0xD800) << 10) + (next - 0xDC00);
      at += 2;
    } else if (code >= 0xD800 && code < 0xE000) {
      code = 0xFFFD;
    }
    append_utf8_code(out, static_cast<char32_t>(code));
  }
  return out;
}

namespace {

std::optional<std::string> environment_text(std::string_view name) {
  const auto value = environment_path(name);
  if (!value) return std::nullopt;
  // PATH の ;\\server\share を壊さず、MOSA_CXX / CXX の / 指定も診断表示用に書き換えないため raw_path_text で読む（M-12）。
  return raw_path_text(*value);
}

// set は PATH を Path と書く。
std::string lookup(const Environment& env, std::string_view name) {
  for (const auto& [key, value] : env) {
    if (same_name(key, name)) return value;
  }
  return {};
}

// 素の "cmd" は作業場所の cmd.exe を先に拾いうる。ComSpec、無ければ SystemRoot の下の決まった場所だけを使う。
std::optional<std::filesystem::path> command_shell() {
  if (const auto comspec = environment_path("ComSpec")) return comspec;
  const auto root = environment_path("SystemRoot");
  if (!root) return std::nullopt;
  return *root / "System32" / "cmd.exe";
}

// vcvarsall.bat を呼んだ後の set を取る。cmd の引用の規則は run_process の引用（CommandLineToArgvW の逆）と違い、
// "..." を含む 1 つの命令を渡すと \" に化ける。そこで命令は一時の .bat に書き、cmd にはそのパスだけを渡す。
// cmd に見せるパスは native_path_text（\ のまま）。/ にそろえた形だと cmd が C: で切って命令と読む。
// set の出力は cmd /u で UTF-16LE にし、utf8_from_utf16le で読む。x64 は固定である。
std::optional<Environment> vcvars_environment(const std::filesystem::path& vcvarsall) {
  // 書けないパスなら一時のパスと同じく諦め、呼び手は今の PATH を見る。
  if (!is_file(vcvarsall) || !cmd_quotable_path(vcvarsall)) return std::nullopt;
  const auto scratch = scratch_file(".bat");
  // 名前は capture と同じく先に自分のファイルとして取る（レビュー M-41・L-10）。
  if (!scratch || !cmd_safe_script_path(*scratch)) return std::nullopt;
  if (!create_private_file(*scratch)) return std::nullopt;
  const std::filesystem::path& script = *scratch;
  // 作った一時の .bat は、どこで諦めても消す。前は cmd が無いときと書けなかったときに残した（レビュー R-L14）。
  struct RemoveScript {
    const std::filesystem::path& path;
    explicit RemoveScript(const std::filesystem::path& file) : path(file) {}
    RemoveScript(const RemoveScript&) = delete;
    RemoveScript& operator=(const RemoveScript&) = delete;
    ~RemoveScript() {
      std::error_code error;
      std::filesystem::remove(path, error);
    }
  } remove_script{script};
  const auto shell = command_shell();
  if (!shell) return std::nullopt;
  {
    std::ofstream out{script, std::ios::binary};
    out << vcvars_script(vcvarsall);
    // 閉じるときの書き出しの失敗も見る。前は閉じる前の状態しか見なかった（レビュー R-L14）。
    out.close();
    if (!out) return std::nullopt;
  }
  const std::vector<std::string> argv{native_path_text(*shell), "/d", "/u", "/c", native_path_text(script)};
  const auto dumped = capture(argv);
  if (!dumped || dumped->code != 0) return std::nullopt;
  Environment env = parse_set_dump(utf8_from_utf16le(dumped->text));
  if (lookup(env, "INCLUDE").empty()) return std::nullopt;
  return env;
}

// vswhere は Visual Studio 2017 以降の決まった場所にある。C++ の道具を入れた最新の版の場所を問う。
std::optional<Environment> msvc_environment() {
  const auto program_files = environment_path("ProgramFiles(x86)");
  if (!program_files) return std::nullopt;
  const auto vswhere = *program_files / "Microsoft Visual Studio" / "Installer" / "vswhere.exe";
  if (!is_file(vswhere)) return std::nullopt;
  const std::vector<std::string> argv{utf8_from_path(vswhere), "-latest", "-products", "*", "-requires",
                                      "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property",
                                      "installationPath", "-utf8"};
  const auto listed = capture(argv);
  if (!listed || listed->code != 0) return std::nullopt;
  const auto install = parse_vswhere_output(listed->text);
  if (!install) return std::nullopt;
  return vcvars_environment(*install / "VC" / "Auxiliary" / "Build" / "vcvarsall.bat");
}

}  // namespace

ToolchainSearch host_toolchain_search(const ToolchainQuery& query) {
  ToolchainSearch search;
  search.cxx_flag = query.cxx;
  search.mosa_cxx = environment_text("MOSA_CXX");
  search.cxx_env = environment_text("CXX");
  search.os = host_os();
  if (const auto path = environment_text("PATH")) search.path = split_path_list(*path, search.os);
  search.runtime_dir = default_runtime_dir();
  return search;
}

std::optional<Toolchain> find_toolchain(const ToolchainQuery& query) {
  ToolchainSearch search = host_toolchain_search(query);
  Environment env;
  // Windows の既定だけは vswhere で探し、cl.exe と cmake.exe は vcvarsall を通した後の PATH から引く。
  // vswhere が何も返さなければ今の PATH を見る（開発者用のプロンプトから動かしたとき）。
  if (search.os == HostOs::windows && !named_compiler(search)) {
    if (auto msvc = msvc_environment()) {
      env = std::move(*msvc);
      search.path = split_path_list(lookup(env, "PATH"), search.os);
    }
  }
  auto found = find_toolchain_in(search);
  if (!found) return std::nullopt;
  auto version = probe_version(found->cxx, env);
  if (!version) return std::nullopt;
  found->cxx_version = std::move(*version);
  found->env = std::move(env);
  // mosac build が CMake の版で道を選ぶ（3.25 未満は直接の道、計画 Task 9）。
  if (found->cmake) {
    const std::vector<std::string> argv{utf8_from_path(*found->cmake), "--version"};
    const auto captured = capture(argv, found->env);
    if (captured && captured->code == 0) found->cmake_version = first_nonempty_line(captured->text);
  }
  return found;
}

}
