// 計画 Task 5、Task 10。mosac emit の main.cpp と CMakeLists.txt の文面。
// main は rt::start、同梱ライブラリの bundle_library、embed、install_unit（根でない単位は install_loaded_unit）、
// finish の順（runtime.hpp）。
// プログラムの単位は位置から mosa_gen::u<k> と u<k>.cpp、u<k>.hpp（ADR 0030）。#include の行にモジュール名を書き添える。
// 同梱ライブラリの単位は mosac emit --library が lib/<名前>.pl から出した物で、名前空間はモジュールと同じ
// mosa_gen::m<mangle(モジュール)>。main.cpp はその unit() を自分で宣言し、見出しは要らない。

#include "codegen.hpp"
#include "emit_state.hpp"
#include "project.hpp"

#include "mosa/path_text.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mosa::codegen {
namespace {

// MSVC は 1 つの文字列の字面の長さに上限がある。原文はこの大きさで切り、起動時につなぐ。
constexpr std::size_t kChunk = 2048;

}  // namespace

std::string source_array(std::size_t index, std::string_view text) {
  std::string items;
  std::size_t count = 0;
  for (std::size_t at = 0; at < text.size(); at += kChunk, ++count) {
    items += "    " + string_literal(text.substr(at, kChunk)) + ",\n";
  }
  return "constexpr std::array<std::string_view, " + std::to_string(count) + "> kFile" + std::to_string(index) +
         "{\n" + items + "};\n";
}

namespace {

const LibraryPlan* library_of(const ProjectPlan& plan, std::size_t file) {
  for (const LibraryPlan& library : plan.libraries) {
    if (library.file == file) return &library;
  }
  return nullptr;
}

std::string normalized_embed_key(std::string_view key) {
  return utf8_from_path(embedded_key(path_from_utf8(key)));
}

std::optional<std::size_t> plain_file_index(const TranslationLog& log, std::string_view key) {
  if (key.empty()) return std::nullopt;
  for (std::size_t index = 0; index < log.files.size(); ++index) {
    if (!log.files[index].library && log.files[index].key == key) return index;
  }
  return std::nullopt;
}

// 同一実体ファイルが素パス版とライブラリ版で同じ原文を持つときは、最初の添字の kFile/file 変数を共有する。
std::vector<std::size_t> source_owners(const TranslationLog& log) {
  std::vector<std::size_t> owners(log.files.size());
  for (std::size_t index = 0; index < log.files.size(); ++index) {
    owners[index] = index;
    for (std::size_t prev = 0; prev < index; ++prev) {
      if (log.files[prev].key == log.files[index].key && log.files[prev].text == log.files[index].text) {
        owners[index] = prev;
        break;
      }
    }
  }
  return owners;
}

// embed・bundle_library・unit() のいずれからも参照されない重複原文の配列と文字列生成を抑止する。
std::vector<std::uint8_t> used_sources(const TranslationLog& log, const ProjectPlan& plan,
                                       std::span<const std::size_t> owners) {
  std::vector<std::uint8_t> used(log.files.size(), 0);
  std::vector<std::string> embedded;
  for (std::size_t index = 0; index < log.files.size(); ++index) {
    const std::string key = normalized_embed_key(plan.keys[index]);
    if (std::find(embedded.begin(), embedded.end(), key) == embedded.end()) {
      embedded.push_back(key);
      used[owners[index]] = 1;
    }
    if (library_of(plan, index) != nullptr) used[owners[index]] = 1;
  }
  for (const UnitPlan& unit : plan.units) used[owners[unit.file]] = 1;
  return used;
}

// 同一実体ファイルが素パス版とライブラリ版で別の埋め込み鍵を持つ場合、親ファイルの無い実行時ゴール
// use_module(library(N)) 等が二重ロードや predicate_running に陥らないようマシン単位リンクを張る。
std::string library_redirect_lines(const TranslationLog& log, const ProjectPlan& plan) {
  std::string out;
  std::vector<std::string_view> added;
  const auto emit_redirect = [&](std::string_view name, std::string_view target_key) {
    const bool seen = std::any_of(added.begin(), added.end(),
                                  [name](std::string_view item) { return same_library_name(item, name); });
    if (seen) return;
    added.push_back(name);
    out += "  mosa::rt::embed_link(*machine, \"\", mosa::rt::SourceKind::Library, " + string_literal(name) + ", " +
           string_literal(target_key) + ");\n";
  };
  for (const LibraryPlan& library : plan.libraries) {
    const auto plain = plain_file_index(log, log.files[library.file].key);
    if (!plain) continue;
    if (normalized_embed_key(plan.keys[*plain]) != normalized_embed_key(plan.keys[library.file])) {
      emit_redirect(library.name, plan.keys[*plain]);
    }
  }
  for (const auto& open : log.library_opens) {
    const auto plain = plain_file_index(log, open.key);
    if (!plain) continue;
    const auto lib = log_library_file(log, open.key);
    if (!lib || normalized_embed_key(plan.keys[*plain]) != normalized_embed_key(plan.keys[*lib])) {
      emit_redirect(open.name, plan.keys[*plain]);
    }
  }
  return out;
}

// ファイルごとに原文の std::string を作り、ライブラリは bundle_library に渡す。bundle_library の一覧はプロセスで 1 つで
// マシンを要らないので、create_machine より先に置く。上限を予約できずに止まるときの文面も、この一覧のカタログから出す
// （実行ファイルは外のファイルを要らない。SPEC 第6節）。
std::string source_lines(const Impl& machine, const TranslationLog& log, const ProjectPlan& plan,
                         std::span<const std::size_t> owners, std::span<const std::uint8_t> used) {
  std::string out;
  for (std::size_t index = 0; index < log.files.size(); ++index) {
    const std::string name = "file" + std::to_string(owners[index]);
    if (owners[index] == index && used[index] != 0) {
      out += "  const std::string " + name + " = joined(kFile" + std::to_string(index) + ");\n";
    }
    if (const LibraryPlan* library = library_of(plan, index)) {
      const std::string unit =
          library->prebuilt ? "mosa_gen::" + library_unit(machine, library->module) + "::unit(" + name + ")" : name;
      out += "  mosa::rt::bundle_library(" + string_literal(library->name) + ", " + unit + ");\n";
    }
  }
  // 指令の embed_link とは別に、親ファイルの無いゴール形式からも実体を引けるようにする（CR-07）。
  for (const auto& open : log.library_opens) {
    const auto file = log_library_file(log, open.key);
    if (!file) continue;
    const LibraryPlan* library = library_of(plan, *file);
    if (library == nullptr || open.name == library->name || open.name == library->name + ".pl") continue;
    out += "  mosa::rt::bundle_library_alias(" + string_literal(open.name) + ", " + string_literal(library->name) + ");\n";
  }
  return out;
}

// 原文を embed する。ライブラリも embed するのは、ライブラリの中の素のパスの use_module(util) が library/util.pl を
// この機械の埋め込みから引くため（一覧は library(Name) の形と、そこへ解決した素のパスが引く。鍵はどちらも library/<語幹>.pl）。
std::string embed_lines(const TranslationLog& log, const ProjectPlan& plan, std::span<const std::size_t> owners) {
  std::string out;
  std::vector<std::string> embedded;
  for (std::size_t index = 0; index < log.files.size(); ++index) {
    // 素パス版とライブラリ版が同じ埋め込み鍵を持つ場合でも embed は 1 回だけ行う（BUG-09B）。
    const std::string key = normalized_embed_key(plan.keys[index]);
    if (std::find(embedded.begin(), embedded.end(), key) == embedded.end()) {
      embedded.push_back(key);
      out += "  mosa::rt::embed(*machine, " + string_literal(plan.keys[index]) + ", file" +
             std::to_string(owners[index]) + ");\n";
    }
    // 記号リンクや絶対パスでも、起動先のディスクで引き直さず翻訳時と同じ同梱ファイルを開く（R04）。
    for (const SourceLink& link : log.files[index].links) {
      const auto target = log_file(log, link.key);
      if (!target) continue;
      const auto kind = link.kind == rt::SourceKind::File ? "File" :
                        link.kind == rt::SourceKind::Library ? "Library" : "Consult";
      out += "  mosa::rt::embed_link(*machine, " + string_literal(plan.keys[index]) + ", mosa::rt::SourceKind::" +
             kind + ", " + string_literal(link.name) + ", " + string_literal(plan.keys[*target]) + ");\n";
    }
  }
  return out + library_redirect_lines(log, plan);
}

std::string main_body(const Impl& machine, const TranslationLog& log, const ProjectPlan& plan, bool interactive,
                      std::span<const std::size_t> owners, std::span<const std::uint8_t> used) {
  std::string out = "int main(int argc, char** argv) {\n" + source_lines(machine, log, plan, owners, used);
  out += "  auto machine = mosa::rt::create_machine();\n  mosa::rt::start(*machine, argc, argv);\n";
  out += embed_lines(log, plan, owners) + "  bool loaded = true;\n";
  // 根の単位だけが読む。残りの単位は、根の読み込みが読んだファイルの物だけを付ける（ADR 0027）。条件の分岐が
  // ビルド時と違って読まれなかったモジュールのファイルを、ここで単独に読まない。
  for (std::size_t index = 0; index < plan.units.size(); ++index) {
    const UnitPlan& unit = plan.units[index];
    out += std::string{"  loaded = loaded && mosa::rt::"} + (index == 0 ? "install_unit" : "install_loaded_unit") +
           "(*machine, mosa_gen::" + program_unit(index) + "::unit(file" + std::to_string(owners[unit.file]) +
           "));\n";
  }
  // --interactive は読み込みのあと REPL に入る（計画 Task 14）。initialization(main, main) の main は動かさない。
  // 持ち主の決定 A（2026-10-30、SPEC 第6節）: main を飛ばして REPL に入る（B の「main を動かしてから REPL」は採らない）。
  return out + "  return mosa::rt::" + (interactive ? "finish_interactive" : "finish") + "(*machine, loaded);\n}\n";
}

std::string library_declarations(const Impl& machine, const ProjectPlan& plan) {
  std::string out;
  for (const LibraryPlan& library : plan.libraries) {
    if (!library.prebuilt) continue;
    if (out.empty()) out = "// 同梱ライブラリの単位の入口（計画 Task 10）。mosac emit --library が lib/<名前>.pl から出した。\n";
    out += "namespace mosa_gen::" + library_unit(machine, library.module) +
           " {\n[[nodiscard]] mosa::rt::NativeUnit unit(std::string_view source);\n}\n";
  }
  return out.empty() ? out : out + "\n";
}

// 角括弧の引数は \ も " も $ も展開しない。Windows のパスもそのまま書ける。引数は同じ数の = を挟む閉じの括弧が最初に
// 現れた所で終わるので、= の数は、閉じの括弧がパスの中にも、パスの終わりとまたがる所（]== で終わるパスの後ろの ]==]）
// にも先に現れない物を選ぶ。前は 2 つに決めていたので、mosac のディレクトリの名前に ]==] があると引数が途中で閉じ、
// 残りが命令として読まれた（レビュー 2026-11-20 の H-29）。普通のパスは今までどおり 2 つで、目録は変わらない。
// = の数がパスの長さを超えれば、閉じの括弧はパスに収まらず、またがりもしないので、繰り返しは必ず終わる。
std::string cmake_path(std::string_view path) {
  const std::string text = utf8_from_path(path_from_utf8(path));
  for (std::size_t equals = 2;; ++equals) {
    const std::string close = "]" + std::string(equals, '=') + "]";
    if ((text + close).find(close) == text.size()) return "[" + std::string(equals, '=') + "[" + text + close;
  }
}

// MOSA_RUNTIME_DIR の既定。ビルド木（mosac の隣に include/ がある）ならそこ、インストールの形なら
// <mosac の親>/lib/mosa/<OS>-<arch>-<compiler>/（SPEC 第6節）。鍵の綴りは本体の CMakeLists.txt と mosac の runtime_abi と同じ。
std::string cmake_runtime_default(std::string_view runtime_dir) {
  std::string out = "if(DEFINED ENV{MOSA_RUNTIME_DIR})\n  set(mosa_runtime_default \"$ENV{MOSA_RUNTIME_DIR}\")\n";
  out += "elseif(EXISTS " + cmake_path(std::string{runtime_dir} + "/include/mosa/runtime.hpp") + ")\n";
  out += "  set(mosa_runtime_default " + cmake_path(runtime_dir) + ")\nelse()\n";
  out += "  string(TOLOWER \"${CMAKE_SYSTEM_NAME}\" mosa_os)\n  if(mosa_os STREQUAL \"darwin\")\n    set(mosa_os macos)\n  endif()\n";
  out += "  string(TOLOWER \"${CMAKE_SYSTEM_PROCESSOR}\" mosa_arch)\n";
  out += "  if(mosa_arch MATCHES \"^(amd64|x86_64|x64)$\")\n    set(mosa_arch x86_64)\n";
  out += "  elseif(mosa_arch MATCHES \"^(arm64|aarch64)$\")\n    set(mosa_arch arm64)\n  endif()\n";
  out += "  if(CMAKE_CXX_COMPILER_ID MATCHES \"Clang\")\n    set(mosa_cxx clang)\n";
  out += "  elseif(CMAKE_CXX_COMPILER_ID STREQUAL \"GNU\")\n    set(mosa_cxx gcc)\n";
  out += "  elseif(CMAKE_CXX_COMPILER_ID STREQUAL \"MSVC\")\n    set(mosa_cxx msvc)\n";
  out += "  else()\n    string(TOLOWER \"${CMAKE_CXX_COMPILER_ID}\" mosa_cxx)\n  endif()\n";
  // 角括弧の引数には続けて書けないので、いちど変数に受けてから鍵を足す。
  out += "  set(mosa_runtime_base " + cmake_path(std::string{runtime_dir} + "/../lib/mosa") + ")\n";
  out += "  set(mosa_runtime_default \"${mosa_runtime_base}/${mosa_os}-${mosa_arch}-${mosa_cxx}\")\nendif()\n";
  return out;
}

std::string cmake_units(const ProjectPlan& plan, const std::string& name) {
  std::string out = "# 同梱ライブラリの翻訳済みの単位（計画 Task 10）。use_module された物と文面の表だけを結ぶ。\n";
  out += "set(mosa_units)\n";
  for (std::size_t index = 0; index < plan.libraries.size(); ++index) {
    if (!plan.libraries[index].prebuilt) continue;
    const std::string variable = "MOSA_UNIT_" + std::to_string(index);
    out += "find_library(" + variable + " NAMES mosa_pl_" + plan.libraries[index].name +
           " PATHS \"${MOSA_RUNTIME_DIR}/pl\" NO_DEFAULT_PATH REQUIRED)\n";
    out += "list(APPEND mosa_units \"${" + variable + "}\")\n";
  }
  return out + "target_link_libraries(" + name + " PRIVATE ${mosa_units} \"${MOSA_RUNTIME_LIBRARY}\")\n";
}

// add_executable まで。目標の名前と原文の一覧だけが違い、同梱ライブラリの結び方は呼び手が足す。
std::string cmake_head(const std::string& name, const std::string& sources, std::string_view runtime_dir) {
  std::string out = "# mosac が出した（計画 Task 5）。手で直さない。\ncmake_minimum_required(VERSION 3.25)\n";
  out += "project(" + name + " LANGUAGES CXX)\n\nset(CMAKE_CXX_STANDARD 20)\nset(CMAKE_CXX_STANDARD_REQUIRED ON)\n";
  out += "set(CMAKE_CXX_EXTENSIONS OFF)\n";
  out += "# libmosa と同じ静的な MSVC の実行時ライブラリ（/MT）。mosac build は構成によらず /MT を渡す。\n";
  out += "if(NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)\n";
  out += "  set(CMAKE_MSVC_RUNTIME_LIBRARY \"MultiThreaded$<$<CONFIG:Debug>:Debug>\")\nendif()\n";
  out += "\n# libmosa と include/ と pl/ の場所。既定は emit した mosac の形（ビルド木かインストール）で決める。\n";
  out += cmake_runtime_default(runtime_dir);
  out += "set(MOSA_RUNTIME_DIR \"${mosa_runtime_default}\" CACHE PATH \"libmosa, include/ and pl/\")\n";
  out += "find_library(MOSA_RUNTIME_LIBRARY NAMES mosa PATHS \"${MOSA_RUNTIME_DIR}\" NO_DEFAULT_PATH REQUIRED)\n\n";
  out += "add_executable(" + name + " " + sources + ")\n";
  return out + "target_include_directories(" + name + " PRIVATE \"${MOSA_RUNTIME_DIR}/include\")\n";
}

std::string cmake_tail(const std::string& name) {
  std::string out = "# 本体と同じ旗。生成コードの日本語の注釈のため MSVC と clang-cl には /utf-8 を渡す。/EHsc は mosac build が\n";
  out += "# CMAKE_CXX_FLAGS を空にしても残るよう、ここに置く（直接の道の旗と同じ）。\n";
  out += "if(CMAKE_CXX_COMPILER_ID STREQUAL \"MSVC\" OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL \"MSVC\")\n";
  out += "  target_compile_options(" + name + " PRIVATE /EHsc /W4 /utf-8 /permissive- /Zc:__cplusplus)\nelse()\n";
  out += "  target_compile_options(" + name + " PRIVATE -Wall -Wextra -Wpedantic)\nendif()\n";
  out += "if(UNIX AND NOT APPLE)\n  target_link_options(" + name + " PRIVATE -pthread)\nendif()\n";
  out += "# 警告を誤りにするのは頼まれたときだけ。新しいコンパイラの警告で利用者のビルドを止めない。\n";
  out += "option(MOSA_WARNINGS_AS_ERRORS \"Treat warnings as errors\" OFF)\n";
  out += "if(\"$ENV{MOSA_WERROR}\" STREQUAL \"1\")\n  set(MOSA_WARNINGS_AS_ERRORS ON)\nendif()\n";
  out += "if(MOSA_WARNINGS_AS_ERRORS)\n";
  out += "  if(CMAKE_CXX_COMPILER_ID STREQUAL \"MSVC\" OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL \"MSVC\")\n";
  out += "    target_compile_options(" + name + " PRIVATE /WX)\n  else()\n";
  return out + "    target_compile_options(" + name + " PRIVATE -Werror)\n  endif()\nendif()\n";
}

}  // namespace

std::string program_unit(std::size_t position) { return "u" + std::to_string(position); }

std::string library_unit(const Impl& machine, std::uint32_t module) { return "m" + mangle(machine.atoms.name(module)); }

std::string main_text(const Impl& machine, const TranslationLog& log, const ProjectPlan& plan, bool interactive) {
  std::string out = "// mosac が出した実行ファイルの入口（計画 Task 5、Task 10）。手で直さない。\n\n";
  for (std::size_t index = 0; index < plan.units.size(); ++index) {
    out += "#include \"" + program_unit(index) + ".hpp\"  // " +
           comment_safe(machine.atoms.name(plan.units[index].module)) + "\n";
  }
  out += "\n#include \"mosa/runtime.hpp\"\n\n" + library_declarations(machine, plan);
  out += "namespace {\n\n// 読み込んだファイルの原文。鍵は根のファイルからの相対か、同梱ライブラリの library/<名前>.pl である。\n";
  const std::vector<std::size_t> owners = source_owners(log);
  const std::vector<std::uint8_t> used = used_sources(log, plan, owners);
  for (std::size_t index = 0; index < log.files.size(); ++index) {
    if (owners[index] == index && used[index] != 0) out += source_array(index, log.files[index].text);
  }
  out += "\nstd::string joined(std::span<const std::string_view> parts) {\n  std::string text;\n";
  out += "  for (const std::string_view part : parts) text += part;\n  return text;\n}\n\n}  // namespace\n\n";
  return out + main_body(machine, log, plan, interactive, owners, used);
}

std::string cmake_text(const ProjectPlan& plan, std::string_view target, std::string_view runtime_dir) {
  const std::string name{target};
  std::string sources = "main.cpp";
  for (std::size_t index = 0; index < plan.units.size(); ++index) sources += " " + program_unit(index) + ".cpp";
  // CMakeFiles.pl などの実行ファイルが生成器の作るディレクトリと衝突しないようにする（CR-08）。
  return cmake_head(name, sources, runtime_dir) +
         "set_target_properties(" + name + " PROPERTIES RUNTIME_OUTPUT_DIRECTORY \"${CMAKE_CURRENT_BINARY_DIR}/bin\")\n" +
         cmake_units(plan, name) + cmake_tail(name);
}

std::string cmake_plain_text(std::string_view target, std::string_view sources, std::string_view runtime_dir) {
  const std::string name{target};
  return cmake_head(name, std::string{sources}, runtime_dir) +
         "target_link_libraries(" + name + " PRIVATE \"${MOSA_RUNTIME_LIBRARY}\")\n" + cmake_tail(name);
}

}  // namespace mosa::codegen
