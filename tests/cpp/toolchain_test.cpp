// ツールチェーンの検出（SPEC 第6節、計画 Task 8）。偽のコンパイラは tests/tmp/toolchain の空ファイルで、
// 探索は find_toolchain_in に PATH と環境を引数で渡して引く。起動しないので、版と Windows の環境はここでは見ない。
#include "harness.hpp"
#include "codegen/build.hpp"
#include "mosa/path_text.hpp"
#include "mosa/process.hpp"
#include "mosa/toolchain.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

const std::filesystem::path kTmp = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "toolchain";

// 前の実行の残りが答えを変えないよう、毎回空にしてから作る。
std::filesystem::path fresh_dir(std::string_view name) {
  const std::filesystem::path dir = kTmp / std::filesystem::path{name};
  std::error_code error;
  std::filesystem::remove_all(dir, error);
  std::filesystem::create_directories(dir);
  return dir;
}

// 見つけてよいコンパイラは実行できるファイルにする（レビュー M-45 から、実行できないファイルは飛ばす）。
void touch(const std::filesystem::path& dir, std::string_view name) {
  const std::filesystem::path file = dir / std::filesystem::path{name};
  std::ofstream{file, std::ios::binary} << "";
  std::error_code error;
  std::filesystem::permissions(file, std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec,
                               std::filesystem::perm_options::add, error);
}

bool picks(const mosa::ToolchainSearch& search, const std::filesystem::path& expected) {
  const auto found = mosa::find_toolchain_in(search);
  return found && found->cxx == expected;
}

void cxx_flag_wins() {
  const auto bin = fresh_dir("bin_flag");
  for (const std::string_view name : {"my-c++", "mosa-c++", "env-c++", "g++", "clang++"}) touch(bin, name);
  mosa::ToolchainSearch search;
  search.cxx_flag = "my-c++";
  search.mosa_cxx = "mosa-c++";
  search.cxx_env = "env-c++";
  search.path = {bin};
  search.os = mosa::HostOs::linux;
  mosa_test::check(picks(search, bin / "my-c++"), "cxx_flag_wins: --cxx before MOSA_CXX and CXX");
  search.cxx_flag = mosa::utf8_from_path(bin / "my-c++");
  search.path = {};
  mosa_test::check(picks(search, bin / "my-c++"), "cxx_flag_wins: a path is used without PATH");
  search.cxx_flag = "no-such-c++";
  search.path = {bin};
  mosa_test::check(!mosa::find_toolchain_in(search), "cxx_flag_wins: a missing --cxx does not fall through");
  // 見つからないときの文面は、名指しされたものとその出どころを named_compiler から取る。
  const auto named = mosa::named_compiler(search);
  mosa_test::check(named && named->program == "no-such-c++" && named->source == "--cxx", "cxx_flag_wins: named --cxx");
  search.cxx_flag.reset();
  mosa_test::check(mosa::named_compiler(search) && mosa::named_compiler(search)->source == "MOSA_CXX",
                   "cxx_flag_wins: named MOSA_CXX next");
  search.mosa_cxx.reset();
  mosa_test::check(mosa::named_compiler(search) && mosa::named_compiler(search)->program == "env-c++" &&
                       mosa::named_compiler(search)->source == "CXX",
                   "cxx_flag_wins: named CXX last");
  search.cxx_env.reset();
  mosa_test::check(!mosa::named_compiler(search), "cxx_flag_wins: nothing named");
}

void mosa_cxx_before_cxx() {
  const auto bin = fresh_dir("bin_env");
  for (const std::string_view name : {"mosa-c++", "env-c++", "g++"}) touch(bin, name);
  mosa::ToolchainSearch search;
  search.mosa_cxx = "mosa-c++";
  search.cxx_env = "env-c++";
  search.path = {bin};
  search.os = mosa::HostOs::linux;
  mosa_test::check(picks(search, bin / "mosa-c++"), "mosa_cxx_before_cxx: MOSA_CXX before CXX");
  search.mosa_cxx.reset();
  mosa_test::check(picks(search, bin / "env-c++"), "mosa_cxx_before_cxx: CXX before the OS default");
  search.cxx_env = "no-such-c++";
  mosa_test::check(!mosa::find_toolchain_in(search), "mosa_cxx_before_cxx: a missing CXX does not fall through");
}

void default_order_linux() {
  // clang++ が PATH の前にあっても、Linux は名前の順（g++ が先）で選ぶ。
  const auto first = fresh_dir("bin_clang");
  const auto second = fresh_dir("bin_gcc");
  touch(first, "clang++");
  touch(first, "cmake");
  touch(second, "g++");
  mosa::ToolchainSearch search;
  search.path = {first, second};
  search.os = mosa::HostOs::linux;
  search.runtime_dir = kTmp / "runtime";
  const auto found = mosa::find_toolchain_in(search);
  mosa_test::check(found && found->cxx == second / "g++", "default_order_linux: g++ before clang++");
  mosa_test::check(found && found->cmake == first / "cmake", "default_order_linux: cmake from PATH");
  mosa_test::check(found && found->runtime_dir == kTmp / "runtime", "default_order_linux: runtime_dir is kept");
  mosa_test::check(found && found->env.empty() && found->cxx_version.empty(), "default_order_linux: nothing run");
  search.path = {first};
  mosa_test::check(picks(search, first / "clang++"), "default_order_linux: clang++ without g++");
  search.os = mosa::HostOs::macos;
  search.path = {second, first};
  mosa_test::check(picks(search, first / "clang++"), "default_order_linux: macOS takes clang++ only");
  search.path = {second};
  mosa_test::check(!mosa::find_toolchain_in(search), "default_order_linux: macOS ignores g++");
  const auto msvc = fresh_dir("bin_msvc");
  touch(msvc, "cl.exe");
  touch(msvc, "cmake.exe");
  search.os = mosa::HostOs::windows;
  search.path = {first, msvc};
  const auto windows = mosa::find_toolchain_in(search);
  mosa_test::check(windows && windows->cxx == msvc / "cl.exe", "default_order_linux: Windows takes cl.exe");
  mosa_test::check(windows && windows->cmake == msvc / "cmake.exe", "default_order_linux: Windows cmake.exe");
}

void nothing_found() {
  const auto empty = fresh_dir("bin_empty");
  touch(empty, "README.md");
  for (const mosa::HostOs os : {mosa::HostOs::macos, mosa::HostOs::linux, mosa::HostOs::windows}) {
    mosa::ToolchainSearch search;
    search.os = os;
    mosa_test::check(!mosa::find_toolchain_in(search), "nothing_found: no PATH");
    search.path = {empty, kTmp / "no_such_dir"};
    mosa_test::check(!mosa::find_toolchain_in(search), "nothing_found: empty and missing directories");
  }
  // CMake は任意。コンパイラだけがあれば見つかったことにする。
  const auto only_cxx = fresh_dir("bin_only_cxx");
  touch(only_cxx, "g++");
  mosa::ToolchainSearch search;
  search.path = {only_cxx};
  const auto found = mosa::find_toolchain_in(search);
  mosa_test::check(found && !found->cmake, "nothing_found: CMake may be absent");
}

// Windows の道の文字列処理。ここでは起動せず、vswhere と set の出力の形だけを確かめる。
void windows_text() {
  const auto dirs =
      mosa::split_path_list("C:\\a;;C:\\Program Files\\b;\"C:\\Program Files\\c\";", mosa::HostOs::windows);
  mosa_test::check(dirs.size() == 3 && dirs[1] == std::filesystem::path{"C:\\Program Files\\b"}, "split ; on Windows");
  mosa_test::check(dirs.size() == 3 && dirs[2] == std::filesystem::path{"C:\\Program Files\\c"},
                   "split strips the quotes around a Windows entry");
  const auto posix = mosa::split_path_list("/usr/bin::/bin", mosa::HostOs::linux);
  mosa_test::check(posix.size() == 2 && posix[0] == std::filesystem::path{"/usr/bin"}, "split : elsewhere");
  const auto install = mosa::parse_vswhere_output("\r\nC:\\VS\\2022\\BuildTools\r\nC:\\VS\\2019\r\n");
  mosa_test::check(install && *install == std::filesystem::path{"C:\\VS\\2022\\BuildTools"}, "vswhere first line");
  mosa_test::check(!mosa::parse_vswhere_output("\r\n  \r\n"), "vswhere found nothing");
  const auto env = mosa::parse_set_dump("=C:=C:\\work\r\nINCLUDE=C:\\a;C:\\b\r\nPath=C:\\x=y\r\nnoequals\r\n");
  mosa_test::check(env.size() == 2, "set dump skips =C: and lines without =");
  mosa_test::check(env.size() == 2 && env[0] == std::pair<std::string, std::string>{"INCLUDE", "C:\\a;C:\\b"},
                   "set dump NAME=VALUE");
  mosa_test::check(env.size() == 2 && env[1].second == "C:\\x=y", "set dump splits at the first =");
  // cmd に渡すパスは OS の区切りのまま（Windows では \）。utf8_from_path は / にそろえる。
  const std::filesystem::path script = std::filesystem::path{"dir"} / "x.bat";
  const std::string expected = mosa::host_os() == mosa::HostOs::windows ? "dir\\x.bat" : "dir/x.bat";
  mosa_test::check(mosa::native_path_text(script) == expected, "native separators for cmd");
  mosa_test::check(mosa::utf8_from_path(script) == "dir/x.bat", "utf8_from_path keeps /");
  // cl の見出しは、ファイルに向けた出力では使い方の行の後ろに来る。
  const std::string_view cl_output =
      "usage: cl [ option... ] filename... [ /link linkoption... ]\r\n"
      "Microsoft (R) C/C++ Optimizing Compiler Version 19.44.35229 for x64\r\n"
      "Copyright (C) Microsoft Corporation.  All rights reserved.\r\n";
  mosa_test::check(mosa::msvc_banner_line(cl_output) == "Microsoft (R) C/C++ Optimizing Compiler Version 19.44.35229 for x64",
                   "cl banner after the usage line");
  mosa_test::check(mosa::msvc_banner_line("\r\nsomething else\r\n") == "something else",
                   "cl banner falls back to the first non-empty line");
}

// 名指しの cl の案内（持ち主の決定 A）と、vcvarsall の .bat、cmd /u の UTF-16LE の読み方。
void windows_msvc_env() {
  mosa_test::check(mosa::is_msvc("cl") && mosa::is_msvc("C:/VS/bin/CL.EXE") && !mosa::is_msvc("clang-cl"), "is_msvc");
  mosa_test::check(mosa::needs_developer_prompt("cl", false, false), "a named cl without INCLUDE needs the prompt");
  mosa_test::check(!mosa::needs_developer_prompt("cl", true, false), "the vcvarsall environment is enough");
  mosa_test::check(!mosa::needs_developer_prompt("cl.exe", false, true), "a Developer Command Prompt sets INCLUDE");
  mosa_test::check(!mosa::needs_developer_prompt("g++", false, false), "other compilers never need it");
  // TMP=C:/Temp のように / で書いたパスも、cmd には OS の区切りで渡す（POSIX では / のまま）。
  const std::filesystem::path slashed = mosa::path_from_utf8("dir/x.bat");
  const std::string native = mosa::host_os() == mosa::HostOs::windows ? "dir\\x.bat" : "dir/x.bat";
  mosa_test::check(mosa::native_path_text(slashed) == native, "native separators for a path written with /");
  const std::string script = mosa::vcvars_script(mosa::path_from_utf8("vc/vcvarsall.bat"));
  const std::string call = mosa::host_os() == mosa::HostOs::windows ? "vc\\vcvarsall.bat" : "vc/vcvarsall.bat";
  mosa_test::check(script == "@echo off\r\nset VSCMD_SKIP_SENDTELEMETRY=1\r\ncall \"" + call +
                                 "\" x64 >nul 2>&1\r\nif errorlevel 1 exit /b 1\r\nset\r\n",
                   "vcvarsall script text");
  // (x86) の & ( ) は引用の中で文字のまま渡るので通し、cmd が展開する % と引用を閉じる " だけを拒む。
  const auto x86 = mosa::path_from_utf8("C:/Program Files (x86)/Microsoft Visual Studio/A&B/vcvarsall.bat");
  mosa_test::check(mosa::cmd_quotable_path(x86), "a vcvarsall path with ( ) & can be quoted for cmd");
  mosa_test::check(!mosa::cmd_quotable_path(mosa::path_from_utf8("C:/VS/%USERNAME%/vcvarsall.bat")),
                   "a vcvarsall path with % is refused");
  mosa_test::check(!mosa::cmd_quotable_path(mosa::path_from_utf8("C:/VS/a\"b/vcvarsall.bat")),
                   "a vcvarsall path with a double quote is refused");
  // 「TEMP=C:\テスト」と 𠀋（サロゲート対）の UTF-16LE。
  const std::string utf16{"T\0=\0C\0:\0\\\0\xc6\x30\xb9\x30\xc8\x30\x40\xd8\x0b\xdc\r\0\n\0", 24};
  mosa_test::check(mosa::utf8_from_utf16le(utf16) == "T=C:\\テスト\xf0\xa0\x80\x8b\r\n", "UTF-16LE to UTF-8");
  mosa_test::check(mosa::utf8_from_utf16le(std::string{"\x00\xd8" "A\0", 4}) == "\xef\xbf\xbd" "A", "lone surrogate");
  mosa_test::check(mosa::utf8_from_utf16le(std::string{"A\0B", 3}) == "A", "odd trailing byte");
  const auto env = mosa::parse_set_dump(mosa::utf8_from_utf16le(utf16));
  mosa_test::check(env.size() == 1 && env[0].second == "C:\\テスト\xf0\xa0\x80\x8b", "set dump from cmd /u");
}

}  // namespace

// レビュー M-41。一時のログと .bat は、名前を先に新しいファイルとして取る。既にあるファイルにも、記号リンクにも書かない。
void private_file() {
  std::filesystem::create_directories(kTmp);
  const std::filesystem::path path = kTmp / "private.log";
  const std::filesystem::path link = kTmp / "private_link.log";
  const std::filesystem::path target = kTmp / "private_target.log";
  std::error_code error;
  std::filesystem::remove(path, error);
  std::filesystem::remove(link, error);
  std::filesystem::remove(target, error);
  mosa_test::check(mosa::create_private_file(path), "a fresh name is taken");
  mosa_test::check(std::filesystem::is_regular_file(path) && std::filesystem::file_size(path) == 0, "the file is empty");
  mosa_test::check(!mosa::create_private_file(path), "an existing file is not taken again");
  // 記号リンクを作れない環境（権限の無い Windows）では、リンクの検査だけを見ない。
  std::filesystem::create_symlink(target, link, error);
  if (!error) {
    mosa_test::check(!mosa::create_private_file(link), "a symbolic link is not taken");
    mosa_test::check(!std::filesystem::exists(target), "nothing is created through the link");
    std::ofstream{target, std::ios::binary} << "keep";
    const std::array<std::string, 4> args{"cmake", "-E", "echo", "output"};
    const auto status = mosa::run_process(args, link);
    mosa_test::check(!status || *status != 0, "a child process cannot log through a symbolic link");
    mosa_test::check(std::filesystem::file_size(target) == 4, "log redirection leaves the target intact");
  }
}

// レビュー M-45。PATH の前にある実行できない同名のファイルは飛ばし、次の項目の実行できるものを選ぶ（シェルと同じ）。
// 実行の印を持てないファイルシステム（Windows）では、作った 0644 のファイルも実行できると見えるので、この行を見ない。
void skips_non_executable() {
  const auto plain = fresh_dir("plain_bin");
  const auto real = fresh_dir("real_bin");
  std::ofstream{plain / "clang++", std::ios::binary} << "";
  touch(real, "clang++");
  const auto perms = std::filesystem::status(plain / "clang++").permissions();
  if ((perms & std::filesystem::perms::owner_exec) != std::filesystem::perms::none) return;
  mosa::ToolchainSearch search;
  search.path = {plain, real};
  search.os = mosa::HostOs::macos;
  mosa_test::check(picks(search, real / "clang++"), "skips_non_executable: the executable one later on PATH");
  search.cxx_flag = mosa::utf8_from_path(plain / "clang++");
  mosa_test::check(!mosa::find_toolchain_in(search), "skips_non_executable: a non-executable --cxx path");
}

bool has_arg(const std::vector<std::string>& args, std::string_view expected) {
  return std::find(args.begin(), args.end(), expected) != args.end();
}

void clang_cl_detection() {
  for (const std::string_view path : {"cl", "CL.EXE", "C:/VS/bin/cl.exe"}) {
    mosa_test::check(mosa::is_msvc(path) && !mosa::is_clang_cl(path) && mosa::uses_msvc_cli(path),
                     std::string{path} + ": msvc only");
  }
  for (const std::string_view path : {"clang-cl", "clang-cl.exe", "CLANG-CL.EXE", "C:/LLVM/bin/clang-cl.exe",
                                      "clang-cl-18", "clang-cl-18.exe", "clang-cl-18.1", "clang-cl-18.1.exe"}) {
    mosa_test::check(!mosa::is_msvc(path) && mosa::is_clang_cl(path) && mosa::uses_msvc_cli(path),
                     std::string{path} + ": clang-cl uses msvc cli");
  }
  for (const std::string_view path : {"clang++", "g++", "clang-cpp", "clang-cl-wrapper", "clang-cl-18.rc1",
                                      "clang-cl-18.rc1.exe", "clang-cl-.", "clang-cl-.exe", "clang-cl-18.",
                                      "clang-cl-18..1"}) {
    mosa_test::check(!mosa::is_msvc(path) && !mosa::is_clang_cl(path) && !mosa::uses_msvc_cli(path),
                     std::string{path} + ": not msvc cli");
  }
  mosa_test::check(!mosa::needs_developer_prompt("clang-cl", false, false), "clang-cl does not need developer prompt");
}

void clang_cl_flags_and_archives() {
  const std::filesystem::path root = kTmp / "rt";
  const mosa::codegen::RuntimeLayout msvc_rt{root, root / "include", root / "mosa.lib", root / "pl"};
  const mosa::Toolchain clang_cl{"C:/LLVM/bin/clang-cl.exe", "", std::nullopt, "", root, {}};
  const std::string abi = mosa::codegen::runtime_abi(clang_cl);
  mosa_test::check(abi.size() >= 6 && abi.ends_with("-clang"), "clang-cl ABI ends with -clang: " + abi);
  const auto compile = mosa::codegen::direct_compile_args(clang_cl, msvc_rt, "u0.cpp", "u0.obj", false);
  for (const std::string_view flag :
       {"/nologo", "/std:c++20", "/EHsc", "/utf-8", "/permissive-", "/Zc:__cplusplus", "/W4", "/MT", "/c", "/Fou0.obj"}) {
    mosa_test::check(has_arg(compile, flag), std::string{"clang-cl compile has "} + std::string{flag});
  }
  for (const std::string_view bad : {"-std=c++20", "-Wall", "-Wextra", "-Wpedantic", "-c", "-o"}) {
    mosa_test::check(!has_arg(compile, bad), std::string{"clang-cl compile omits "} + std::string{bad});
  }
  const std::array<std::filesystem::path, 1> objs{"u0.obj"};
  const std::array<std::string, 1> libs{"lists"};
  const auto link = mosa::codegen::direct_link_args(clang_cl, msvc_rt, objs, libs, "app.exe", true);
  for (const std::string_view flag : {"/nologo", "/Feapp.exe", "/link", "/DEBUG"}) {
    mosa_test::check(has_arg(link, flag), std::string{"clang-cl link has "} + std::string{flag});
  }
  mosa_test::check(has_arg(link, mosa::utf8_from_path(root / "pl" / "mosa_pl_lists.lib")), "clang-cl links .lib unit");
  mosa_test::check(has_arg(link, mosa::utf8_from_path(root / "mosa.lib")), "clang-cl links mosa.lib");
  mosa_test::check(!has_arg(link, "-o") && !has_arg(link, "libmosa.a"), "clang-cl link omits POSIX flags");
  const auto defines = mosa::codegen::cmake_defines(clang_cl, msvc_rt, false);
  mosa_test::check(has_arg(defines, "-DCMAKE_CXX_FLAGS_RELEASE=/O2 /DNDEBUG"), "clang-cl cmake release flags");
  const mosa::Toolchain gnu_clang{"C:/LLVM/bin/clang++.exe", "clang version 18", std::nullopt, "", root, {}};
  mosa_test::check(mosa::codegen::unit_archive(gnu_clang, msvc_rt, "lists").filename() == "mosa_pl_lists.lib",
                   "unit_archive follows .lib layout even for clang++");
  const auto gnu_msvc_compile = mosa::codegen::direct_compile_args(gnu_clang, msvc_rt, "u0.cpp", "u0.o", false);
  mosa_test::check(has_arg(gnu_msvc_compile, "-fms-runtime-lib=static"),
                   "GNU clang++ linking mosa.lib compiles with -fms-runtime-lib=static");
  const auto gnu_msvc_link = mosa::codegen::direct_link_args(gnu_clang, msvc_rt, objs, libs, "app.exe", false);
  mosa_test::check(has_arg(gnu_msvc_link, "-fms-runtime-lib=static"),
                   "GNU clang++ linking mosa.lib links with -fms-runtime-lib=static");
  const mosa::codegen::RuntimeLayout gnu_rt{root, root / "include", root / "libmosa.a", root / "pl"};
  const auto gnu_a_compile = mosa::codegen::direct_compile_args(gnu_clang, gnu_rt, "u0.cpp", "u0.o", false);
  const auto gnu_a_link = mosa::codegen::direct_link_args(gnu_clang, gnu_rt, objs, libs, "app.exe", false);
  mosa_test::check(!has_arg(gnu_a_compile, "-fms-runtime-lib=static") &&
                       !has_arg(gnu_a_link, "-fms-runtime-lib=static"),
                   "GNU clang++ linking libmosa.a omits -fms-runtime-lib=static");
  mosa_test::check(!has_arg(compile, "-fms-runtime-lib=static"), "clang-cl uses /MT instead of -fms-runtime-lib");
}

void windows_mingw_and_linux_link_flags() {
  const std::filesystem::path root = kTmp / "rt";
  const mosa::codegen::RuntimeLayout gnu_rt{root, root / "include", root / "libmosa.a", root / "pl"};
  const mosa::codegen::RuntimeLayout msvc_rt{root, root / "include", root / "mosa.lib", root / "pl"};
  const std::array<std::filesystem::path, 1> objs{"u0.o"};
  const std::array<std::string, 1> libs{"lists"};
  const mosa::Toolchain win_gcc{"C:/mingw64/bin/g++.exe", "g++ 13", std::nullopt, "", root, {}};
  const auto win_gcc_link = mosa::codegen::direct_link_args(win_gcc, gnu_rt, objs, libs, "app.exe", false,
                                                            mosa::HostOs::windows);
  mosa_test::check(has_arg(win_gcc_link, "-static") && !has_arg(win_gcc_link, "-fms-runtime-lib=static") &&
                       !has_arg(win_gcc_link, "-static-libstdc++"),
                   "Windows MinGW g++ links with -static");
  const auto win_gcc_cmake = mosa::codegen::cmake_defines(win_gcc, gnu_rt, false, mosa::HostOs::windows);
  mosa_test::check(has_arg(win_gcc_cmake, "-DCMAKE_EXE_LINKER_FLAGS=-static"),
                   "Windows MinGW g++ cmake passes -static linker flag");
  const mosa::Toolchain win_gnu_clang{"C:/msys64/clang64/bin/clang++.exe", "clang version 18", std::nullopt, "", root, {}};
  const auto win_clang_a = mosa::codegen::direct_link_args(win_gnu_clang, gnu_rt, objs, libs, "app.exe", false,
                                                           mosa::HostOs::windows);
  mosa_test::check(has_arg(win_clang_a, "-static"), "Windows GNU ABI clang++ links libmosa.a with -static");
  const auto win_clang_lib = mosa::codegen::direct_link_args(win_gnu_clang, msvc_rt, objs, libs, "app.exe", false,
                                                             mosa::HostOs::windows);
  mosa_test::check(has_arg(win_clang_lib, "-fms-runtime-lib=static") && !has_arg(win_clang_lib, "-static") &&
                       !has_arg(win_clang_lib, "-static-libstdc++"),
                   "Windows MSVC ABI clang++ links mosa.lib with -fms-runtime-lib=static only");
  const auto win_clang_lib_cmake = mosa::codegen::cmake_defines(win_gnu_clang, msvc_rt, false, mosa::HostOs::windows);
  const auto win_clang_lib_dbg = mosa::codegen::cmake_defines(win_gnu_clang, msvc_rt, true, mosa::HostOs::windows);
  mosa_test::check(has_arg(win_clang_lib_cmake, "-DCMAKE_EXE_LINKER_FLAGS=-fms-runtime-lib=static") &&
                       has_arg(win_clang_lib_cmake, "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded") &&
                       !has_arg(win_clang_lib_cmake, "-G"),
                   "Windows MSVC ABI clang++ cmake passes -fms-runtime-lib=static and MultiThreaded without -G");
  mosa_test::check(has_arg(win_clang_lib_dbg, "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded") &&
                       !has_arg(win_clang_lib_dbg, "-G"),
                   "Windows MSVC ABI clang++ debug cmake keeps MultiThreaded without -G");
  mosa_test::check(!has_arg(win_gcc_cmake, "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded"),
                   "Windows MinGW g++ cmake omits CMAKE_MSVC_RUNTIME_LIBRARY");
  const mosa::Toolchain linux_gcc{"/usr/bin/g++", "g++ 13", std::nullopt, "", root, {}};
  const auto linux_link = mosa::codegen::direct_link_args(linux_gcc, gnu_rt, objs, libs, "app", false,
                                                          mosa::HostOs::linux);
  mosa_test::check(has_arg(linux_link, "-static-libstdc++") && has_arg(linux_link, "-static-libgcc") &&
                       has_arg(linux_link, "-pthread") && !has_arg(linux_link, "-static"),
                   "Linux g++ links with -static-libstdc++, -static-libgcc, and -pthread");
  const auto linux_cmake = mosa::codegen::cmake_defines(linux_gcc, gnu_rt, false, mosa::HostOs::linux);
  mosa_test::check(has_arg(linux_cmake, "-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc -pthread") &&
                       !has_arg(linux_cmake, "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded"),
                   "Linux g++ cmake passes static linker flags without CMAKE_MSVC_RUNTIME_LIBRARY");
  const mosa::Toolchain mac_clang{"/usr/bin/clang++", "clang 17", std::nullopt, "", root, {}};
  const auto mac_link = mosa::codegen::direct_link_args(mac_clang, gnu_rt, objs, libs, "app", false,
                                                        mosa::HostOs::macos);
  mosa_test::check(!has_arg(mac_link, "-static") && !has_arg(mac_link, "-static-libstdc++") &&
                       !has_arg(mac_link, "-pthread") && !has_arg(mac_link, "-fms-runtime-lib=static"),
                   "macOS clang++ omits static runtime and Linux pthread flags");
  mosa_test::check(!has_arg(win_gcc_link, "-pthread") && !has_arg(win_clang_lib, "-pthread"),
                   "Windows links omit -pthread");
}

void windows_runtime_generators_gnu() {
  const auto ninja_dir = fresh_dir("gen_ninja");
  const auto mingw_dir = fresh_dir("gen_mingw");
  const auto make_dir = fresh_dir("gen_make");
  const auto empty_dir = fresh_dir("gen_empty");
  const auto other_make_dir = fresh_dir("gen_other_make");
  touch(ninja_dir, "ninja.exe");
  touch(mingw_dir, "mingw32-make.exe");
  touch(make_dir, "make.exe");
  touch(other_make_dir, "make.exe");
  const auto mac = mosa::runtime_cmake_generator("clang++", mosa::HostOs::macos, {});
  const auto lin = mosa::runtime_cmake_generator("g++", mosa::HostOs::linux, {});
  mosa_test::check(mac && mac->empty() && lin && lin->empty(), "non-Windows returns empty generator args");
  const std::array<std::filesystem::path, 2> ninja_and_mingw{ninja_dir, mingw_dir};
  const auto gpp_ninja = mosa::runtime_cmake_generator("g++.exe", mosa::HostOs::windows, ninja_and_mingw);
  mosa_test::check(gpp_ninja && has_arg(*gpp_ninja, "Ninja") &&
                       has_arg(*gpp_ninja, "-DCMAKE_MAKE_PROGRAM=" + mosa::utf8_from_path(ninja_dir / "ninja.exe")),
                   "g++ prefers Ninja");
  const std::array<std::filesystem::path, 1> only_mingw{mingw_dir};
  const auto gpp_mingw = mosa::runtime_cmake_generator("clang++.exe", mosa::HostOs::windows, only_mingw);
  mosa_test::check(gpp_mingw && has_arg(*gpp_mingw, "MinGW Makefiles") &&
                       has_arg(*gpp_mingw,
                               "-DCMAKE_MAKE_PROGRAM=" + mosa::utf8_from_path(mingw_dir / "mingw32-make.exe")),
                   "clang++ falls back to mingw32-make");
  const std::array<std::filesystem::path, 1> only_make{make_dir};
  const auto gpp_make = mosa::runtime_cmake_generator("g++.exe", mosa::HostOs::windows, only_make);
  mosa_test::check(gpp_make && has_arg(*gpp_make, "MinGW Makefiles") &&
                       has_arg(*gpp_make, "-DCMAKE_MAKE_PROGRAM=" + mosa::utf8_from_path(make_dir / "make.exe")),
                   "g++ accepts make.exe");
  const auto next_to_cxx = mosa::runtime_cmake_generator(mingw_dir / "g++.exe", mosa::HostOs::windows, {});
  mosa_test::check(next_to_cxx && has_arg(*next_to_cxx, "MinGW Makefiles"), "finds make tool next to compiler");
  // PATH に別系統の make.exe があっても、コンパイラの隣にある同系統ツールを優先する。
  const std::array<std::filesystem::path, 1> path_other_make{other_make_dir};
  const auto prefer_cxx_make =
      mosa::runtime_cmake_generator(make_dir / "g++.exe", mosa::HostOs::windows, path_other_make);
  mosa_test::check(prefer_cxx_make &&
                       has_arg(*prefer_cxx_make, "-DCMAKE_MAKE_PROGRAM=" + mosa::utf8_from_path(make_dir / "make.exe")),
                   "prefers make.exe next to compiler over PATH");
  const std::array<std::filesystem::path, 1> only_empty{empty_dir};
  mosa_test::check(!mosa::runtime_cmake_generator("g++.exe", mosa::HostOs::windows, only_empty),
                   "missing tools on Windows returns nullopt instead of VS default");
}

void windows_runtime_generators_msvc() {
  const auto ninja_dir = fresh_dir("gen_msvc_ninja");
  const auto mingw_dir = fresh_dir("gen_msvc_mingw");
  const auto nmake_dir = fresh_dir("gen_nmake");
  const auto other_ninja_dir = fresh_dir("gen_other_ninja");
  touch(ninja_dir, "ninja.exe");
  touch(mingw_dir, "mingw32-make.exe");
  touch(nmake_dir, "nmake.exe");
  touch(other_ninja_dir, "ninja.exe");
  const auto cl_gen = mosa::runtime_cmake_generator("cl.exe", mosa::HostOs::windows, {});
  mosa_test::check(cl_gen && has_arg(*cl_gen, "NMake Makefiles") &&
                       has_arg(*cl_gen, "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded"),
                   "cl.exe uses NMake Makefiles and /MT");
  const std::array<std::filesystem::path, 1> path_other_ninja{other_ninja_dir};
  const auto prefer_cxx_ninja =
      mosa::runtime_cmake_generator(ninja_dir / "clang-cl.exe", mosa::HostOs::windows, path_other_ninja);
  mosa_test::check(
      prefer_cxx_ninja &&
          has_arg(*prefer_cxx_ninja, "-DCMAKE_MAKE_PROGRAM=" + mosa::utf8_from_path(ninja_dir / "ninja.exe")),
      "prefers ninja.exe next to compiler over PATH");
  const std::array<std::filesystem::path, 2> ninja_and_nmake{ninja_dir, nmake_dir};
  const auto cl_ninja = mosa::runtime_cmake_generator("clang-cl.exe", mosa::HostOs::windows, ninja_and_nmake);
  mosa_test::check(cl_ninja && has_arg(*cl_ninja, "Ninja") &&
                       has_arg(*cl_ninja, "-DCMAKE_MAKE_PROGRAM=" + mosa::utf8_from_path(ninja_dir / "ninja.exe")) &&
                       has_arg(*cl_ninja, "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded"),
                   "clang-cl prefers Ninja with /MT");
  const std::array<std::filesystem::path, 1> only_nmake{nmake_dir};
  const auto cl_nmake = mosa::runtime_cmake_generator("clang-cl.exe", mosa::HostOs::windows, only_nmake);
  mosa_test::check(cl_nmake && has_arg(*cl_nmake, "NMake Makefiles") &&
                       has_arg(*cl_nmake, "-DCMAKE_MAKE_PROGRAM=" + mosa::utf8_from_path(nmake_dir / "nmake.exe")) &&
                       has_arg(*cl_nmake, "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded"),
                   "clang-cl falls back to nmake with /MT");
  const std::array<std::filesystem::path, 1> only_mingw{mingw_dir};
  mosa_test::check(!mosa::runtime_cmake_generator("clang-cl.exe", mosa::HostOs::windows, only_mingw),
                   "clang-cl rejects mingw32-make only");
}

void windows_env_path() {
  using Env = std::vector<std::pair<std::string, std::string>>;
  const Env win_env{{"Path", "C:\\Windows\\System32;C:\\Tools"}, {"TEMP", "C:\\Temp"}};
  const Env prepended = mosa::prepend_path_in_env(win_env, mosa::path_from_utf8("C:/mingw64/bin"), mosa::HostOs::windows);
  mosa_test::check(prepended.size() == 2 && prepended[0].first == "Path" &&
                       prepended[0].second == "C:\\mingw64\\bin;C:\\Windows\\System32;C:\\Tools",
                   "prepend_path_in_env prepends Windows compiler dir to Path");
  const Env dedup =
      mosa::prepend_path_in_env(prepended, mosa::path_from_utf8("c:/MINGW64/bin/"), mosa::HostOs::windows);
  mosa_test::check(dedup == prepended, "prepend_path_in_env keeps front Windows dir regardless of case/slash");
  const Env later_env{{"Path", "C:\\old\\bin;C:\\mingw64\\bin;C:\\Windows\\System32"}};
  const Env moved =
      mosa::prepend_path_in_env(later_env, mosa::path_from_utf8("C:/mingw64/bin"), mosa::HostOs::windows);
  mosa_test::check(moved.size() == 1 && moved[0].second == "C:\\mingw64\\bin;C:\\old\\bin;C:\\Windows\\System32",
                   "prepend_path_in_env moves later Windows dir to front");
  const Env quoted_env{{"Path", "C:\\old\\bin;\"C:\\Program Files\\mingw\\bin\";C:\\Windows"}};
  const Env moved_quoted =
      mosa::prepend_path_in_env(quoted_env, mosa::path_from_utf8("C:/Program Files/mingw/bin"), mosa::HostOs::windows);
  mosa_test::check(moved_quoted.size() == 1 &&
                       moved_quoted[0].second == "C:\\Program Files\\mingw\\bin;C:\\old\\bin;C:\\Windows",
                   "prepend_path_in_env removes quoted duplicate when moving to front");
  const Env no_path = mosa::prepend_path_in_env(Env{{"TEMP", "C:\\Temp"}}, mosa::path_from_utf8("C:/mingw64/bin"),
                                                mosa::HostOs::windows);
  mosa_test::check(no_path.size() == 2 && no_path[1] == std::pair<std::string, std::string>{"PATH", "C:\\mingw64\\bin"},
                   "prepend_path_in_env creates PATH when absent");
  const Env lin_env{{"PATH", "/usr/bin:/opt/gcc/bin"}};
  const Env lin_moved = mosa::prepend_path_in_env(lin_env, mosa::path_from_utf8("/opt/gcc/bin"), mosa::HostOs::linux);
  mosa_test::check(lin_moved.size() == 1 && lin_moved[0].second == "/opt/gcc/bin:/usr/bin",
                   "prepend_path_in_env moves later Linux dir to front with colon");
}

void windows_runtime_layout() {
  using Env = std::vector<std::pair<std::string, std::string>>;
  const Env win_env{{"Path", "C:\\Windows\\System32;C:\\Tools"}, {"TEMP", "C:\\Temp"}};
  // runtime_layout_at: Windows の GNU clang++ だけが allow_clang_msvc_lib=true で mosa.lib へフォールバックする。
  const auto msvc_only = fresh_dir("rt_msvc_only");
  std::filesystem::create_directories(msvc_only / "include" / "mosa");
  touch(msvc_only / "include" / "mosa", "runtime.hpp");
  touch(msvc_only, "mosa.lib");
  const mosa::Toolchain gnu_clang{"C:/LLVM/bin/clang++.exe", "clang version 18", std::nullopt, "", msvc_only, {}};
  const mosa::Toolchain gcc{"C:/mingw64/bin/g++.exe", "g++ 13", std::nullopt, "", msvc_only, {}};
  const mosa::Toolchain clang_cl{"C:/LLVM/bin/clang-cl.exe", "clang version 18", std::nullopt, "", msvc_only, {}};
  mosa_test::check(!mosa::codegen::runtime_layout_at(msvc_only, gnu_clang, mosa::HostOs::windows, false),
                   "GNU clang++ rejects sibling mosa.lib when allow_clang_msvc_lib=false");
  const auto clang_fallback = mosa::codegen::runtime_layout_at(msvc_only, gnu_clang, mosa::HostOs::windows, true);
  mosa_test::check(clang_fallback && clang_fallback->library.filename() == "mosa.lib",
                   "GNU clang++ accepts mosa.lib on Windows when allow_clang_msvc_lib=true");
  mosa_test::check(!mosa::codegen::runtime_layout_at(msvc_only, gcc, mosa::HostOs::windows, true),
                   "GCC never accepts mosa.lib");
  mosa_test::check(!mosa::codegen::runtime_layout_at(msvc_only, gnu_clang, mosa::HostOs::linux, true),
                   "Linux clang++ never accepts mosa.lib");
  const auto cl_layout = mosa::codegen::runtime_layout_at(msvc_only, clang_cl, mosa::HostOs::windows, false);
  mosa_test::check(cl_layout && cl_layout->library.filename() == "mosa.lib", "clang-cl uses mosa.lib directly");
  touch(msvc_only, "libmosa.a");
  const auto clang_prefers_a = mosa::codegen::runtime_layout_at(msvc_only, gnu_clang, mosa::HostOs::windows, true);
  mosa_test::check(clang_prefers_a && clang_prefers_a->library.filename() == "libmosa.a",
                   "GNU clang++ prefers libmosa.a when both exist");
  // toolchain_search_path: Windows env の Path を大文字小文字無視で展開し、空 env なら fallback を返す。
  const mosa::Toolchain with_env{"cl.exe", "", std::nullopt, "", msvc_only, win_env};
  const std::array<std::filesystem::path, 1> fallback{msvc_only};
  const auto from_env = mosa::codegen::toolchain_search_path(with_env, fallback, mosa::HostOs::windows);
  mosa_test::check(from_env.size() == 2 && from_env[1] == std::filesystem::path{"C:\\Tools"},
                   "toolchain_search_path reads Path case-insensitively on Windows");
  const auto from_fallback = mosa::codegen::toolchain_search_path(gnu_clang, fallback, mosa::HostOs::windows);
  mosa_test::check(from_fallback.size() == 1 && from_fallback[0] == msvc_only,
                   "toolchain_search_path uses fallback when env is empty");
  const mosa::Toolchain env_without_path{"cl.exe", "", std::nullopt, "", msvc_only, Env{{"TEMP", "C:\\Temp"}}};
  mosa_test::check(mosa::codegen::toolchain_search_path(env_without_path, fallback, mosa::HostOs::windows).empty(),
                   "toolchain_search_path returns empty when non-empty env lacks PATH");
}

void run_process_with_log_and_empty_input() {
  std::filesystem::create_directories(kTmp);
  const std::filesystem::path log = kTmp / "empty_input.log";
  const std::filesystem::path input = kTmp / "dummy_input.txt";
  std::error_code error;
  std::filesystem::remove(log, error);
  std::ofstream{input, std::ios::binary} << "hello\n";
  const std::array<std::string, 4> args{"cmake", "-E", "echo", "ok"};
  const auto status = mosa::run_process(args, log);
  std::ifstream in{log, std::ios::binary};
  const std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
  mosa_test::check(status && *status == 0 && text.find("ok") != std::string::npos,
                   "run_process with log and empty input succeeds");
  const auto with_input_only = mosa::run_process(std::array<std::string, 3>{"cmake", "-E", "true"}, {}, {}, input);
  mosa_test::check(with_input_only && *with_input_only == 0,
                   "run_process with empty log and non-empty input succeeds");
}

// L-10: Windows でドット入りコンパイラ名にも .exe を補完し、.exe/.EXE なら重複しない。
void windows_dotted_compiler_exe() {
  const auto plain = fresh_dir("dotted_plain");
  const auto real = fresh_dir("dotted_real");
  touch(plain, "clang-cl-18.1");
  touch(real, "clang-cl-18.1.exe");
  touch(real, "g++-13.2.exe");
  touch(real, "CL-19.0.EXE");
  mosa::ToolchainSearch search;
  search.os = mosa::HostOs::windows;
  search.path = {plain, real};
  search.cxx_flag = "clang-cl-18.1";
  mosa_test::check(picks(search, real / "clang-cl-18.1.exe"),
                   "dotted Windows compiler appends .exe and skips extensionless file");
  search.cxx_flag = "g++-13.2";
  mosa_test::check(picks(search, real / "g++-13.2.exe"), "dotted g++ appends .exe on Windows");
  // Linux の大文字小文字を区別するファイルシステムでも通るよう、実際に作った CL-19.0.EXE で確認する。
  search.cxx_flag = "CL-19.0.EXE";
  mosa_test::check(picks(search, real / "CL-19.0.EXE"), "uppercase .EXE is not duplicated on Windows");
}

// L-10: cmd /c へ渡す一時スクリプトパスの特殊文字（@ を含む）を拒否する。
void cmd_script_path_safety() {
  for (const std::string_view bad : {"C:/tmp/a@b.bat", "C:/tmp/a&b.bat", "C:/tmp/a^b.bat", "C:/tmp/a(b).bat",
                                     "C:/tmp/a%b.bat", "C:/tmp/a!b.bat", "C:/tmp/a<b>c.bat", "C:/tmp/a|b.bat",
                                     "C:/tmp/a;b.bat", "C:/tmp/a,b.bat", "C:/tmp/a=b.bat", "C:/tmp/a\"b.bat"}) {
    mosa_test::check(!mosa::cmd_safe_script_path(mosa::path_from_utf8(bad)),
                     std::string{"cmd_safe_script_path rejects "} + std::string{bad});
  }
  for (const std::string_view ok : {"C:/tmp/mosac-123.bat", "C:/Users/テスト User/mosac.bat"}) {
    mosa_test::check(mosa::cmd_safe_script_path(mosa::path_from_utf8(ok)),
                     std::string{"cmd_safe_script_path accepts "} + std::string{ok});
  }
}

// M-12: PATH の UNC パスが generic_u8string() の / 化で壊れないこと（Windows 形式文字列で確認）。
void windows_unc_path_preserved() {
  const std::string unc_list = R"(C:\Tools;\\server\share\bin;"\\srv2\dir name\bin")";
  const auto dirs = mosa::split_path_list(unc_list, mosa::HostOs::windows);
  mosa_test::check(dirs.size() == 3, "split_path_list keeps UNC entries");
  if (dirs.size() == 3) {
    mosa_test::check(mosa::native_path_text(dirs[1]) == R"(\\server\share\bin)",
                     "native_path_text preserves unquoted UNC path");
    mosa_test::check(mosa::native_path_text(dirs[2]) == R"(\\srv2\dir name\bin)",
                     "native_path_text preserves quoted UNC path");
  }
  if (mosa::host_os() == mosa::HostOs::windows) {
    const std::filesystem::path unc_raw = mosa::path_from_utf8(unc_list);
    mosa_test::check(mosa::native_path_text(unc_raw).find(R"(;\\server\share\bin)") != std::string::npos,
                     "native_path_text keeps semicolon-prefixed UNC path");
  }
  using Env = std::vector<std::pair<std::string, std::string>>;
  const Env env{{"Path", unc_list}};
  const Env prepended =
      mosa::prepend_path_in_env(env, mosa::path_from_utf8(R"(\\server\share\bin)"), mosa::HostOs::windows);
  mosa_test::check(prepended.size() == 1 && prepended[0].second.starts_with(R"(\\server\share\bin;C:\Tools)"),
                   "prepend_path_in_env handles UNC entry without collapsing backslashes");
}

int main() {
  private_file();
  skips_non_executable();
  cxx_flag_wins();
  mosa_cxx_before_cxx();
  default_order_linux();
  nothing_found();
  windows_text();
  windows_msvc_env();
  clang_cl_detection();
  clang_cl_flags_and_archives();
  windows_mingw_and_linux_link_flags();
  windows_runtime_generators_gnu();
  windows_runtime_generators_msvc();
  windows_env_path();
  windows_runtime_layout();
  run_process_with_log_and_empty_input();
  windows_dotted_compiler_exe();
  cmd_script_path_safety();
  windows_unc_path_preserved();
  return mosa_test::failures();
}
