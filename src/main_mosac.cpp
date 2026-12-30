// mosac（SPEC 第6節）。--version、--help、emit、toolchain、build、run、dist を受ける。dist の書庫は ADR 0023。
// 文面は lib/messages_*.pl の鍵（ADR 0007）。翻訳と目録の組み立ては src/codegen/project.cpp、
// build と run のコンパイルとキャッシュは src/codegen/build.cpp と cache.cpp。

#include "codegen/build.hpp"
#include "codegen/codegen.hpp"
#include "codegen/dist.hpp"

#include "mosa/command_line.hpp"
#include "mosa/console.hpp"
#include "mosa/heap.hpp"
#include "mosa/heap_option.hpp"
#include "mosa/messages.hpp"
#include "mosa/path_text.hpp"
#include "mosa/process.hpp"
#include "mosa/toolchain.hpp"
#include "mosa/version.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

struct EmitArgs {
  std::string source;
  std::string out;
  bool library = false;  // --library: lib/<名前>.pl の単位 <名前>.cpp だけを出す（計画 Task 10。本体の CMake が使う）
  bool units = false;    // --units: 試験のディレクトリをファイルごとの単位にし、差分の実行ファイルを出す（Task 11。mosatest --diff が使う）
};

// mosac emit [--library | --units] app.pl -o out/ の形だけを受ける。
std::optional<EmitArgs> parse_emit(const std::vector<std::string>& args) {
  EmitArgs parsed;
  for (std::size_t index = 2; index < args.size(); ++index) {
    if (args[index] == "-o" && index + 1 < args.size()) {
      parsed.out = args[++index];
    } else if (args[index] == "--library" && !parsed.units) {
      parsed.library = true;
    } else if (args[index] == "--units" && !parsed.library) {
      parsed.units = true;
    } else if (parsed.source.empty() && !args[index].empty() && args[index].front() != '-') {
      parsed.source = args[index];
    } else {
      return std::nullopt;
    }
  }
  if (parsed.source.empty() || parsed.out.empty()) return std::nullopt;
  return parsed;
}

std::string message(std::string_view key, std::vector<std::string> args = {}) {
  return mosa::codegen::mosac_message(key, std::move(args));
}

// 1 ファイルも書き始める前に全出力予定パスを事前走査し、手書きファイルや記号リンクを保護する（BUG-14B）。
bool check_emit_targets(const std::filesystem::path& out, const mosa::codegen::Project& project) {
  for (const mosa::codegen::ProjectFile& file : project.files) {
    const std::filesystem::path target = out / mosa::path_from_utf8(file.name);
    if (!mosa::codegen::can_emit_target(target, file.name, project.source_files)) {
      std::cerr << message("mosac_emit_refused", {mosa::utf8_from_path(target)}) << '\n';
      return false;
    }
  }
  return true;
}

// 失敗した書き出しのパスを返す。途中まで書いた目録は残るが、次の emit が上書きする。
std::optional<std::string> write_files(const std::filesystem::path& out, const std::vector<mosa::codegen::ProjectFile>& files) {
  std::error_code error;
  std::filesystem::create_directories(out, error);
  if (error) return mosa::utf8_from_path(out);
  for (const mosa::codegen::ProjectFile& file : files) {
    const std::filesystem::path target = out / mosa::path_from_utf8(file.name);
    std::error_code sym_error;
    if (std::filesystem::is_symlink(std::filesystem::symlink_status(target, sym_error))) {
      return mosa::utf8_from_path(target);
    }
    std::ofstream stream{target, std::ios::binary};
    stream << file.text;
    // 小さいファイルはバッファに残り、書けないことが close で初めて分かる。デストラクタの close は結果を返さない。
    stream.close();
    if (!stream) return mosa::utf8_from_path(target);
  }
  return std::nullopt;
}

// mosac の在るディレクトリ。生成する CMakeLists.txt が実行時ライブラリの既定の場所をここから決め、翻訳器が
// 同梱ライブラリの原文 lib/<名前>.pl を比べる（計画 Task 10）。
std::string runtime_dir() { return mosa::utf8_from_path(mosa::default_runtime_dir()); }

int run_emit(const std::vector<std::string>& args) {
  const auto parsed = parse_emit(args);
  if (!parsed) {
    std::cerr << message("mosac_usage") << '\n';
    return 1;
  }
  mosa::codegen::ProjectOptions options;
  options.runtime_dir = runtime_dir();
  options.library = parsed->library;
  const mosa::codegen::Project project = parsed->units ? mosa::codegen::translate_units(parsed->source, options)
                                                       : mosa::codegen::translate_program(parsed->source, options);
  // 警告は止めずに出す（レビュー L12）。Prolog の誤りは翻訳の段で止め、何も書かずコンパイラも起こさない（SPEC 第6節の
  // エラーの扱い）。
  if (!project.warnings.empty()) std::cerr << project.warnings << '\n';
  if (!project.ok) {
    std::cerr << project.diagnostic << '\n';
    return project.heap_exhausted ? 2 : 1;
  }
  const std::filesystem::path out = mosa::path_from_utf8(parsed->out);
  if (!check_emit_targets(out, project)) return 1;
  if (const auto failed = write_files(out, project.files)) {
    std::cerr << message("mosac_cannot_write", {*failed}) << '\n';
    return 1;
  }
  return 0;
}

// mosac toolchain [--cxx X] の形だけを受ける。
std::optional<mosa::ToolchainQuery> parse_toolchain(const std::vector<std::string>& args) {
  mosa::ToolchainQuery query;
  for (std::size_t index = 2; index < args.size(); ++index) {
    if (args[index] != "--cxx" || index + 1 >= args.size()) return std::nullopt;
    query.cxx = args[++index];
  }
  return query;
}

// 見つかれば場所と版を標準出力へ、見つからなければ導入手順を標準エラーへ出して 1（SPEC 第6節の環境の問題）。
int run_toolchain(const std::vector<std::string>& args) {
  const auto query = parse_toolchain(args);
  if (!query) {
    std::cerr << message("mosac_usage") << '\n';
    return 1;
  }
  const auto found = mosa::find_toolchain(*query);
  if (!found) {
    mosa::codegen::report_missing_toolchain(*query);
    return 1;
  }
  std::cout << message("toolchain_compiler", {mosa::utf8_from_path(found->cxx)}) << '\n'
            << message("toolchain_version", {found->cxx_version}) << '\n'
            << (found->cmake ? message("toolchain_cmake", {mosa::utf8_from_path(*found->cmake)})
                             : message("toolchain_cmake_missing"))
            << '\n'
            << message("toolchain_runtime", {mosa::utf8_from_path(found->runtime_dir)}) << '\n';
  if (!found->env.empty()) std::cout << message("toolchain_msvc_env", {std::to_string(found->env.size())}) << '\n';
  return 0;
}

struct BuildArgs {
  mosa::codegen::BuildRequest request;
  std::string out;
  bool keep = false;
  std::vector<std::string> program_args;
};

// 旗は原文の前にも後にも置ける。run は -- より後ろを実行ファイルの引数にし、build は -o を受ける。
std::optional<BuildArgs> parse_build(const std::vector<std::string>& args, bool run) {
  BuildArgs parsed;
  for (std::size_t index = 2; index < args.size(); ++index) {
    const std::string& arg = args[index];
    const bool has_value = index + 1 < args.size();
    if (run && arg == "--") {
      parsed.program_args.assign(args.begin() + static_cast<std::ptrdiff_t>(index) + 1, args.end());
      break;
    }
    if (!run && arg == "-o" && has_value) {
      // 空の -o は「-o 無し」ではなく使い方の誤りにする。emit と同じ（レビュー L-37）。
      if (args[index + 1].empty()) return std::nullopt;
      parsed.out = args[++index];
    } else if (arg == "--cxx" && has_value) {
      parsed.request.cxx = args[++index];
    } else if (arg == "--debug" || arg == "--verbose" || arg == "--clean" || arg == "--runtime-source" ||
               (run && arg == "--keep") || (!run && arg == "--interactive")) {
      parsed.request.debug = parsed.request.debug || arg == "--debug";
      parsed.request.verbose = parsed.request.verbose || arg == "--verbose";
      parsed.request.clean = parsed.request.clean || arg == "--clean";
      parsed.request.runtime_source = parsed.request.runtime_source || arg == "--runtime-source";
      parsed.keep = parsed.keep || arg == "--keep";
      parsed.request.interactive = parsed.request.interactive || arg == "--interactive";
    } else if (parsed.request.source.empty() && !arg.empty() && arg.front() != '-') {
      parsed.request.source = arg;
    } else {
      return std::nullopt;
    }
  }
  if (parsed.request.source.empty()) return std::nullopt;
  return parsed;
}

// 語幹が . か ..（..pl、...pl）なら、どの出力の名前にもならない。build はディレクトリへ写そうとして失敗し、dist は
// 書庫に . と .. の項目を作った。作る前に止める（レビュー M-39）。
bool dot_stem(const std::string& source, const std::string& stem) {
  if (stem != "." && stem != "..") return false;
  std::cerr << message("mosac_stem_dot", {source, stem}) << '\n';
  return true;
}

// -o へは隣に写してから名前を替え、いつも新しいファイルにする（レビュー M-44）。前は上書きで写したので inode が同じまま
// 中身が替わり、macOS は一度動かした実行ファイルを、作り直した後に SIGKILL（Code Signature Invalid）で殺した（同時に
// 作ったときに出た）。ファイルでない -o（FIFO、デバイス、ディレクトリ）は置き換えず、前と同じく copy_file に誤りに
// させる。隣に一時のファイルを置けない（ディレクトリに書けない、名前に .tmp-* を足すと長すぎる）ときも前と同じく
// 上書きで写す。
bool install_exe(const std::filesystem::path& built, const std::filesystem::path& target) {
  const std::filesystem::path place = mosa::codegen::install_place(target);
  std::error_code error;
  std::error_code ignored;
  const std::filesystem::file_status status = std::filesystem::symlink_status(place, ignored);
  if (std::filesystem::is_symlink(status)) {
    mosa::codegen::report_write_error(target, std::make_error_code(std::errc::too_many_symbolic_link_levels));
    return false;
  }
  if (!std::filesystem::exists(status) || std::filesystem::is_regular_file(status)) {
    std::filesystem::path temp = place;
    temp += ".tmp-" + mosa::codegen::unique_suffix();
    std::filesystem::copy_file(built, temp, error);
    if (!error) std::filesystem::rename(temp, place, error);
    if (!error) return true;
    std::filesystem::remove(temp, ignored);
    error.clear();
  }
  std::filesystem::copy_file(built, place, std::filesystem::copy_options::overwrite_existing, error);
  if (error) mosa::codegen::report_write_error(target, error);
  return !error;
}

// mosac build app.pl [-o app] [--interactive]。-o が無ければ原文の語幹を今の場所に作る。中間物はいつも .mosac-cache に
// 残すので --keep は run だけが受ける。--interactive は build だけが受け（作った物を利用者が動かす）、run は受けない。
int run_build(const std::vector<std::string>& args) {
  auto parsed = parse_build(args, false);
  if (!parsed) {
    std::cerr << message("mosac_usage") << '\n';
    return 1;
  }
  const std::string stem = mosa::utf8_from_path(mosa::path_from_utf8(parsed->request.source).stem());
  if (parsed->out.empty() && dot_stem(parsed->request.source, stem)) return 1;
  const std::string out = parsed->out.empty() ? stem : parsed->out;
  const std::filesystem::path target = mosa::codegen::with_exe_suffix(mosa::path_from_utf8(out));
  // 翻訳とコンパイルの前に止める。拡張子の無い原文 hello の語幹は hello そのもので、写すと原文が消える。
  const std::filesystem::path source_path = mosa::path_from_utf8(parsed->request.source);
  const std::filesystem::path place = mosa::codegen::install_place(target);
  if (mosa::codegen::same_file(target, source_path) || mosa::codegen::same_file(place, source_path)) {
    std::cerr << message("mosac_output_is_source", {mosa::utf8_from_path(target)}) << '\n';
    return 1;
  }
  parsed->request.output = target;
  const mosa::codegen::Built built = mosa::codegen::build_cached(parsed->request);
  if (built.code != 0) return built.code;
  // コンパイル中に配置先へ原文やスクリプトが置かれた場合も上書きしない。
  if (!mosa::codegen::check_build_output(target, built.source_files)) return 1;
  return install_exe(built.exe, target) ? 0 : 1;
}

// mosac run app.pl -- 引数...。実行ファイルを一時ディレクトリに写して起こし、終了コードをそのまま返す。
int run_run(const std::vector<std::string>& args) {
  const auto parsed = parse_build(args, true);
  if (!parsed) {
    std::cerr << message("mosac_usage") << '\n';
    return 1;
  }
  const mosa::codegen::Built built = mosa::codegen::build_cached(parsed->request);
  if (built.code != 0) return built.code;
  std::error_code error;
  std::error_code ignored;
  const auto temp = mosa::codegen::fresh_temp_dir(error);
  if (!temp) {
    mosa::codegen::report_write_error(std::filesystem::temp_directory_path(ignored), error);
    return 1;
  }
  const std::filesystem::path exe = *temp / built.exe.filename();
  std::filesystem::copy_file(built.exe, exe, error);
  if (error) {
    mosa::codegen::report_write_error(exe, error);
    std::filesystem::remove_all(*temp, ignored);
    return 1;
  }
  std::vector<std::string> argv{mosa::utf8_from_path(exe)};
  argv.insert(argv.end(), parsed->program_args.begin(), parsed->program_args.end());
  const std::optional<int> code = mosa::run_process(argv, {});
  if (parsed->keep) {
    std::cerr << message("mosac_kept", {mosa::utf8_from_path(*temp)}) << '\n';
  } else {
    std::filesystem::remove_all(*temp, error);
  }
  if (!code) {
    std::cerr << message("mosac_cannot_start", {argv.front()}) << '\n';
    return 1;
  }
  return *code;
}

// mosac dist app.pl [-o dist/]。build と同じ旗で作り、-o のディレクトリ（既定は dist）に書庫を書く（ADR 0023）。
// 書庫の名前は語幹から決めるので、build のように -o が原文そのものになることはない。
int run_dist(const std::vector<std::string>& args) {
  const auto parsed = parse_build(args, false);
  if (!parsed) {
    std::cerr << message("mosac_usage") << '\n';
    return 1;
  }
  const std::string stem = mosa::utf8_from_path(mosa::path_from_utf8(parsed->request.source).stem());
  if (dot_stem(parsed->request.source, stem) || !mosa::codegen::dist_name_ok(stem)) return 1;
  const mosa::codegen::Built built = mosa::codegen::build_cached(parsed->request);
  if (built.code != 0) return built.code;
  const std::string out = parsed->out.empty() ? std::string{"dist"} : parsed->out;
  return mosa::codegen::write_dist(built.exe, stem, mosa::path_from_utf8(out));
}

}  // namespace

int main(int argc, char** argv) try {
  mosa::prepare_console();
  const std::vector<std::string> args = mosa::command_line_utf8(argc, argv);
  // --version は副命令の位置だけで見る。mosac run app.pl -- --version の --version はプログラムの引数である。
  if (args.size() >= 2 && args[1] == "--version") {
    std::cout << mosa::version_line() << '\n';
    return 0;
  }
  if (args.size() >= 2 && args[1] == "emit") return run_emit(args);
  if (args.size() >= 2 && args[1] == "toolchain") return run_toolchain(args);
  if (args.size() >= 2 && args[1] == "build") return run_build(args);
  if (args.size() >= 2 && args[1] == "run") return run_run(args);
  // --help は頼まれた出力なので標準出力へ出して 0。引数無しと知らない副命令は mosa、mosatest と同じく使い方の誤り。
  if (args.size() >= 2 && args[1] == "--help") {
    std::cout << message("mosac_usage") << '\n';
    return 0;
  }
  if (args.size() >= 2 && args[1] == "dist") return run_dist(args);
  std::cerr << message("mosac_usage") << '\n';
  return 1;
} catch (...) {
  if (!mosa::is_heap_exhaustion()) throw;
  std::cerr << mosa::render_message_fresh(mosa::default_message_language(), mosa::heap_stop_key(),
                                          std::array{mosa::heap_limit_mib_text(mosa::kDefaultHeapMax)})
            << '\n';
  return 2;
}
