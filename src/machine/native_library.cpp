// 同梱ライブラリ（計画 Task 10、ADR 0009 Review Focus 5）。mosac の実行ファイルは lib/*.pl の翻訳済みの単位と原文を
// 持ち、use_module(library(Name)) は SPEC 第5節の探索（$MOSA_LIB、実行ファイルの横の lib/）より先にこの一覧を引く。
// 一覧はプロセスで 1 つにする。文面のために作る新しいマシン（render_message_fresh）も同じカタログを読めなければ、
// 単独の実行ファイルの heap_limit や cannot_open_file の文面が鍵のままになる。
// 原文は擬似パス library/<Name>.pl で埋め込み、読み込み器のファイルの仕組み（prepared、Module::file、include/1 の
// 相対パス）をそのまま使う。読み終えたら単位を付ける（ADR 0009「load_source が返った後」）。
// ライブラリの中の素のパスの use_module(util) も、同じ擬似ディレクトリ library/ に解決するので同じ一覧で引く。
// テスト: tests/mosac/standalone_test.cmake（standalone_use_lists、standalone_uncaught_message、standalone_plain_use）、
// tests/cpp/native_test.cpp（check_bundled_library）

#include "internal.hpp"

#include "mosa/path_text.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mosa {
namespace {

struct BundledLibrary {
  std::string name;
  std::vector<std::string> aliases;
  std::string source;  // 一覧が原文を持つ。生成した main の文字列の寿命に頼らない
  // NativeUnit の全文字列と配列を自己所有し、呼び出し元の一時バッファ解放後もダングリング span を残さない。
  std::deque<std::string> texts;
  std::vector<rt::NativeEntry> entries;
  std::vector<std::string_view> atoms;
  std::vector<rt::NativeCallee> calls;
  std::deque<std::vector<std::uint32_t>> dispatch_states;
  std::deque<std::vector<rt::DispatchSpec>> dispatch_specs;
  std::vector<std::span<const rt::DispatchSpec>> dispatches;
  std::optional<rt::NativeUnit> unit;
};

// deque にするのは、unit 内の string_view と span が自前ストレージを指すからである。vector は伸びるときに要素を
// 移すので先に入れたライブラリの参照が宙に浮く。deque は emplace_back で要素の番地を変えない。
std::deque<BundledLibrary>& bundled_libraries() {
  static std::deque<BundledLibrary> libraries;
  return libraries;
}

std::string_view own_text(BundledLibrary& target, std::string_view text) {
  target.texts.emplace_back(text);
  return target.texts.back();
}

void store_unit(BundledLibrary& target, const rt::NativeUnit& unit) {
  const std::string_view owned_name = own_text(target, unit.name);
  target.entries.reserve(unit.entries.size());
  for (const rt::NativeEntry& entry : unit.entries) {
    target.entries.push_back(rt::NativeEntry{own_text(target, entry.module), own_text(target, entry.name),
                                             entry.arity, entry.fingerprint, entry.proc});
  }
  target.atoms.reserve(unit.atoms.size());
  for (const std::string_view atom : unit.atoms) target.atoms.push_back(own_text(target, atom));
  target.calls.reserve(unit.calls.size());
  for (const rt::NativeCallee& call : unit.calls) {
    target.calls.push_back(rt::NativeCallee{own_text(target, call.module), own_text(target, call.name), call.arity});
  }
  target.dispatches.reserve(unit.dispatches.size());
  for (const std::span<const rt::DispatchSpec> table : unit.dispatches) {
    auto& owned_table = target.dispatch_specs.emplace_back();
    owned_table.reserve(table.size());
    for (const rt::DispatchSpec& spec : table) {
      auto& owned_states = target.dispatch_states.emplace_back(spec.states.begin(), spec.states.end());
      owned_table.push_back(rt::DispatchSpec{spec.kind, spec.arity, spec.atom_slot, spec.bits, owned_states});
    }
    target.dispatches.emplace_back(owned_table);
  }
  target.unit = rt::NativeUnit{owned_name, target.source, unit.tag, target.entries, target.atoms, target.calls,
                               target.dispatches};
}

// library('lists.pl') も library(lists) も同じ lists.pl を指す（find_library と同じ規則）。
std::string library_stem(std::string_view name) {
  if (name.size() > 3 && name.ends_with(".pl")) return std::string{name.substr(0, name.size() - 3)};
  return std::string{name};
}

BundledLibrary* find_bundled(std::string_view name) {
  for (BundledLibrary& library : bundled_libraries()) {
    if (same_library_name(library.name, name)) return &library;
    for (const std::string& alias : library.aliases) {
      if (same_library_name(alias, name)) return &library;
    }
  }
  return nullptr;
}

void add_bundled(std::string_view name, std::string_view source, std::optional<rt::NativeUnit> unit) {
  // 同じ名前は後から足した物が勝たない。先に入れた一覧のまま、原文とメタデータの寿命をプロセス側で保つ。
  if (find_bundled(name) != nullptr) return;
  BundledLibrary& added = bundled_libraries().emplace_back();
  added.name = library_stem(name);
  added.source = std::string{source};
  if (unit) store_unit(added, *unit);
}

}  // namespace

// 名前はパスとして比べる。library('sub/util') と鍵から作った名前 sub/util が同じ物を指し、Windows の \ も同じになる。
bool same_library_name(std::string_view left, std::string_view right) {
  return path_from_utf8(library_stem(left)).lexically_normal() == path_from_utf8(library_stem(right)).lexically_normal();
}

bool has_bundled_library(std::string_view name) { return find_bundled(name) != nullptr; }

std::filesystem::path bundled_library_path(std::string_view name) {
  return path_from_utf8("library") / path_from_utf8(library_stem(name) + ".pl");
}

std::optional<std::filesystem::path> locate_bundled_library(Impl& machine, std::string_view name) {
  const BundledLibrary* library = find_bundled(name);
  if (library == nullptr) return std::nullopt;
  // 別名のまま原文を登録するとファイルの既読判定や、そこからの相対読み込みが実体とずれる。
  const std::filesystem::path file = bundled_library_path(library->name);
  const std::string key = utf8_from_path(embedded_key(file));
  const bool embedded = std::any_of(machine.embedded.begin(), machine.embedded.end(),
                                    [&](const EmbeddedSource& source) { return source.key == key; });
  if (!embedded) machine.embedded.push_back(EmbeddedSource{key, library->source});
  return file;
}

// 擬似ディレクトリ library/ からの相対（.pl を除く）が名前。下のディレクトリの 'sub/util' も sub/util として引く。
// source_path は埋め込みに無い名前に .pl を足さない（ディスクにも無いので）ので、ここで足してから比べる。
std::optional<std::string> locate_bundled_plain(Impl& machine, std::filesystem::path& file) {
  std::filesystem::path with_pl = file;
  if (with_pl.extension().empty()) with_pl.replace_extension(".pl");
  std::filesystem::path relative = embedded_key(with_pl).lexically_relative(embedded_key(path_from_utf8("library")));
  if (relative.empty() || *relative.begin() == std::filesystem::path{".."}) return std::nullopt;
  relative.replace_extension();
  const std::string name = utf8_from_path(relative);
  if (find_bundled(name) == nullptr) return std::nullopt;
  file = *locate_bundled_library(machine, name);
  return name;
}

void attach_bundled_library(Impl& machine, std::string_view name) {
  const BundledLibrary* library = find_bundled(name);
  if (library == nullptr || !library->unit) return;
  // 親の読み込みが失敗しても、同梱単位の原文と表は変わらない。再試行では既存の表に呼び先を結び直す。
  // 同じ UnitTag で異なる表を渡せる install_unit とは、一覧の中の NativeUnit 自身の番地で区別する。
  const rt::NativeUnit& unit = *library->unit;
  for (const rt::UnitState& state : machine.native_units) {
    if (state.bundled == &unit) {
      attach_native_unit(machine, state.slot, unit);
      return;
    }
  }
  const std::size_t slot = prepare_native_unit(machine, unit);
  machine.native_units[slot].bundled = &unit;
  attach_native_unit(machine, slot, unit);
}

namespace rt {

void bundle_library(std::string_view name, std::string_view source) { add_bundled(name, source, std::nullopt); }

void bundle_library(std::string_view name, const NativeUnit& unit) { add_bundled(name, unit.source, unit); }

void bundle_library_alias(std::string_view name, std::string_view target) {
  if (find_bundled(name) != nullptr) return;
  if (BundledLibrary* library = find_bundled(target)) library->aliases.emplace_back(name);
}

}  // namespace rt

}  // namespace mosa
