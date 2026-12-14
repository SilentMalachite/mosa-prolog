// 包摂は同じ変数セルを同じ項にする。lgt_file が 800 行を超える前に分けた。

#include "lgt_suite.hpp"

#include "../core/pair_memo.hpp"
#include "mosa/bigint.hpp"
#include "mosa/unify.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mosa {
namespace {

std::string_view atom_text(const Heap& heap, Cell cell) {
  return heap.atoms().name(static_cast<std::uint32_t>(cell.raw() >> 3));
}

bool integer_cell(const Heap& heap, Cell cell) {
  cell = heap.deref(cell);
  return is_integer_tag(cell.tag());
}

// integer_value は Big を読めない（ADR 0025）。正規形では int64 に収まる値は Big にならないので、Big と int64 の組は
// 値を作らずに偽とわかる。BigInt を作るのは Big どうしのときだけにする。
bool same_integer(const Heap& heap, Cell left, Cell right) {
  left = heap.deref(left);
  right = heap.deref(right);
  if (left.tag() == Tag::Big || right.tag() == Tag::Big) {
    return left.tag() == right.tag() && heap.big_value(left) == heap.big_value(right);
  }
  return heap.integer_value(left) == heap.integer_value(right);
}

struct NumberValue {
  bool integer = false;
  BigInt as_int;
  double as_float = 0.0;
};

bool fill_number(const Heap& heap, Cell cell, bool negative, NumberValue& out) {
  cell = heap.deref(cell);
  if (integer_cell(heap, cell)) {
    // -(-2^63) と Big の符号の反転は int64 に収まらないことがある。BigInt で反転すれば、どの整数も正確に揃う。
    out.integer = true;
    out.as_int = negative ? -heap.big_value(cell) : heap.big_value(cell);
    return true;
  }
  if (cell.tag() != Tag::Float) return false;
  out.integer = false;
  out.as_float = negative ? -heap.float_value(cell) : heap.float_value(cell);
  return true;
}

// 数そのものか、その前の - だけ。式は評価しない。+(1) は 1 と別の項なので畳まない（レビュー M-51）。
std::optional<NumberValue> signed_number(const Heap& heap, Cell cell) {
  cell = heap.deref(cell);
  NumberValue out;
  if (fill_number(heap, cell, false, out)) return out;
  if (cell.tag() != Tag::Str || heap.functor_arity(cell) != 1) return std::nullopt;
  const auto name = heap.atoms().name(heap.functor_atom(cell));
  if (name != "-") return std::nullopt;
  if (!fill_number(heap, heap.arg(cell, 0), name == "-", out)) return std::nullopt;
  return out;
}

bool sign_of_number(const Heap& heap, Cell cell) {
  cell = heap.deref(cell);
  if (cell.tag() != Tag::Str || heap.functor_arity(cell) != 1) return false;
  const auto name = heap.atoms().name(heap.functor_atom(cell));
  if (name != "-") return false;
  const Cell arg = heap.deref(heap.arg(cell, 0));
  return integer_cell(heap, arg) || arg.tag() == Tag::Float;
}

bool same_number(const NumberValue& left, const NumberValue& right) {
  if (left.integer != right.integer) return false;
  if (left.integer) return left.as_int == right.as_int;
  return same_float_term(left.as_float, right.as_float);
}

// 8.2.4。具体の側に現れる変数は自分自身にしか合わない（レビュー M-51）。共有や巡回は 1 度だけ辿る。
std::unordered_set<std::uint64_t> term_vars(const Heap& heap, Cell root) {
  std::unordered_set<std::uint64_t> vars;
  std::unordered_set<std::uint64_t> seen;
  std::vector<Cell> todo{root};
  while (!todo.empty()) {
    const Cell cell = heap.deref(todo.back());
    todo.pop_back();
    if (heap.unbound(cell)) vars.insert(cell.raw());
    if (cell.tag() != Tag::Lis && cell.tag() != Tag::Str) continue;
    if (!seen.insert(cell.raw()).second) continue;
    if (cell.tag() == Tag::Lis) {
      todo.push_back(heap.list_head(cell));
      todo.push_back(heap.list_tail(cell));
    } else {
      for (std::uint16_t i = 0; i < heap.functor_arity(cell); ++i) todo.push_back(heap.arg(cell, i));
    }
  }
  return vars;
}

enum class Match { Same, Subsumes, Variant };

struct Variables {
  std::unordered_map<std::uint64_t, Cell> bound;
  std::unordered_set<std::uint64_t> right_vars;
};

bool match_variable(const Heap& heap, Cell left, Cell right, Match mode, Variables& vars) {
  if (mode == Match::Same) return left.raw() == right.raw();
  if (!heap.unbound(left)) return false;
  if (mode == Match::Variant) {
    // 対応が 1 対 1 なら変種。別の左変数が使った右変数には合わせない。
    if (!heap.unbound(right)) return false;
    const auto [it, fresh] = vars.bound.emplace(left.raw(), right);
    if (!fresh) return it->second.raw() == right.raw();
    return vars.right_vars.insert(right.raw()).second;
  }
  if (vars.right_vars.contains(left.raw())) return left.raw() == right.raw();
  const auto [it, fresh] = vars.bound.emplace(left.raw(), right);
  // 一度合わせた変数が再び現れたときだけ、変数セルそのものを比べる。Same からはここに戻らない。
  return fresh || lgt_same_shape(heap, it->second, right);
}

// 同じ複合項の組は一度だけ積む。セル単独で印を付けると、共有された部分項の別の相手を見落とす。
bool match_terms(const Heap& heap, Cell first, Cell second, Match mode) {
  Variables vars;
  if (mode == Match::Subsumes) vars.right_vars = term_vars(heap, second);
  PairMemo seen;
  std::vector<std::pair<Cell, Cell>> todo{{first, second}};
  while (!todo.empty()) {
    const Cell left = heap.deref(todo.back().first);
    const Cell right = heap.deref(todo.back().second);
    todo.pop_back();
    if (heap.unbound(left) || heap.unbound(right)) {
      if (!match_variable(heap, left, right, mode, vars)) return false;
      continue;
    }
    if (integer_cell(heap, left) && integer_cell(heap, right)) {
      if (!same_integer(heap, left, right)) return false;
      continue;
    }
    // 期待の -1 は前置の複合項。投げた整数とタグが違うので、包摂のときだけ数の符号を揃える。
    if (mode == Match::Subsumes && (sign_of_number(heap, left) || sign_of_number(heap, right))) {
      const auto a = signed_number(heap, left);
      const auto b = signed_number(heap, right);
      if (a && b) {
        if (!same_number(*a, *b)) return false;
        continue;
      }
    }
    if (left.tag() != right.tag()) return false;
    if (left.tag() == Tag::Atom) {
      if (atom_text(heap, left) != atom_text(heap, right)) return false;
    } else if (left.tag() == Tag::Float) {
      if (!same_float_term(heap.float_value(left), heap.float_value(right))) return false;
    } else if (left.tag() == Tag::Lis) {
      if (!seen.insert(heap, left.raw(), right.raw())) continue;
      todo.emplace_back(heap.list_tail(left), heap.list_tail(right));
      todo.emplace_back(heap.list_head(left), heap.list_head(right));
    } else {
      if (left.tag() != Tag::Str || heap.functor_arity(left) != heap.functor_arity(right) ||
          heap.functor_atom(left) != heap.functor_atom(right)) return false;
      if (!seen.insert(heap, left.raw(), right.raw())) continue;
      for (std::uint16_t i = heap.functor_arity(left); i > 0; --i) {
        todo.emplace_back(heap.arg(left, i - 1), heap.arg(right, i - 1));
      }
    }
  }
  return true;
}

}  // namespace

bool lgt_same_shape(const Heap& heap, Cell left, Cell right) { return match_terms(heap, left, right, Match::Same); }

bool lgt_subsumes(const Heap& heap, Cell general, Cell specific) {
  return match_terms(heap, general, specific, Match::Subsumes);
}

bool lgt_variant(const Heap& heap, Cell left, Cell right) { return match_terms(heap, left, right, Match::Variant); }

}  // namespace mosa
