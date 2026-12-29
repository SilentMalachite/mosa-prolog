// 表明の判定（assertion/1,2、variant/2、subsumes/2、==、=~=、比較）。ゴールとして動かさず、解の束縛で項を比べる。
// lgt_judge.cpp から分けた（730 行を超える前に、レビュー 2026-11-20 の M-51 の前）。

#include "lgt_suite.hpp"
#include "lgt_priv.hpp"

#include "mosa/bigint.hpp"
#include "mosa/machine.hpp"
#include "mosa/writer.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mosa {
namespace {

bool atom_is(const Heap& heap, Cell cell, std::string_view name) {
  cell = heap.deref(cell);
  return cell.tag() == Tag::Atom && heap.atoms().name(static_cast<std::uint32_t>(cell.raw() >> 3)) == name;
}

bool integer_cell(const Heap& heap, Cell cell) {
  cell = heap.deref(cell);
  return is_integer_tag(cell.tag());
}

Cell resolved_arg(Machine& machine, Cell cell, std::size_t index, const std::vector<VarName>& names,
                  const std::vector<Binding>& bindings) {
  return lgt_resolve_term(machine.heap(), machine.heap().arg(cell, index), names, bindings);
}

// NaN との比較は unordered になり、どの比較も偽になる。double の < などと同じ結果である。
bool ordered(std::string_view name, std::partial_ordering order) {
  if (name == "<") return order < 0;
  if (name == "=<") return order <= 0;
  if (name == ">") return order > 0;
  if (name == ">=") return order >= 0;
  return false;
}

// 整数どうしは lgtunit の算術の比較と同じく正確に比べる。double を通すと 2^53 を越える整数が丸まり、2^100 >= 2^100+1 が
// 真になる（偽の合格）。int64 どうしは確保なしで比べ、Big を含むときだけ BigInt にする（integer_value は Big を読めない）。
std::optional<std::strong_ordering> integer_order(const Heap& heap, Cell left, Cell right) {
  left = heap.deref(left);
  right = heap.deref(right);
  if (!integer_cell(heap, left) || !integer_cell(heap, right)) return std::nullopt;
  if (left.tag() != Tag::Big && right.tag() != Tag::Big) return heap.integer_value(left) <=> heap.integer_value(right);
  return heap.big_value(left) <=> heap.big_value(right);
}

bool compare_args(Machine& machine, std::string_view name, Cell cell, const std::vector<VarName>& names,
                  const std::vector<Binding>& bindings) {
  const Cell left = resolved_arg(machine, cell, 0, names, bindings);
  const Cell right = resolved_arg(machine, cell, 1, names, bindings);
  if (name == "==") return lgt_same_shape(machine.heap(), left, right);
  if (name == "=~=") return approx(machine.heap(), left, right);
  if (const auto order = integer_order(machine.heap(), left, right)) return ordered(name, *order);
  const auto first = lgt_as_number(machine.heap(), left);
  const auto second = lgt_as_number(machine.heap(), right);
  if (!first || !second) return false;
  return ordered(name, *first <=> *second);
}

bool check_variant(Machine& machine, Cell cell, const std::vector<VarName>& names,
                   const std::vector<Binding>& bindings) {
  const Cell left = resolved_arg(machine, cell, 0, names, bindings);
  const Cell right = resolved_arg(machine, cell, 1, names, bindings);
  return lgt_variant(machine.heap(), left, right);
}

bool check_subsumes(Machine& machine, Cell cell, const std::vector<VarName>& names,
                    const std::vector<Binding>& bindings) {
  const Cell general = resolved_arg(machine, cell, 0, names, bindings);
  const Cell specific = resolved_arg(machine, cell, 1, names, bindings);
  return lgt_subsumes(machine.heap(), general, specific);
}

// ランナーが判定しないゴールは、解の束縛でスクラッチの機械に問う。前は偽にしたので、true((X == 1, atom(a),
// variant(X, 1))) のような表明が落ちた（レビュー M-51）。
LgtScratchKind plain_run(Machine& machine, Cell cell, const std::vector<VarName>& names,
                         const std::vector<Binding>& bindings) {
  const std::string text = write_term(machine.heap(), machine.operators(), cell, lgt_write_options(), names);
  return lgt_scratch_run(machine, text, bindings).kind;
}

bool plain_holds(Machine& machine, Cell cell, const std::vector<VarName>& names, const std::vector<Binding>& bindings) {
  return plain_run(machine, cell, names, bindings) == LgtScratchKind::Ok;
}

bool if_then(const Heap& heap, Cell cell) {
  return lgt_functor_is(heap, cell, "->", 2) || lgt_functor_is(heap, cell, "*->", 2);
}

using SpecialMemo = std::unordered_map<std::uint64_t, bool>;

struct SpecialTask {
  bool finish = false;
  Cell cell{};
};

struct SpecialVal {
  bool has = false;
  bool cyclic = false;
};

// 深い -> / *-> 連鎖で部分木を毎回走査し直すと O(N^2) になるため、反復の後順走査で結果をメモ化する（BUG-12C）。
bool has_special_memo(const Heap& heap, Cell root, SpecialMemo& memo) {
  std::unordered_set<std::uint64_t> active;
  std::vector<SpecialTask> todo{{false, root}};
  std::vector<SpecialVal> values;
  while (!todo.empty()) {
    const SpecialTask task = todo.back();
    todo.pop_back();
    if (task.finish) {
      active.erase(task.cell.raw());
      const std::size_t count = task.cell.tag() == Tag::Lis ? 2 : heap.functor_arity(task.cell);
      const std::size_t base = values.size() - count;
      SpecialVal merged;
      for (std::size_t i = base; i < values.size(); ++i) {
        merged.has = merged.has || values[i].has;
        merged.cyclic = merged.cyclic || values[i].cyclic;
      }
      values.resize(base);
      // 循環に依存した偽は別経路から再展開した際に真になり得るため、確定結果だけをメモ化する。
      if (merged.has || !merged.cyclic) memo.emplace(task.cell.raw(), merged.has);
      values.push_back(merged);
      continue;
    }
    const Cell cell = heap.deref(task.cell);
    if (lgt_is_special_call(heap, cell)) {
      memo.emplace(cell.raw(), true);
      values.push_back(SpecialVal{true, false});
    } else if (cell.tag() != Tag::Lis && cell.tag() != Tag::Str) {
      values.push_back(SpecialVal{false, false});
    } else if (const auto it = memo.find(cell.raw()); it != memo.end()) {
      values.push_back(SpecialVal{it->second, false});
    } else if (!active.insert(cell.raw()).second) {
      values.push_back(SpecialVal{false, true});
    } else {
      todo.push_back(SpecialTask{true, cell});
      if (cell.tag() == Tag::Lis) {
        todo.push_back(SpecialTask{false, heap.list_tail(cell)});
        todo.push_back(SpecialTask{false, heap.list_head(cell)});
      } else {
        for (std::uint16_t i = heap.functor_arity(cell); i > 0; --i) {
          todo.push_back(SpecialTask{false, heap.arg(cell, static_cast<std::uint16_t>(i - 1))});
        }
      }
    }
  }
  return values.back().has;
}

struct CheckFrame {
  enum class Kind { Eval, AndRight, OrRight, BranchAfterCond, AssertNote };
  Kind kind = Kind::Eval;
  Cell cell{};
  Cell other{};
  bool has_other = false;
  std::string saved_note;
};

void push_compound_check(Machine& machine, Cell cell, std::vector<CheckFrame>& todo, std::string& note,
                         const std::vector<VarName>& names, const std::vector<Binding>& bindings,
                         SpecialMemo& special_memo, bool& ok) {
  const Heap& heap = machine.heap();
  const auto name = heap.atoms().name(heap.functor_atom(cell));
  const auto arity = heap.functor_arity(cell);
  if (name == "," && arity == 2) {
    todo.push_back(CheckFrame{CheckFrame::Kind::AndRight, heap.arg(cell, 1), {}, false, {}});
    todo.push_back(CheckFrame{CheckFrame::Kind::Eval, heap.arg(cell, 0), {}, false, {}});
  } else if (name == ";" && arity == 2 && if_then(heap, heap.arg(cell, 0))) {
    const Cell arrow = heap.deref(heap.arg(cell, 0));
    const Cell other = heap.arg(cell, 1);
    if (!has_special_memo(heap, arrow, special_memo)) {
      const LgtScratchKind whole = plain_run(machine, arrow, names, bindings);
      if (whole != LgtScratchKind::No) ok = whole == LgtScratchKind::Ok;
      else if (plain_run(machine, heap.arg(arrow, 0), names, bindings) == LgtScratchKind::No) {
        todo.push_back(CheckFrame{CheckFrame::Kind::Eval, other, {}, false, {}});
      } else ok = false;
      return;
    }
    todo.push_back(CheckFrame{CheckFrame::Kind::BranchAfterCond, heap.arg(arrow, 1), other, true, note});
    todo.push_back(CheckFrame{CheckFrame::Kind::Eval, heap.arg(arrow, 0), {}, false, {}});
  } else if (name == ";" && arity == 2) {
    todo.push_back(CheckFrame{CheckFrame::Kind::OrRight, heap.arg(cell, 1), {}, false, note});
    todo.push_back(CheckFrame{CheckFrame::Kind::Eval, heap.arg(cell, 0), {}, false, {}});
  } else if (if_then(heap, cell)) {
    if (!has_special_memo(heap, cell, special_memo)) {
      ok = plain_run(machine, cell, names, bindings) == LgtScratchKind::Ok;
      return;
    }
    todo.push_back(CheckFrame{CheckFrame::Kind::BranchAfterCond, heap.arg(cell, 1), {}, false, note});
    todo.push_back(CheckFrame{CheckFrame::Kind::Eval, heap.arg(cell, 0), {}, false, {}});
  } else if (name == "assertion" && arity == 1) {
    todo.push_back(CheckFrame{CheckFrame::Kind::Eval, heap.arg(cell, 0), {}, false, {}});
  } else if (name == "assertion" && arity == 2) {
    todo.push_back(CheckFrame{CheckFrame::Kind::AssertNote, heap.arg(cell, 0), {}, false, {}});
    todo.push_back(CheckFrame{CheckFrame::Kind::Eval, heap.arg(cell, 1), {}, false, {}});
  } else if (name == "variant" && arity == 2) {
    ok = check_variant(machine, cell, names, bindings);
  } else if (name == "subsumes" && arity == 2) {
    ok = check_subsumes(machine, cell, names, bindings);
  } else if (arity == 2 && (name == "==" || name == "=~=" || name == "<" || name == "=<" || name == ">" || name == ">=")) {
    ok = compare_args(machine, name, cell, names, bindings);
  } else {
    ok = plain_holds(machine, cell, names, bindings);
  }
}

// 深い連言や選言を含む表明を 1 MiB のスタックで評価するため、明示的スタックで短絡評価と note の退避を行う（ADR 0011）。
bool check_goal(Machine& machine, Cell root, const std::vector<VarName>& names, const std::vector<Binding>& bindings,
                std::string& note) {
  SpecialMemo special_memo;
  std::vector<CheckFrame> todo;
  todo.push_back(CheckFrame{CheckFrame::Kind::Eval, root, {}, false, {}});
  bool ok = false;
  while (!todo.empty()) {
    CheckFrame frame = std::move(todo.back());
    todo.pop_back();
    if (frame.kind == CheckFrame::Kind::AndRight) {
      if (ok) todo.push_back(CheckFrame{CheckFrame::Kind::Eval, frame.cell, {}, false, {}});
    } else if (frame.kind == CheckFrame::Kind::OrRight) {
      note = std::move(frame.saved_note);
      if (!ok) todo.push_back(CheckFrame{CheckFrame::Kind::Eval, frame.cell, {}, false, {}});
    } else if (frame.kind == CheckFrame::Kind::BranchAfterCond) {
      note = std::move(frame.saved_note);
      if (ok) todo.push_back(CheckFrame{CheckFrame::Kind::Eval, frame.cell, {}, false, {}});
      else if (frame.has_other) todo.push_back(CheckFrame{CheckFrame::Kind::Eval, frame.other, {}, false, {}});
      else ok = false;
    } else if (frame.kind == CheckFrame::Kind::AssertNote) {
      if (!ok) note = write_term(machine.heap(), machine.operators(), frame.cell, lgt_write_options(), names);
    } else {
      const Heap& heap = machine.heap();
      const Cell cell = heap.deref(frame.cell);
      if (atom_is(heap, cell, "true")) ok = true;
      else if (atom_is(heap, cell, "fail") || atom_is(heap, cell, "false")) ok = false;
      else if (cell.tag() == Tag::Atom) ok = plain_holds(machine, cell, names, bindings);
      else if (cell.tag() != Tag::Str) ok = false;
      else push_compound_check(machine, cell, todo, note, names, bindings, special_memo, ok);
    }
  }
  return ok;
}

}  // namespace

bool lgt_check_text(Machine& machine, std::string_view text, const std::vector<Binding>& bindings, std::string& note) {
  const LgtParsed parsed = lgt_parse_term(machine, text);
  if (!parsed.ok) return false;
  return check_goal(machine, parsed.term, parsed.names, bindings, note);
}

}  // namespace mosa
