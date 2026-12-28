// 計画 Task 5、Task 10。mosac emit の目録を作る。翻訳のときの読み込みは宣言だけを実行し（TranslationLog）、
// 開いたファイルの原文を main.cpp に埋め込む。単位はモジュールごとに 1 つで、名前は C++ の名前空間
// mosa_gen::u<位置> になる。位置は単位ごとに違うので、unit() の名前はぶつからない。
//
// 単位の名前の決め方（Task 5 と Task 10 の持ち越し。すべて単射）
//  - プログラムの単位の C++ の名前空間とファイル: plan_units の位置 k から mosa_gen::u<k> と u<k>.cpp、u<k>.hpp
//    （ADR 0030）。モジュール名から作ると、キーワード、入口の main.cpp、大文字小文字だけ違う名前、長すぎるファイル名に
//    なりえた（レビュー 2026-11-20 の H-27）
//  - 翻訳済みの同梱ライブラリの名前空間: mosa_gen::m<mangle(モジュール名)>。mangle は _ を _5f、ほかの非英数字を _xx に
//    するので __ を作らない
//  - プログラムの単位の NativeUnit::name と埋め込みの鍵: 根のファイルのディレクトリからの相対パス（embed_keys）
//  - 同梱ライブラリ: 埋め込みの鍵は、そのライブラリの根（library(Name) を見つけた $MOSA_LIB か lib/）からの相対パスを
//    擬似ディレクトリ library/ の下に置いた物（library/Name.pl、library/sub/util.pl。モジュールも include した物も同じ）。
//    ライブラリの名前はその鍵から library/ と .pl を除いた物（Name、sub/util）で、use_module(library(X)) の X と同じ綴り。
//    実行時は library(X) も、ライブラリの中の素のパス 'sub/util' も、この鍵に解決する（bundled_library_path、
//    locate_bundled_plain）。NativeUnit::name は library(Name)、翻訳済みの単位のファイルは pl/libmosa_pl_<Name>.a
//    （MSVC は mosa_pl_<Name>.lib）。モジュール名ではなく名前で結ぶのは、use_module(library(X)) の X がファイル名だからである
//  - 同じ鍵に 2 つのファイルが来たら（プログラムの library/x.pl と同梱の x など）翻訳の段で断る（mosac_duplicate_key）

#include "codegen.hpp"
#include "emit_state.hpp"
#include "project.hpp"

#include "mosa/messages.hpp"
#include "mosa/path_text.hpp"
#include "mosa/heap_option.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace mosa::codegen {
namespace {

DisplayNames display_names(const TranslationLog& log, std::string_view root) {
  std::error_code error;
  const auto cwd = canonical_key(std::filesystem::current_path(error));
  DisplayNames names;
  for (std::size_t index = 0; index < log.files.size(); ++index) {
    if (index == 0) {
      names.emplace_back(root);
      continue;
    }
    const auto relative = path_from_utf8(log.files[index].key).lexically_relative(cwd);
    names.push_back(relative.empty() ? log.files[index].key : utf8_from_path(relative));
  }
  return names;
}

}  // namespace

// 根のファイルのモジュール（module/2 が無ければ user）を先に、読んだほかのモジュールのファイルを後に並べる。
// 起動時は根を読むと include/1 や use_module/1 がほかのファイルを埋め込みから読むので、後の単位は付けるだけになる。
std::vector<UnitPlan> plan_units(const Impl& machine, const TranslationLog& log) {
  std::uint32_t root = machine.user_module;
  for (const Module& module : machine.modules) {
    if (module.file == log.files.front().key) root = module.name;
  }
  std::vector<UnitPlan> units{UnitPlan{root, 0}};
  for (const Module& module : machine.modules) {
    const auto file = log_file(log, module.file);
    if (module.name == root || !file || log.files[*file].library) continue;
    units.push_back(UnitPlan{module.name, *file});
  }
  return units;
}

namespace {

std::optional<std::uint32_t> module_of_key(const Impl& machine, std::string_view key) {
  for (const Module& module : machine.modules) {
    if (module.file == key) return module.name;
  }
  return std::nullopt;
}

std::string relative_or_same(const std::filesystem::path& file, const std::filesystem::path& base) {
  const std::filesystem::path relative = file.lexically_relative(base);
  return relative.empty() ? utf8_from_path(file) : utf8_from_path(relative);
}

}  // namespace

// 埋め込みの鍵。翻訳した機械の絶対パスを実行ファイルに残さない（利用者名が漏れ、同じ原文から同じ物ができなくなる）。
// プログラムのファイルは根のディレクトリ（common_root。主のファイルとプログラムのファイルの共通の祖先）からの相対、ライブラリのファイル（モジュールも include した物も）はそのライブラリの
// 根からの相対を擬似ディレクトリ library/ の下に置く。下のディレクトリも残すので、ライブラリの中の素のパス 'sub/util' が
// 実行時に library/sub/util.pl に解決して同じ鍵を引く。
// 根のディレクトリは、主のファイルとプログラムのファイルすべての共通の祖先にする。主のファイルのディレクトリからの
// 相対だと '../x.pl' の鍵ができ、実行ファイルは鍵を今の作業場所から絶対にするので、浅い場所（/）から動かすと
// ../x.pl と ../../x.pl が同じパスになり、違うファイルを読んだ（レビュー M-48）。すべてが主のディレクトリの下にある
// ふつうのプログラムでは、根は前と同じ主のディレクトリである。
std::filesystem::path common_root(const TranslationLog& log) {
  std::filesystem::path root = path_from_utf8(log.files.front().key).parent_path();
  for (const TranslationLog::File& file : log.files) {
    if (file.library) continue;
    const std::filesystem::path dir = path_from_utf8(file.key).parent_path();
    while (root != root.parent_path()) {
      const std::filesystem::path relative = dir.lexically_relative(root);
      if (!relative.empty() && *relative.begin() != "..") break;
      root = root.parent_path();
    }
  }
  return root;
}

std::vector<std::string> embed_keys(const TranslationLog& log) {
  const std::filesystem::path root_dir = common_root(log);
  std::vector<std::string> keys;
  for (const TranslationLog::File& file : log.files) {
    const std::filesystem::path path = path_from_utf8(file.key);
    if (!file.library) {
      keys.push_back(relative_or_same(path, root_dir));
      continue;
    }
    auto relative = path.lexically_relative(path_from_utf8(file.library_root));
    if (relative.empty() || *relative.begin() == "..") {
      // 探索の根の外を指すリンクでも library/ から出ないよう、要求された名前を使う（CR-07）。
      relative = path.filename();
      for (const auto& open : log.library_opens) {
        if (open.key != file.key) continue;
        auto name = path_from_utf8(open.name).lexically_normal();
        if (name.empty() || name.has_root_path() || *name.begin() == "..") continue;
        if (name.extension() != ".pl") name += ".pl";
        relative = std::move(name);
        break;
      }
    }
    keys.push_back(utf8_from_path(path_from_utf8("library") / relative));
  }
  return keys;
}

// 鍵 library/<名前>.pl の <名前>。
std::string library_name(std::string_view key) {
  std::filesystem::path relative = path_from_utf8(key).lexically_relative(path_from_utf8("library"));
  relative.replace_extension();
  return utf8_from_path(relative);
}

namespace {

// 同じ鍵で 2 つのファイルは埋め込めない（実行ファイルの中で区別できない）。先に入れた方が黙って勝つのではなく、翻訳の段で
// 両方のファイルを挙げて断る。鍵は正規化して比べる。同梱ライブラリの名前は鍵から作るので、名前の重なりも同じ比べ方で分かる。
std::optional<std::string> duplicate_diagnostic(const Impl& machine, const TranslationLog& log,
                                                const ProjectPlan& plan, const DisplayNames& names) {
  std::vector<std::string> canonical;
  for (const std::string& key : plan.keys) canonical.push_back(utf8_from_path(embedded_key(path_from_utf8(key))));
  for (std::size_t first = 0; first < canonical.size(); ++first) {
    for (std::size_t second = first + 1; second < canonical.size(); ++second) {
      if (canonical[first] != canonical[second]) continue;
      // 同一実体ファイルが素パス版（library=false）とライブラリ版（library=true）で並ぶ場合は重複ではない（BUG-09B）。
      if (log.files[first].key == log.files[second].key) continue;
      return message_text(machine, "mosac_duplicate_key", {names[first], names[second], plan.keys[second]});
    }
  }
  for (std::size_t first = 0; first < plan.libraries.size(); ++first) {
    for (std::size_t second = first + 1; second < plan.libraries.size(); ++second) {
      if (plan.libraries[first].name != plan.libraries[second].name) continue;
      const std::size_t file = plan.libraries[second].file;
      return message_text(machine, "mosac_duplicate_key", {names[plan.libraries[first].file], names[file], plan.keys[file]});
    }
  }
  return std::nullopt;
}

// 翻訳済みの単位を結ぶのは、翻訳のときに読んだ原文が mosac の隣の lib/<語幹>.pl と同じバイトのときだけ。
// $MOSA_LIB の別の版を読んだときは、単位の名前空間（モジュール名）も指紋も合わないので原文だけを同梱する。
bool shipped_identical(const ProjectOptions& options, std::string_view name, std::string_view text) {
  if (options.runtime_dir.empty()) return false;
  const std::filesystem::path shipped = path_from_utf8(options.runtime_dir) / "lib" / path_from_utf8(std::string{name} + ".pl");
  std::ifstream in{shipped, std::ios::binary};
  if (!in) return false;
  const std::string bytes{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
  return bytes == text;
}

// ライブラリとして開いたモジュールのファイル（library(_) の物と、そこから素のパスで開いた物）が同梱ライブラリ。名前は
// 鍵から（library_name）、単位の名前空間はそのファイルが宣言したモジュールから（TranslationLog::File::module）。
// Module::file から引かないのは、プログラムのファイルが後でそのモジュールを宣言して奪っても、元のファイルは起動時の
// library(_) が読むからである（前は同梱から落ちた。レビュー 2026-11-20 の H-28 の敵対的レビュー A1）。文面の表を
// 読んだ別の機械のファイルの module は、read_catalogs がこの機械の原子に写してある。
// 名前の順に並べ、同じプログラムからいつも同じ目録を出す（キャッシュの鍵）。
std::vector<LibraryPlan> plan_libraries(const TranslationLog& log, const ProjectOptions& options,
                                        std::span<const std::string> keys) {
  std::vector<LibraryPlan> libraries;
  for (std::size_t index = 0; index < log.files.size(); ++index) {
    const TranslationLog::File& file = log.files[index];
    if (!file.library || !file.module) continue;
    const std::string name = library_name(keys[index]);
    libraries.push_back(LibraryPlan{name, index, *file.module, shipped_identical(options, name, file.text)});
  }
  std::sort(libraries.begin(), libraries.end(),
            [](const LibraryPlan& left, const LibraryPlan& right) { return left.name < right.name; });
  return libraries;
}

Project fail_with(std::string diagnostic) {
  Project project;
  project.diagnostic = std::move(diagnostic);
  return project;
}

Project fail_heap(std::size_t limit) {
  Project project;
  project.heap_exhausted = true;
  project.diagnostic = render_message_fresh(default_message_language(), heap_stop_key(),
                                            std::array{heap_limit_mib_text(limit)});
  return project;
}

}  // namespace

// 実行ファイルが起動時に読むモジュール。条件の分岐の中で初めて開いたファイルのモジュール（プログラムのファイルも
// ライブラリも）は、起動時に別の分岐を取れば読まれないので入れない（ADR 0027）。
std::vector<std::uint32_t> startup_module_names(const Impl& machine, const TranslationLog& log) {
  std::vector<std::uint32_t> names;
  for (const Module& module : machine.modules) {
    const auto file = log_file(log, module.file);
    if (file && log.files[*file].in_branch) continue;
    names.push_back(module.name);
  }
  return names;
}

namespace {

bool any_opaque(const TranslationLog& log) {
  if (log.syntax_opaque) return true;
  return std::any_of(log.files.begin(), log.files.end(), [](const TranslationLog::File& file) { return file.opaque; });
}

}  // namespace

// 読めなかったファイルに節がある述語。生成関数を出さず、起動時の読み込みが IR のまま動かす。
// syntax_opaque が真のときは他モジュール修飾節が欠けうるため、非ライブラリ節も IR に落とす（BUG-09A）。
std::vector<PredKey> opaque_preds(const TranslationLog& log) {
  std::vector<PredKey> keys;
  for (const TranslationLog::Site& site : log.sites) {
    if (log.files[site.file].opaque || (log.syntax_opaque && !log.files[site.file].library)) {
      keys.push_back(site.pred);
    }
  }
  return keys;
}

namespace {

std::string joined(const std::vector<std::string>& lines) {
  std::string text;
  for (const std::string& line : lines) text += (text.empty() ? "" : "\n") + line;
  return text;
}

// 未定義の述語を呼ぶ節の警告。読めなかった項の定義は翻訳器に見えず、それを未定義と取り違えるので出さない。
std::string call_warning_text(Impl& machine, const TranslationLog& log, std::string_view path,
                              const ProjectOptions& options, const GoalDefined& goal_defined) {
  if (!options.check_calls || any_opaque(log)) return {};
  return joined(call_warnings(machine, log, display_names(log, path), goal_defined));
}

std::vector<std::string> collect_source_files(const TranslationLog& log) {
  std::vector<std::string> out;
  for (const TranslationLog::File& file : log.files) {
    if (!file.key.empty()) out.push_back(file.key);
  }
  return out;
}

Project build_project(Machine& machine, const TranslationLog& log, std::string_view path,
                      const ProjectOptions& options) {
  const Impl& impl = engine_impl(machine);
  ProjectPlan plan{plan_units(impl, log), {}, embed_keys(log)};
  plan.libraries = plan_libraries(log, options, plan.keys);
  if (const auto duplicate = duplicate_diagnostic(impl, log, plan, display_names(log, path))) return fail_with(*duplicate);
  const std::vector<PredKey> interpreted = opaque_preds(log);
  Project project;
  project.ok = true;
  project.source_files = collect_source_files(log);
  for (std::size_t index = 0; index < plan.units.size(); ++index) {
    const UnitPlan& unit = plan.units[index];
    const std::string space = program_unit(index);
    const EmitResult emitted =
        emit_module(machine, unit.module, plan.keys[unit.file], interpreted, options.trace, space);
    project.files.push_back(ProjectFile{space + ".cpp", emitted.source});
    project.files.push_back(ProjectFile{space + ".hpp", emitted.header});
  }
  for (const LibraryPlan& library : plan.libraries) {
    (library.prebuilt ? project.libraries : project.source_only).push_back(library.name);
  }
  project.files.push_back(ProjectFile{"main.cpp", main_text(impl, log, plan, options.interactive)});
  project.files.push_back(ProjectFile{"CMakeLists.txt", cmake_text(plan, target_name(path), options.runtime_dir)});
  return project;
}

// mosac emit --library lib/<名前>.pl。根のモジュールの単位 <名前>.cpp だけを出す。原文は実行ファイルの main.cpp が
// 持つので、単位は今までどおり unit(source) の形で受ける。use_module した先（library(_)）は別の単位なので出さない。
Project build_library(Machine& machine, const TranslationLog& log, std::string_view path) {
  const Impl& impl = engine_impl(machine);
  const auto module = module_of_key(impl, log.files.front().key);
  if (!module) return fail_with(message_text(impl, "mosac_library_not_module", {path}));
  const std::string name = utf8_from_path(path_from_utf8(path).stem());
  const EmitResult emitted = emit_module(machine, *module, "library(" + name + ")", opaque_preds(log), false);
  Project project;
  project.ok = true;
  project.source_files = collect_source_files(log);
  project.files.push_back(ProjectFile{name + ".cpp", emitted.source});
  return project;
}

}  // namespace

// 文面の表（ADR 0007）は、捕まえなかった例外の文面にどの実行ファイルも読む。翻訳のときにも読んで同梱の一覧に
// 入れる（推移的に library(format)、library(lists) も入る）。読めなければ mosac の隣の lib/ が無い。
// 呼ぶ側はどちらも、文面の表だけを読む別の機械を渡す（units.cpp の catalog_libraries、下の read_catalogs）。
bool load_catalogs(Machine& machine) {
  for (const std::string_view catalog : {"messages_ja", "messages_en"}) {
    if (!machine.load_program(":- use_module(library(" + std::string{catalog} + ")).\n").ok) return false;
  }
  return true;
}

// CMake の名前に使える文字だけなら原文の名前、ほかは app にする。
std::string target_name(std::string_view root) {
  const std::string stem = utf8_from_path(path_from_utf8(root).stem());
  const auto is_alpha = [](char unit) {
    return (unit >= 'a' && unit <= 'z') || (unit >= 'A' && unit <= 'Z');
  };
  bool plain = !stem.empty() && (is_alpha(stem.front()) || stem.front() == '_');
  std::string lower;
  lower.reserve(stem.size());
  for (const char unit : stem) {
    const bool digit = unit >= '0' && unit <= '9';
    plain = plain && (is_alpha(unit) || digit || unit == '_' || unit == '-');
    lower.push_back(unit >= 'A' && unit <= 'Z' ? static_cast<char>(unit - 'A' + 'a') : unit);
  }
  // CMake CMP0037 / Unix Makefiles / Ninja / Visual Studio / CTest / CPack の予約名は configure で衝突する（BUG-09C）。
  constexpr std::array<std::string_view, 19> reserved{
      "all",           "clean",      "install",       "help",
      "test",          "package",    "package_source", "edit_cache",
      "rebuild_cache", "depend",     "preinstall",    "list_install_components",
      "all_build",     "zero_check", "run_tests",     "experimental",
      "nightly",       "continuous", "nightlymemorycheck"};
  const bool taken = std::find(reserved.begin(), reserved.end(), lower) != reserved.end();
  return plain && !taken ? stem : "app";
}

std::optional<std::size_t> log_file(const TranslationLog& log, std::string_view key) {
  if (key.empty()) return std::nullopt;
  for (std::size_t index = 0; index < log.files.size(); ++index) {
    if (log.files[index].key == key) return index;
  }
  return std::nullopt;
}

std::optional<std::size_t> log_library_file(const TranslationLog& log, std::string_view key) {
  if (key.empty()) return std::nullopt;
  for (std::size_t index = 0; index < log.files.size(); ++index) {
    if (log.files[index].library && log.files[index].key == key) return index;
  }
  return std::nullopt;
}

namespace {

// 別の機械で読んだライブラリファイルを、まだ未登録のものだけ翻訳記録へ足す。
// ファイルのモジュール名のアトムはこの機械の表に写す（H-28、BUG-03）。
void merge_library_log(Impl& program, TranslationLog& log, const Impl& source, TranslationLog& extra) {
  for (TranslationLog::File& file : extra.files) {
    if (!file.library || log_library_file(log, file.key)) continue;
    if (file.module) file.module = program.atoms.intern(source.atoms.name(*file.module));
    log.files.push_back(std::move(file));
  }
  for (auto& open : extra.library_opens) {
    const bool seen = std::any_of(log.library_opens.begin(), log.library_opens.end(),
                                  [&open](const TranslationLog::LibraryOpen& item) {
                                    return item.key == open.key && item.root == open.root && item.name == open.name;
                                  });
    if (!seen) log.library_opens.push_back(std::move(open));
  }
}

// 分岐内ロードや、後続ファイルによる同名モジュールの乗っ取りがある場合は再読込が必要。
bool already_loaded_library(const Impl& program, const TranslationLog& log, std::string_view name) {
  for (const auto& open : log.library_opens) {
    if (open.name != name) continue;
    const auto file = log_library_file(log, open.key);
    if (!file) continue;
    const TranslationLog::File& entry = log.files[*file];
    if (!entry.library || entry.in_branch || !entry.module) continue;
    const Module* mod = find_module(program, *entry.module);
    if (mod == nullptr || mod->file != open.key) continue;
    if (std::find(program.prepared.begin(), program.prepared.end(), open.key) != program.prepared.end()) {
      return true;
    }
  }
  return false;
}

std::vector<std::string> pending_goal_libraries(const Impl& program, const TranslationLog& log) {
  std::vector<std::string> pending;
  for (const std::string& name : log.goal_libraries) {
    if (!already_loaded_library(program, log, name)) pending.push_back(name);
  }
  return pending;
}

bool has_import(const Module& module, std::uint32_t name, std::uint16_t arity) {
  return std::any_of(module.imports.begin(), module.imports.end(),
                     [name, arity](const Import& item) { return item.alias == name && item.arity == arity; });
}

void sort_unique_keys(std::vector<PredKey>& keys) {
  const auto less = [](const PredKey& left, const PredKey& right) {
    return std::tie(left.module, left.name, left.arity) < std::tie(right.module, right.name, right.arity);
  };
  const auto same = [](const PredKey& left, const PredKey& right) {
    return std::tie(left.module, left.name, left.arity) == std::tie(right.module, right.name, right.arity);
  };
  std::sort(keys.begin(), keys.end(), less);
  keys.erase(std::unique(keys.begin(), keys.end(), same), keys.end());
}

// 別 Machine で読んだゴールライブラリが定義・宣言・取り込みした述語を、プログラム側にあるアトムだけへ写して返す。
// 呼び出し警告（call_warnings）だけが参照し、プログラムのモジュール表・アトム表・指紋は一切変更しない。
GoalDefined collect_goal_defined(const Impl& source, const Impl& program) {
  GoalDefined defined;
  const auto add_to = [&source, &program](std::vector<PredKey>& dest, std::uint32_t module, std::uint32_t name,
                                          std::uint16_t arity) {
    const auto mapped_mod = program.atoms.find(source.atoms.name(module));
    const auto mapped_name = program.atoms.find(source.atoms.name(name));
    if (mapped_mod && mapped_name) dest.push_back(PredKey{*mapped_mod, *mapped_name, arity});
  };
  std::vector<std::pair<std::uint32_t, std::uint16_t>> user_defs;
  for (const Predicate& pred : source.predicates) {
    if (pred.abolished) continue;
    add_to(defined.predicates, pred.module, pred.name, pred.arity);
    if (pred.module == source.user_module) user_defs.emplace_back(pred.name, pred.arity);
  }
  for (const SharedPred& item : source.declared) {
    add_to(defined.declared, item.module, item.name, item.arity);
  }
  for (const Module& module : source.modules) {
    for (const Import& imp : module.imports) {
      const Predicate* target = find_pred(source, PredKey{imp.from, imp.name, imp.arity});
      if (is_builtin_procedure(source, imp.name, imp.arity) || (target != nullptr && !target->abolished)) {
        add_to(defined.predicates, module.name, imp.alias, imp.arity);
      }
    }
    if (module.default_import == source.user_module && module.name != source.user_module) {
      for (const auto& [name, arity] : user_defs) {
        if (!has_import(module, name, arity)) add_to(defined.predicates, module.name, name, arity);
      }
    }
  }
  sort_unique_keys(defined.predicates);
  sort_unique_keys(defined.declared);
  return defined;
}

// ゴールに字面で書いた library(N) を別の機械で読み、同梱ファイルと定義述語だけを集める（BUG-03）。
// プログラムの機械で読むと同名の利用者モジュール・ルートモジュール・multifile 述語の指紋を上書きする。
GoalDefined read_goal_libraries(Impl& program, TranslationLog& log, std::size_t heap_limit) {
  std::vector<std::string> pending = pending_goal_libraries(program, log);
  if (pending.empty()) return {};
  TranslationLog goal_log;  // 機械より先に作り、例外時にも機械が先に消えるようにする
  goal_log.goal_libraries = std::move(pending);
  auto machine = Machine::create(heap_limit);
  Impl& impl = engine_impl(*machine);
  {
    TranslationScope scope(impl, goal_log);
    load_goal_libraries(impl);
  }
  merge_library_log(program, log, impl, goal_log);
  return collect_goal_defined(impl, program);
}

// 文面の表はプログラムの機械では読まない。読むと利用者のモジュール lists、format、messages_* を lib/ の物が置き換え、
// plan_units がそれをライブラリとして飛ばすので、利用者のモジュールの単位が出なかった（レビュー 2026-11-20 の H-28）。
// 実行時も文面は別の render_only の機械で作る（ADR 0007 の改訂 3）。別の機械で表と、表の節に字面で書いたゴールの
// ライブラリ（問い 2 の A。実行時の文面の機械がその節を動かす。前は捨てた。H-28 の敵対的レビュー A5）を読み、
// プログラムがまだ開いていないファイルだけを記録の後ろに足す。ファイルのモジュール名はこの機械の原子に写す。
// 節の位置（sites）は足さない。ライブラリのファイルの位置は警告が飛ばし（check.cpp）、別の機械の原子で書いた PredKey は
// この機械では読めない。
std::optional<std::string> read_catalogs(Impl& program, TranslationLog& log, std::size_t heap_limit) {
  TranslationLog catalog_log;  // 機械より先に作り、機械が先に消えるようにする（機械は記録を指している）
  auto machine = Machine::create(heap_limit);
  Impl& impl = engine_impl(*machine);
  bool loaded = false;
  {
    TranslationScope scope(impl, catalog_log);
    loaded = load_catalogs(*machine);
    if (loaded) load_goal_libraries(impl);
  }
  if (!loaded) return message_text(program, "mosac_catalog_missing", {std::string{machine->diagnostic()}});
  merge_library_log(program, log, impl, catalog_log);
  return std::nullopt;
}

}  // namespace

Project translate_program(std::string_view path, const ProjectOptions& options) {
  // Machine::create から警告整形・build_project（ClauseText 含む）まで全体を捕捉し、std::terminate を防ぐ（BUG-10C）。
  try {
    TranslationLog log;  // 機械より先に作り、例外時や早期 return 時にも機械が先に消えるようにする
    GoalDefined goal_defined;
    auto machine = Machine::create(options.heap_limit);
    Impl& impl = engine_impl(*machine);
    {
      TranslationScope scope(impl, log);
      if (!machine->consult(path)) return fail_with(std::string{machine->diagnostic()});
      // 実行ファイルが起動時に読むのは、プログラム自身の読み込みが読んだ物だけ。下のゴールのライブラリは、実行時には
      // 呼ばれたときに読む。そのモジュールへの M:G を生成コードが結ぶと、mosa なら existence_error(module, M)
      // の呼び出しが existence_error(procedure, M:G) になるので、結ぶのはここまでにあったモジュールだけにする。
      impl.startup_modules = startup_module_names(impl, log);
      // ゴールに字面で書いた library(N) も同梱の閉包に入れる（問い 2 の A）。--library の単位は use_module した先を
      // 出さないので読まない。同名の利用者モジュールや multifile 指紋を壊さないよう別の機械で読む（H-28、BUG-03）。
      if (!options.library) goal_defined = read_goal_libraries(impl, log, options.heap_limit);
      if (!options.library) {
        if (auto missing = read_catalogs(impl, log, options.heap_limit)) return fail_with(std::move(*missing));
      }
    }
    if (log.files.empty()) return fail_with(message_text(impl, "cannot_open_file", {path}));
    // export の不整合はプログラムの誤りなので止める。未定義の呼び出しは警告にして翻訳を続け、実行ファイルは mosa と
    // 同じく呼んだときに existence_error か unknown の旗のとおりに動く（レビュー L12、持ち主の決定 A）。
    const std::string warnings = call_warning_text(impl, log, path, options, goal_defined);
    // 取らなかった分岐を持つファイルのモジュールの公開の未定義は、その分岐が定義するかもしれないので止めずに
    // 警告にする（ADR 0027）。読めなかった項があって呼び出しの警告を出さないときも、これは出す。
    const std::string untaken = joined(export_warnings(impl, log, display_names(log, path), true));
    std::string diagnostic = joined(export_warnings(impl, log, display_names(log, path), false));
    Project project = !diagnostic.empty() ? fail_with(std::move(diagnostic))
                      : options.library   ? build_library(*machine, log, path)
                                          : build_project(*machine, log, path, options);
    // 止まったときは止めた理由を先に読ませ、呼び出しの警告はその後ろに足す（L12 の敵対的レビュー A8）。
    if (!project.ok && !warnings.empty()) project.diagnostic += "\n" + warnings;
    if (project.ok) project.warnings = untaken + (untaken.empty() || warnings.empty() ? "" : "\n") + warnings;
    return project;
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    return fail_heap(options.heap_limit);
  }
}

}  // namespace mosa::codegen
