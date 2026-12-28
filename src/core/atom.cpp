#include "mosa/atom.hpp"

// ResourceLimit の宣言だけが要る（intern の上限）。Heap 本体は使わない。
#include "mosa/heap.hpp"
#include "utf8.hpp"

#include <cstdlib>
#include <limits>
#include <string>
#include <utility>

namespace mosa {
namespace {

bool is_scalar(char32_t code) { return code <= 0x10FFFFU && (code < 0xD800U || code > 0xDFFFU); }

bool all_ascii(std::string_view text) {
  for (const char ch : text) {
    if (static_cast<unsigned char>(ch) >= 0x80U) return false;
  }
  return true;
}

}  // namespace

void append_utf8_code(std::string& text, char32_t code) {
  // 文字は常に 1 つの Unicode スカラ値（SPEC 第 4 節）。非スカラ値から不正 UTF-8 を作らないよう Release でも止める。
  if (!is_scalar(code)) [[unlikely]] std::abort();
  const auto push = [&text](unsigned int byte) {
    text.push_back(static_cast<char>(static_cast<unsigned char>(byte)));
  };
  if (code <= 0x7FU) {
    push(static_cast<unsigned int>(code));
    return;
  }
  if (code <= 0x7FFU) {
    push(0xC0U | static_cast<unsigned int>(code >> 6));
    push(0x80U | (static_cast<unsigned int>(code) & 0x3FU));
    return;
  }
  if (code <= 0xFFFFU) {
    push(0xE0U | static_cast<unsigned int>(code >> 12));
    push(0x80U | ((static_cast<unsigned int>(code) >> 6) & 0x3FU));
    push(0x80U | (static_cast<unsigned int>(code) & 0x3FU));
    return;
  }
  push(0xF0U | static_cast<unsigned int>(code >> 18));
  push(0x80U | ((static_cast<unsigned int>(code) >> 12) & 0x3FU));
  push(0x80U | ((static_cast<unsigned int>(code) >> 6) & 0x3FU));
  push(0x80U | (static_cast<unsigned int>(code) & 0x3FU));
}

AtomTable::AtomTable() {
  // 0 番は使わない。最初の intern が 1 になる。
  names_.emplace_back();
  ascii_.push_back(0);
}

AtomTable::AtomTable(const AtomTable& other) : names_(other.names_), ascii_(other.ascii_) {
  ids_.reserve(names_.size());
  for (std::size_t id = 1; id < names_.size(); ++id) {
    ids_.emplace(std::string_view{names_[id]}, static_cast<std::uint32_t>(id));
  }
}

AtomTable& AtomTable::operator=(const AtomTable& other) {
  if (this == &other) return *this;
  AtomTable copy(other);
  swap(copy);
  return *this;
}

AtomTable::AtomTable(AtomTable&& other) : AtomTable() { swap(other); }

// 元には自分の前の表が残る。どちらも番号 0 を欠番にした表のまま。
AtomTable& AtomTable::operator=(AtomTable&& other) noexcept {
  if (this != &other) swap(other);
  return *this;
}

void AtomTable::swap(AtomTable& other) noexcept {
  names_.swap(other.names_);
  ascii_.swap(other.ascii_);
  ids_.swap(other.ids_);
}

std::optional<std::uint32_t> AtomTable::find(std::string_view text) const {
  const auto found = ids_.find(text);
  if (found == ids_.end()) return std::nullopt;
  return found->second;
}

std::uint32_t AtomTable::intern(std::string_view text) {
  const auto found = ids_.find(text);
  if (found != ids_.end()) return found->second;
  // 2^32 個目で番号が巻き戻ると別の原子と同じ番号になる。slot_number と同じく止める（全体レビュー推奨4）。
  if (names_.size() > std::numeric_limits<std::uint32_t>::max()) throw ResourceLimit("heap_limit");
  const auto id = static_cast<std::uint32_t>(names_.size());
  // 3 つの入れ物は一緒に伸びるか、どれも伸びない（レビュー M-01）。どの push_back と emplace も確保で投げうるが、
  // 投げたものは何も変えない（強い保証）ので、先に伸びたものだけを戻す。片方だけ長いと、番号が飛び、ascii(id) が
  // ascii_ の終わりの先を読む。テスト: tests/cpp/atom_alloc_test.cpp。
  names_.emplace_back(text);
  try {
    ascii_.push_back(all_ascii(text) ? 1 : 0);
    ids_.emplace(std::string_view{names_.back()}, id);
  } catch (...) {
    if (ascii_.size() == names_.size()) ascii_.pop_back();
    names_.pop_back();
    throw;
  }
  return id;
}

std::uint32_t AtomTable::intern_char(char32_t code) {
  std::string text;
  append_utf8_code(text, code);
  return intern(text);
}

bool AtomTable::valid(std::uint32_t id) const { return id > 0 && id < names_.size(); }

bool AtomTable::ascii(std::uint32_t id) const { return valid(id) && ascii_[id] != 0; }

std::string_view AtomTable::name(std::uint32_t id) const {
  if (!valid(id)) return {};
  return names_[id];
}

}
