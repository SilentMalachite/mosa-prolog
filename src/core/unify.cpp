#include "mosa/unify.hpp"

#include "pair_memo.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <utility>
#include <vector>

namespace mosa {
namespace {

// 辿った複合項の組を表に入れ始めるまでの数。小さい単一化では表を作らない。巡回する項もこの数の後は
// 同じ組を 2 度辿らないので止まる。
constexpr std::size_t kSeenAfter = 256;
// この深さまでは C++ の再帰で子を辿る。より深い部分木は、その場で手で積んで辿り終えてから戻る（ADR 0011）。
// 浅い単一化は確保を伴わず、辿る順は前の再帰と同じになる。
constexpr int kShallow = 64;

struct Attempt {
  const std::uint64_t* boundary = nullptr;
  // 失敗時に戻す分。選択点より新しい節の変数も、呼び出し開始より前ならヒープ切り詰めでは消えない。
  std::vector<std::uint64_t*> undo;
  std::vector<std::uint64_t*> keep;
  // この単一化で辿った複合項の組。祖先に限らず全部を覚えても、余帰納的に同じ答えになる。kSeenAfter を超えるまで
  // 表を作らない。使っているヒープの語の数を超えた組は上限に数える（PairMemo、ADR 0010 の改訂 4）。
  PairMemo seen;
  std::size_t compounds = 0;

  // 辿り始めてよい組なら true。kSeenAfter を超えた後は、前に辿った組を false にする。
  bool first_visit(const Heap& heap, Cell left, Cell right) {
    if (++compounds <= kSeenAfter) return true;
    return seen.insert(heap, left.raw(), right.raw());
  }
};

using Todo = std::vector<std::pair<Cell, Cell>>;

bool is_integer(Cell cell) { return cell.tag() == Tag::Int || cell.tag() == Tag::IntBox; }

void bind_var(Heap& heap, Cell variable, Cell value, Attempt& attempt) {
  auto* slot = const_cast<std::uint64_t*>(heap.word(variable));
  attempt.undo.push_back(slot);
  if (slot < attempt.boundary) attempt.keep.push_back(slot);
  heap.bind(variable, value);
}

bool unify_cells(Heap& heap, Cell left, Cell right, Attempt& attempt, int depth);

// 部分木を手で積んで辿る。子は左から比べるよう逆順に積む。
bool unify_deep(Heap& heap, Cell left, Cell right, Attempt& attempt) {
  Todo todo{{left, right}};
  while (!todo.empty()) {
    const auto [next_left, next_right] = todo.back();
    todo.pop_back();
    const Cell l = heap.deref(next_left);
    const Cell r = heap.deref(next_right);
    // 同じ種類の別の複合項の組だけをここで開く。それ以外は unify_cells がその場で決め、再び降りない。
    const bool open = (l.tag() == Tag::Lis || l.tag() == Tag::Str) && l.tag() == r.tag() && l.raw() != r.raw();
    if (!open) {
      if (!unify_cells(heap, l, r, attempt, kShallow)) return false;
      continue;
    }
    if (!attempt.first_visit(heap, l, r)) continue;
    if (l.tag() == Tag::Lis) {
      todo.emplace_back(heap.list_tail(l), heap.list_tail(r));
      todo.emplace_back(heap.list_head(l), heap.list_head(r));
      continue;
    }
    if (heap.functor_arity(l) != heap.functor_arity(r) || heap.functor_atom(l) != heap.functor_atom(r)) return false;
    for (std::uint16_t index = heap.functor_arity(l); index > 0; --index) {
      todo.emplace_back(heap.arg(l, index - 1U), heap.arg(r, index - 1U));
    }
  }
  return true;
}

bool unify_compound(Heap& heap, Cell left, Cell right, Attempt& attempt, int depth) {
  if (depth >= kShallow) return unify_deep(heap, left, right, attempt);
  if (!attempt.first_visit(heap, left, right)) return true;
  if (left.tag() == Tag::Lis) {
    return unify_cells(heap, heap.list_head(left), heap.list_head(right), attempt, depth + 1) &&
           unify_cells(heap, heap.list_tail(left), heap.list_tail(right), attempt, depth + 1);
  }
  if (heap.functor_arity(left) != heap.functor_arity(right) || heap.functor_atom(left) != heap.functor_atom(right)) {
    return false;
  }
  const auto arity = heap.functor_arity(left);
  for (std::uint16_t index = 0; index < arity; ++index) {
    if (!unify_cells(heap, heap.arg(left, index), heap.arg(right, index), attempt, depth + 1)) return false;
  }
  return true;
}

bool unify_cells(Heap& heap, Cell left, Cell right, Attempt& attempt, int depth) {
  left = heap.deref(left);
  right = heap.deref(right);
  if (left.raw() == 0 || right.raw() == 0) [[unlikely]] std::abort();
  // NaN は自分自身とも一致しない。浮動小数は番地が同じでも == に回す。
  if (left.raw() == right.raw() && left.tag() != Tag::Float) return true;
  if (heap.unbound(left)) {
    // 両方が未束縛なら、新しい（番地の大きい）変数を古い変数へ束縛する（WAM の規則）。前はいつも左を右へ束縛したので、
    // 古い変数から新しい変数への長い鎖ができて後の deref が辿り直し、選択点より古い変数をトレイルにも積んだ（レビュー
    // L-06）。変数はどれもヒープの語で、GC は語の並びを保つので、番地の順は作った順である。native.cpp の unify も同じ。
    if (heap.unbound(right) && heap.word(right) > heap.word(left)) {
      bind_var(heap, right, left, attempt);
    } else {
      bind_var(heap, left, right, attempt);
    }
    return true;
  }
  if (heap.unbound(right)) {
    bind_var(heap, right, left, attempt);
    return true;
  }
  if (is_integer(left) && is_integer(right)) return heap.integer_value(left) == heap.integer_value(right);
  // 片方だけ Big なら値は int64 の内と外に分かれるので、タグの違いだけで偽になる（正規形の規則、ADR 0025）。
  if (left.tag() != right.tag()) return false;
  if (left.tag() == Tag::Float) return same_float_term(heap.float_value(left), heap.float_value(right));
  if (left.tag() == Tag::Big) return same_big_term(heap, left, heap, right);
  if (left.tag() == Tag::Lis || left.tag() == Tag::Str) return unify_compound(heap, left, right, attempt, depth);
  return false;
}

void undo_attempt(Heap& heap, Attempt& attempt, std::size_t heap_mark) {
  for (auto* slot : attempt.undo) *slot = std::bit_cast<std::uint64_t>(slot);
  heap.truncate(heap_mark);
}

// 毎回ちょうど必要サイズだけ reserve すると 1 要素ずつの連続追記が O(N^2) になるため、
// 容量不足時だけ幾何級数的に拡張する（L-4）。
template <typename T>
void reserve_geometric(std::vector<T>& vec, std::size_t base, std::size_t extra) {
  if (extra == 0) return;
  const std::size_t max_size = vec.max_size();
  if (extra > max_size - base) throw std::bad_alloc{};
  const std::size_t need = base + extra;
  if (need <= vec.capacity()) return;
  const std::size_t cap = vec.capacity();
  const std::size_t grown = cap == 0 ? std::size_t{8} : (cap > max_size / 2 ? max_size : cap * 2);
  vec.reserve(std::max(grown, need));
}

bool unify_attempt(Heap& heap, Trail& trail, std::size_t trail_mark, std::size_t heap_mark, Cell left, Cell right,
                   Attempt& attempt, std::vector<Cell>* bound = nullptr) {
  if (trail_mark > trail.slots.size() || heap_mark > heap.size()) [[unlikely]] std::abort();
  attempt.boundary = trail.mark != nullptr ? trail.mark : heap.data() + heap_mark;
  try {
    if (!unify_cells(heap, left, right, attempt, 0)) {
      undo_attempt(heap, attempt, heap_mark);
      return false;
    }
    // trail 更新前に bound と trail の必要容量を先行確保し、例外時は変更前の要素を失わず巻き戻す（L-4）。
    if (bound != nullptr) reserve_geometric(*bound, bound->size(), attempt.undo.size());
    reserve_geometric(trail.slots, trail_mark, attempt.keep.size());
    trail.slots.resize(trail_mark);
    trail.slots.insert(trail.slots.end(), attempt.keep.begin(), attempt.keep.end());
    if (bound != nullptr) {
      // 未束縛の REF は自分の番地を値に持つ。束縛した後も、その番地の REF を辿れば束縛した値になる。
      for (const auto* slot : attempt.undo) bound->emplace_back(std::bit_cast<std::uint64_t>(slot));
    }
    return true;
  } catch (...) {
    // undo/keep の vector や辿り表の確保が bad_alloc で投げても、辿り表が上限で投げても（ADR 0010 の改訂 4）、
    // 束縛した分を残さない（全体レビュー推奨4）。trail.slots は確保成功まで触っていないため既存要素は保持される。
    undo_attempt(heap, attempt, heap_mark);
    throw;
  }
}

}  // namespace

bool same_big_term(const Heap& left_heap, Cell left, const Heap& right_heap, Cell right) {
  const auto left_words = left_heap.big_magnitude(left);
  const auto right_words = right_heap.big_magnitude(right);
  return left_heap.big_negative(left) == right_heap.big_negative(right) &&
         std::equal(left_words.begin(), left_words.end(), right_words.begin(), right_words.end());
}

bool unify(Heap& heap, Trail& trail, std::size_t trail_mark, std::size_t heap_mark, Cell left, Cell right) {
  Attempt attempt;
  return unify_attempt(heap, trail, trail_mark, heap_mark, left, right, attempt);
}

bool unify(Heap& heap, Trail& trail, std::size_t trail_mark, std::size_t heap_mark, Cell left, Cell right,
           std::vector<Cell>& bound) {
  Attempt attempt;
  return unify_attempt(heap, trail, trail_mark, heap_mark, left, right, attempt, &bound);
}

}
