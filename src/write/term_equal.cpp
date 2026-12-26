#include "mosa/unify.hpp"
#include "mosa/writer.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa {
namespace {

std::uint32_t atom_of(Cell cell) { return static_cast<std::uint32_t>(cell.raw() >> 3); }

bool is_integer(Cell cell) { return cell.tag() == Tag::Int || cell.tag() == Tag::IntBox; }

std::optional<std::string_view> var_name(std::span<const VarName> names, Cell cell) {
  for (const VarName& var : names) {
    if (var.cell.raw() == cell.raw()) return std::string_view{var.name};
  }
  return std::nullopt;
}

bool correspond(std::uint64_t left, std::uint64_t right, std::vector<std::pair<std::uint64_t, std::uint64_t>>& pairs) {
  for (const auto& [known_left, known_right] : pairs) {
    if (known_left == left || known_right == right) return known_left == left && known_right == right;
  }
  pairs.emplace_back(left, right);
  return true;
}

struct Side {
  const Heap& heap;
  std::span<const VarName> names;
};

using Pair = std::pair<std::uint64_t, std::uint64_t>;
using Pairs = std::vector<Pair>;
// 比べ残しの組。C++ の再帰を使わず手で積む（ADR 0011）。積む順は比べる順の逆。
using Todo = std::vector<std::pair<Cell, Cell>>;

// 辿った複合項の組を覚える表。巡回する項の戻り辺と共有 DAG の合流を二度辿らないようにする。
// Str（タグ 3）と Lis（タグ 4）の生値は必ず非 0 なので、first == 0 を空枠の印にする。
class SeenPairs {
 public:
  bool insert(std::uint64_t left, std::uint64_t right) {
    assert(left != 0 && right != 0);
    if (slots_.empty()) {
      for (std::size_t index = 0; index < few_count_; ++index) {
        if (few_[index].first == left && few_[index].second == right) return false;
      }
      if (few_count_ < few_.size()) {
        few_[few_count_++] = {left, right};
        return true;
      }
      grow();
      for (const Pair& item : few_) find(slots_, item.first, item.second) = item;
      count_ = few_.size();
    }
    Pair* slot = &find(slots_, left, right);
    if (slot->first != 0) return false;
    if ((count_ + 1) * 2 > slots_.size()) {
      grow();
      slot = &find(slots_, left, right);
    }
    *slot = {left, right};
    ++count_;
    return true;
  }

 private:
  static constexpr std::size_t kInlinePairs = 64;
  static constexpr std::size_t kFirstSlots = 256;

  static Pair& find(std::vector<Pair>& slots, std::uint64_t left, std::uint64_t right) {
    std::uint64_t mixed = (left ^ (right * 0x9E3779B97F4A7C15ULL)) * 0xD6E8FEB86659FD93ULL;
    mixed ^= mixed >> 32;
    const std::size_t mask = slots.size() - 1;
    std::size_t at = static_cast<std::size_t>(mixed) & mask;
    while (slots[at].first != 0 && (slots[at].first != left || slots[at].second != right)) {
      at = (at + 1) & mask;
    }
    return slots[at];
  }

  void grow() {
    const std::size_t size = slots_.empty() ? kFirstSlots : slots_.size() * 2;
    std::vector<Pair> wider(size, Pair{0, 0});
    for (const Pair& item : slots_) {
      if (item.first != 0) find(wider, item.first, item.second) = item;
    }
    slots_.swap(wider);
  }

  std::array<Pair, kInlinePairs> few_{};
  std::size_t few_count_ = 0;
  std::vector<Pair> slots_;
  std::size_t count_ = 0;
};

bool match_vars(const Side& left_side, Cell left, const Side& right_side, Cell right, Pairs& pairs) {
  if (!left_side.heap.unbound(left) || !right_side.heap.unbound(right)) return false;
  const auto left_label = var_name(left_side.names, left);
  const auto right_label = var_name(right_side.names, right);
  if (left_label || right_label) {
    if (!left_label || !right_label || *left_label != *right_label) return false;
  }
  // 名前の一致だけでは共有を見ない。同じ REF の再出現は、対応先も同じ REF にする。
  return correspond(left.raw(), right.raw(), pairs);
}

// 複合項の名前と引数の数を比べ、初訪問の組だけ子を左から比べるよう逆順に積む。
bool push_children(const Side& left_side, Cell left, const Side& right_side, Cell right, SeenPairs& seen, Todo& todo) {
  const Heap& left_heap = left_side.heap;
  const Heap& right_heap = right_side.heap;
  if (left.tag() == Tag::Lis) {
    if (!seen.insert(left.raw(), right.raw())) return true;
    todo.emplace_back(left_heap.list_tail(left), right_heap.list_tail(right));
    todo.emplace_back(left_heap.list_head(left), right_heap.list_head(right));
    return true;
  }
  if (left_heap.functor_arity(left) != right_heap.functor_arity(right)) return false;
  if (&left_heap.atoms() == &right_heap.atoms()) {
    if (left_heap.functor_atom(left) != right_heap.functor_atom(right)) return false;
  } else {
    const auto left_name = left_heap.atoms().name(left_heap.functor_atom(left));
    const auto right_name = right_heap.atoms().name(right_heap.functor_atom(right));
    if (left_name != right_name) return false;
  }
  if (!seen.insert(left.raw(), right.raw())) return true;
  for (std::uint16_t index = left_heap.functor_arity(left); index > 0; --index) {
    todo.emplace_back(left_heap.arg(left, index - 1U), right_heap.arg(right, index - 1U));
  }
  return true;
}

bool match_one(const Side& left_side, Cell left, const Side& right_side, Cell right, Pairs& pairs, SeenPairs& seen,
               Todo& todo) {
  const Heap& left_heap = left_side.heap;
  const Heap& right_heap = right_side.heap;
  left = left_heap.deref(left);
  right = right_heap.deref(right);
  if (left_heap.unbound(left) || right_heap.unbound(right)) {
    return match_vars(left_side, left, right_side, right, pairs);
  }
  if (is_integer(left) && is_integer(right)) {
    return left_heap.integer_value(left) == right_heap.integer_value(right);
  }
  if (left.tag() != right.tag()) return false;
  if (left.tag() == Tag::Atom) return left_heap.atoms().name(atom_of(left)) == right_heap.atoms().name(atom_of(right));
  if (left.tag() == Tag::Float) {
    // writer はどの NaN も 1.5NaN と書くので、読み戻すと符号と中身が消える。== と同じく NaN 同士は同じ項に見る。
    // 単一化の same_float_term は NaN を何とも合わせないので、ここだけ先に見る（レビュー L22）。
    const double a = left_heap.float_value(left);
    const double b = right_heap.float_value(right);
    if (std::isnan(a) || std::isnan(b)) return std::isnan(a) && std::isnan(b);
    return same_float_term(a, b);
  }
  if (left.tag() == Tag::Big) return same_big_term(left_heap, left, right_heap, right);
  if (left.tag() == Tag::Lis || left.tag() == Tag::Str) {
    return push_children(left_side, left, right_side, right, seen, todo);
  }
  return false;
}

}  // namespace

bool same_term(const Heap& left_heap, Cell left, std::span<const VarName> left_names, const Heap& right_heap,
               Cell right, std::span<const VarName> right_names) {
  const Side left_side{left_heap, left_names};
  const Side right_side{right_heap, right_names};
  Pairs pairs;
  SeenPairs seen;
  Todo todo{{left, right}};
  while (!todo.empty()) {
    const auto [left_cell, right_cell] = todo.back();
    todo.pop_back();
    if (!match_one(left_side, left_cell, right_side, right_cell, pairs, seen, todo)) return false;
  }
  return true;
}

}
