#include "internal.hpp"

#include "mosa/library_path.hpp"
#include "mosa/path_text.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace mosa {
namespace {

// ディレクトリはソースではない。開けない名前へ .pl を足す前に、普通のファイルだけを受ける。
bool is_source_file(const std::filesystem::path& path) {
  std::error_code error;
  return std::filesystem::is_regular_file(path, error) && !error;
}

}  // namespace

// 相対パスは、今読んでいるファイルのディレクトリから開く。文字だけの load は、渡されたパスのまま。
std::filesystem::path resolve_include(std::string_view directory, std::string_view atom) {
  const std::filesystem::path file = path_from_utf8(atom);
  if (file.is_absolute() || directory.empty()) return file;
  return path_from_utf8(directory) / file;
}

std::filesystem::path canonical_key(const std::filesystem::path& file) {
  std::error_code error;
  const auto canonical = std::filesystem::weakly_canonical(file, error);
  if (!error) return canonical;
  return embedded_key(file);
}

std::filesystem::path embedded_key(const std::filesystem::path& file) {
  std::error_code error;
  const auto absolute = std::filesystem::absolute(file, error);
  if (!error) return absolute.lexically_normal();
  return file.lexically_normal();
}

// Logtalk の ensure_loaded(file_1) は file_1.pl を指す。名前のまま開けるときはそれを使う。
// 既に拡張子がある名前は file.pl.pl にしない。開けない診断は、渡されたパスのまま残す。
std::filesystem::path prolog_source_path(const std::filesystem::path& file) {
  if (is_source_file(file) || !file.extension().empty()) return file;
  auto with_pl = file;
  with_pl.replace_extension(".pl");
  if (is_source_file(with_pl)) return with_pl;
  return file;
}

namespace {

const EmbeddedSource* embedded_of(const Impl& machine, const std::filesystem::path& file) {
  if (machine.embedded.empty()) return nullptr;
  const auto key = utf8_from_path(embedded_key(file));
  for (const EmbeddedSource& source : machine.embedded) {
    if (source.key == key) return &source;
  }
  return nullptr;
}

}  // namespace

std::string source_key(const Impl& machine, const std::filesystem::path& file) {
  if (const auto* source = embedded_of(machine, file)) return source->key;
  return utf8_from_path(canonical_key(file));
}

bool link_matches(const SourceLink& link, rt::SourceKind kind, std::string_view name) {
  if (link.kind != kind) return false;
  if (kind == rt::SourceKind::Library) return same_library_name(link.name, name);
  return link.name == name;
}

// 兄弟のファイルに同じ use_module(alias) があっても、開いた先はファイルごとに違いうる。
// 親リンクが無いときは（親ファイルの無い実行時ゴールを含む）マシン単位のリンクへ戻る。
std::optional<std::filesystem::path> linked_source(const Impl& machine, std::span<const std::string> opening,
                                                  rt::SourceKind kind, std::string_view name) {
  if (!opening.empty()) {
    for (const auto& source : machine.embedded) {
      if (source.key != opening.back()) continue;
      for (const SourceLink& link : source.links) {
        if (link_matches(link, kind, name)) return path_from_utf8(link.key);
      }
      break;
    }
  }
  for (const SourceLink& link : machine.embedded_links) {
    if (link_matches(link, kind, name)) return path_from_utf8(link.key);
  }
  return std::nullopt;
}

// 既読なら開き直さないので、読み込みに入る前に別名も記録する。実際に読めなかった先は生成時に除く。
void note_source_link(Impl& machine, rt::SourceKind kind, std::string_view name, const std::filesystem::path& file) {
  TranslationLog* log = machine.translation;
  if (log == nullptr || log->current >= log->files.size()) return;
  auto& links = log->files[log->current].links;
  for (const SourceLink& link : links) {
    if (link.kind == kind && link.name == name) return;
  }
  links.push_back(SourceLink{kind, std::string{name}, utf8_from_path(canonical_key(file))});
}

std::optional<std::filesystem::path> directive_path(Impl& machine, std::span<const std::string> opening,
                                                    std::string_view directory, std::string_view name,
                                                    rt::SourceKind kind) {
  // 読み込み済みの照合や .pl の補完でも OS が途中で切り詰めた名前を使わせない。
  if (name.find('\0') != std::string_view::npos) return std::nullopt;
  if (const auto linked = linked_source(machine, opening, kind, name)) return *linked;
  auto file = resolve_include(directory, name);
  if (kind == rt::SourceKind::File) file = source_path(machine, file);
  if (!opening.empty()) note_source_link(machine, kind, name, file);
  return file;
}

// ディレクトリ配下かをパス要素単位で判定する（文字列比較による隣接ディレクトリ誤許可を防ぐ）。
bool path_within_dir(const std::filesystem::path& file, const std::filesystem::path& dir) {
  auto file_it = file.begin();
  for (auto dir_it = dir.begin(); dir_it != dir.end(); ++dir_it, ++file_it) {
    if (file_it == file.end() || *file_it != *dir_it) return false;
  }
  return true;
}

bool sandbox_path_allowed(const Impl& machine, const std::filesystem::path& file) {
  const auto target = canonical_key(file);
  for (const auto& dir : library_search_dirs()) {
    if (path_within_dir(target, canonical_key(dir))) return true;
  }
  for (const auto& dir : machine.allowed_read_dirs) {
    if (path_within_dir(target, canonical_key(dir))) return true;
  }
  return false;
}

// 実行ファイルは埋め込んだ原文を先に引く（計画 Task 5）。埋め込みが無ければファイルを読む。
// consult の原文は通常ファイルだけ（全体レビュー推奨2、持ち主の選択 B）。装置や名前付きパイプは終わりが
// 無いことがあり、全体読みがメモリを食い続けた。大きさはヒープ上限のバイト予算で止める。原文そのものは
// 節になればヒープへ入るので、予算を超える原文はどのみち上限に当たる。
std::optional<std::string> read_source(const Impl& machine, const std::filesystem::path& file) {
  if (const EmbeddedSource* source = embedded_of(machine, file)) return source->text;
  if (machine.sandbox_no_file_load && !sandbox_path_allowed(machine, file)) return std::nullopt;
  // ifstream はディレクトリも開けることがあり、consult が空のファイルとして黙って成功した（レビュー L5）。
  std::error_code kind;
  if (!std::filesystem::is_regular_file(file, kind) || kind) return std::nullopt;
  const std::size_t budget = heap_byte_budget(machine.heap.limit());
  std::error_code size_code;
  const auto size = std::filesystem::file_size(file, size_code);
  if (size_code) return std::nullopt;
  if (size > budget) throw ResourceLimit("heap_limit");
  std::ifstream input{file, std::ios::binary};
  if (!input) return std::nullopt;
  std::string text;
  text.reserve(static_cast<std::size_t>(size));
  std::array<char, 65536> chunk{};
  while (input) {
    input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    const auto got = static_cast<std::size_t>(input.gcount());
    if (got == 0) break;
    // 読む間に伸びた分も予算で止める。
    if (got > budget - std::min(budget, text.size())) throw ResourceLimit("heap_limit");
    text.append(chunk.data(), got);
  }
  return text;
}

// 翻訳のときに .pl を足して開いた名前は、起動した場所にファイルが無くても同じパスにする。
std::filesystem::path source_path(const Impl& machine, const std::filesystem::path& file) {
  if (embedded_of(machine, file) != nullptr || !file.extension().empty()) return file;
  auto with_pl = file;
  with_pl.replace_extension(".pl");
  if (embedded_of(machine, with_pl) != nullptr) return with_pl;
  // サンドボックス時は許可領域外の .pl 存在判定（オラクル）を避ける。
  if (machine.sandbox_no_file_load && !sandbox_path_allowed(machine, file) && !sandbox_path_allowed(machine, with_pl)) {
    return file;
  }
  return prolog_source_path(file);
}

}  // namespace mosa
