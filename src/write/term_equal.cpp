#include "../core/pair_memo.hpp"
#include "mosa/unify.hpp"
#include "mosa/writer.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mosa {
namespace {

std::uint32_t atom_of(Cell cell) { return static_cast<std::uint32_t>(cell.raw() >> 3); }

bool is_integer(Cell cell) { return cell.tag() == Tag::Int || cell.tag() == Tag::IntBox; }

bool same_atom(const Heap& left_heap, std::uint32_t left_id, const Heap& right_heap, std::uint32_t right_id) {
  if (&left_heap.atoms() == &right_heap.atoms()) return left_id == right_id;
  return left_heap.atoms().name(left_id) == right_heap.atoms().name(right_id);
}

std::size_t saturating_add(std::size_t a, std::size_t b) {
  return b > std::numeric_limits<std::size_t>::max() - a ? std::numeric_limits<std::size_t>::max() : a + b;
}

std::size_t saturating_mul(std::size_t a, std::size_t b) {
  if (b != 0 && a > std::numeric_limits<std::size_t>::max() / b) return std::numeric_limits<std::size_t>::max();
  return a * b;
}

using Pair = std::pair<std::uint64_t, std::uint64_t>;

// C++ の再帰を使わず複合項の子を 1 つずつ辿る歩行枠（ADR 0011、order.cpp の compare_deep と同じ方式）。
// 全引数を一括で積まないため、高アリティの循環項でも枠数は訪問した複合項の組数を超えない。
struct Frame {
  Cell left;
  Cell right;
  std::uint16_t next;
  std::uint16_t arity;
};

using Frames = std::vector<Frame>;

Cell child_of(const Heap& heap, Cell cell, std::uint16_t index) {
  if (cell.tag() == Tag::Lis) return index == 0 ? heap.list_head(cell) : heap.list_tail(cell);
  return heap.arg(cell, index);
}

struct Side {
  const Heap& heap;
  std::span<const VarName> names;
  std::optional<std::unordered_map<std::uint64_t, std::string_view>> name_index;

  // 名前表が小さい間は確保を避けて線形に探し、大きいときだけ先頭優先の索引を 1 度作る。
  std::optional<std::string_view> name_of(Cell cell) {
    if (names.empty()) return std::nullopt;
    if (names.size() <= kLinearNames) {
      for (const VarName& var : names) {
        if (heap.deref(var.cell).raw() == cell.raw()) return std::string_view{var.name};
      }
      return std::nullopt;
    }
    if (!name_index) {
      name_index.emplace();
      name_index->reserve(names.size());
      for (const VarName& var : names) {
        const Cell target = heap.deref(var.cell);
        if (heap.unbound(target)) name_index->emplace(target.raw(), std::string_view{var.name});
      }
    }
    const auto found = name_index->find(cell.raw());
    if (found == name_index->end()) return std::nullopt;
    return found->second;
  }

 private:
  static constexpr std::size_t kLinearNames = 32;
};

// 変数の全単射対応。少ない間はインライン配列で確保を避け、増えたら双方向の表で O(1) 判定する。
class VarPairs {
 public:
  bool match(std::uint64_t left, std::uint64_t right) {
    if (!left_to_right_) {
      for (std::size_t index = 0; index < few_count_; ++index) {
        if (few_[index].first == left || few_[index].second == right) {
          return few_[index].first == left && few_[index].second == right;
        }
      }
      if (few_count_ < few_.size()) {
        few_[few_count_++] = {left, right};
        return true;
      }
      promote();
    }
    const auto found_left = left_to_right_->find(left);
    const auto found_right = right_to_left_->find(right);
    if (found_left != left_to_right_->end() || found_right != right_to_left_->end()) {
      return found_left != left_to_right_->end() && found_right != right_to_left_->end() &&
             found_left->second == right && found_right->second == left;
    }
    left_to_right_->emplace(left, right);
    right_to_left_->emplace(right, left);
    return true;
  }

 private:
  static constexpr std::size_t kInlinePairs = 64;

  void promote() {
    left_to_right_.emplace();
    right_to_left_.emplace();
    for (const Pair& item : few_) {
      left_to_right_->emplace(item.first, item.second);
      right_to_left_->emplace(item.second, item.first);
    }
  }

  std::array<Pair, kInlinePairs> few_{};
  std::size_t few_count_ = 0;
  std::optional<std::unordered_map<std::uint64_t, std::uint64_t>> left_to_right_;
  std::optional<std::unordered_map<std::uint64_t, std::uint64_t>> right_to_left_;
};

// 辿った複合項の組を覚える表。巡回する項の戻り辺と共有 DAG の合流を二度辿らないようにする。
// Str（タグ 3）と Lis（タグ 4）の生値は必ず非 0 なので、first == 0 を空枠の印にする。
// 使用中ヒープ語数を超えた組表と歩行枠のバイト数は PairNumbers と同様に上限に数える（ADR 0010 改訂 6）。
class SeenPairs {
 public:
  enum class Visit : std::uint8_t { Seen, Added, Mismatch };

  SeenPairs(const Heap& left_heap, const Heap& right_heap) : left_heap_(left_heap), right_heap_(right_heap) {}

  // 既訪問なら match_head を呼ばず Seen を返し、初訪問は match_head が真のときだけ登録・拡張する。
  template <class MatchHead>
  Visit visit(std::uint64_t left, std::uint64_t right, std::size_t stack_bytes, MatchHead&& match_head) {
    assert(left != 0 && right != 0);
    if (slots_.empty()) {
      for (std::size_t index = 0; index < few_count_; ++index) {
        if (few_[index].first == left && few_[index].second == right) return Visit::Seen;
      }
      if (!match_head()) return Visit::Mismatch;
      if (few_count_ < few_.size()) {
        few_[few_count_++] = {left, right};
        return Visit::Added;
      }
      grow(stack_bytes);
      for (const Pair& item : few_) slots_[find_index(slots_, item.first, item.second)] = item;
      count_ = few_.size();
      slots_[find_index(slots_, left, right)] = {left, right};
      ++count_;
      return Visit::Added;
    }
    std::size_t at = find_index(slots_, left, right);
    if (slots_[at].first != 0) return Visit::Seen;
    if (!match_head()) return Visit::Mismatch;
    if ((count_ + 1) * 2 > slots_.size()) {
      grow(stack_bytes);
      at = find_index(slots_, left, right);
    }
    slots_[at] = {left, right};
    ++count_;
    return Visit::Added;
  }

  // 64 組を超えて歩行枠スタックが伸びるとき、表の現在バイト数と合わせたピークを上限に照らす。
  void charge_stack(std::size_t stack_bytes) const {
    if (slots_.empty()) return;
    charge(saturating_add(slots_.size() * sizeof(Pair), stack_bytes));
  }

 private:
  static constexpr std::size_t kInlinePairs = 64;
  static constexpr std::size_t kFirstSlots = 256;
  static_assert((kInlinePairs + 1) * 2 <= kFirstSlots);
  // 使っているヒープの語の数までの組は、1 組 32 バイト（枠 2 つ）として数えない（PairNumbers と同じ方針）。
  static constexpr std::size_t kFreePairBytes = 2 * sizeof(Pair);

  void charge(std::size_t bytes) const {
    const std::size_t free_words =
        &left_heap_ == &right_heap_ ? left_heap_.size() : saturating_add(left_heap_.size(), right_heap_.size());
    const std::size_t free_bytes = saturating_mul(free_words, kFreePairBytes);
    pair_detail::charge_bytes(left_heap_, bytes, free_bytes);
    if (&left_heap_ != &right_heap_) pair_detail::charge_bytes(right_heap_, bytes, free_bytes);
  }

  static std::size_t find_index(const std::vector<Pair>& slots, std::uint64_t left, std::uint64_t right) {
    std::uint64_t mixed = (left ^ (right * 0x9E3779B97F4A7C15ULL)) * 0xD6E8FEB86659FD93ULL;
    mixed ^= mixed >> 32;
    const std::size_t mask = slots.size() - 1;
    std::size_t at = static_cast<std::size_t>(mixed) & mask;
    while (slots[at].first != 0 && (slots[at].first != left || slots[at].second != right)) {
      at = (at + 1) & mask;
    }
    return at;
  }

  void grow(std::size_t stack_bytes) {
    const std::size_t size = slots_.empty() ? kFirstSlots : slots_.size() * 2;
    constexpr std::size_t kMaxPairs = std::numeric_limits<std::size_t>::max() / sizeof(Pair);
    if (size < slots_.size() || slots_.size() > kMaxPairs || size > kMaxPairs - slots_.size()) {
      throw ResourceLimit("heap_limit");
    }
    // 再確保中は新しい表と古い表の両方が存在するので、両方の枠数と歩行枠を上限に照らす。
    charge(saturating_add((size + slots_.size()) * sizeof(Pair), stack_bytes));
    std::vector<Pair> wider(size, Pair{0, 0});
    for (const Pair& item : slots_) {
      if (item.first != 0) wider[find_index(wider, item.first, item.second)] = item;
    }
    slots_.swap(wider);
  }

  const Heap& left_heap_;
  const Heap& right_heap_;
  std::array<Pair, kInlinePairs> few_{};
  std::size_t few_count_ = 0;
  std::vector<Pair> slots_;
  std::size_t count_ = 0;
};

void push_frame(Frames& frames, Frame frame, const SeenPairs& seen) {
  if (frames.size() == frames.capacity()) {
    const std::size_t current = frames.capacity();
    const std::size_t next = current == 0 ? 16 : current * 2;
    constexpr std::size_t kMaxFrames = std::numeric_limits<std::size_t>::max() / sizeof(Frame);
    if (next < current || current > kMaxFrames || next > kMaxFrames - current) {
      throw ResourceLimit("heap_limit");
    }
    seen.charge_stack((current + next) * sizeof(Frame));
    frames.reserve(next);
  }
  frames.push_back(frame);
}

bool match_vars(Side& left_side, Cell left, Side& right_side, Cell right, VarPairs& pairs) {
  if (!left_side.heap.unbound(left) || !right_side.heap.unbound(right)) return false;
  const auto left_label = left_side.name_of(left);
  const auto right_label = right_side.name_of(right);
  if (left_label || right_label) {
    if (!left_label || !right_label || *left_label != *right_label) return false;
  }
  // 名前の一致だけでは共有を見ない。同じ REF の再出現は、対応先も同じ REF にする。
  return pairs.match(left.raw(), right.raw());
}

// 初訪問の複合項ペアだけタグ・アリティ・関数子名を確かめ、一致した組だけ登録して子の個数を返す。
// 既に見た組は初回に一致を確かめ終えているので、再訪問では名前比較も飛ばして arity = 0 で即座に返す。
bool enter_compound(const Side& left_side, Cell left, const Side& right_side, Cell right, SeenPairs& seen,
                    std::size_t stack_bytes, std::uint16_t& arity) {
  arity = 0;
  const Heap& left_heap = left_side.heap;
  const Heap& right_heap = right_side.heap;
  if (left.tag() == Tag::Lis) {
    if (seen.visit(left.raw(), right.raw(), stack_bytes, [] { return true; }) == SeenPairs::Visit::Added) arity = 2;
    return true;
  }
  const auto status = seen.visit(left.raw(), right.raw(), stack_bytes, [&] {
    return left_heap.functor_arity(left) == right_heap.functor_arity(right) &&
           same_atom(left_heap, left_heap.functor_atom(left), right_heap, right_heap.functor_atom(right));
  });
  if (status == SeenPairs::Visit::Mismatch) return false;
  if (status == SeenPairs::Visit::Added) arity = left_heap.functor_arity(left);
  return true;
}

bool match_one(Side& left_side, Cell& left, Side& right_side, Cell& right, VarPairs& pairs, SeenPairs& seen,
               std::size_t stack_bytes, std::uint16_t& arity) {
  arity = 0;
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
  if (left.tag() == Tag::Atom) return same_atom(left_heap, atom_of(left), right_heap, atom_of(right));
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
    return enter_compound(left_side, left, right_side, right, seen, stack_bytes, arity);
  }
  return false;
}

}  // namespace

bool same_term(const Heap& left_heap, Cell left, std::span<const VarName> left_names, const Heap& right_heap,
               Cell right, std::span<const VarName> right_names) {
  Side left_side{left_heap, left_names, std::nullopt};
  Side right_side{right_heap, right_names, std::nullopt};
  VarPairs pairs;
  SeenPairs seen{left_heap, right_heap};
  Frames frames;
  while (true) {
    std::uint16_t arity = 0;
    if (!match_one(left_side, left, right_side, right, pairs, seen, frames.capacity() * sizeof(Frame), arity)) {
      return false;
    }
    if (arity > 0) {
      // 単項または最後の引数は枠を積まずそのまま次へ降り、右再帰リストや単項鎖の枠消費を定数に保つ。
      if (arity > 1) push_frame(frames, Frame{left, right, 1, arity}, seen);
      left = child_of(left_heap, left, 0);
      right = child_of(right_heap, right, 0);
      continue;
    }
    if (frames.empty()) return true;
    Frame& top = frames.back();
    const std::uint16_t index = top.next++;
    left = child_of(left_heap, top.left, index);
    right = child_of(right_heap, top.right, index);
    if (top.next == top.arity) frames.pop_back();
  }
}

}
