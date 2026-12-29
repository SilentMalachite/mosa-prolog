// テストの本体の項を木にする。ランナーが判定する目標（assertion、variant、subsumes、=~=、forall、^^）を節点にし、
// それ以外は機械の query の字面にする。lgt_exec.cpp から分けた（800 行を超える前に、レビュー 2026-11-20 の計画）。
// 深い連言・選言・if 連鎖でも 1 MiB スタックで溢れないよう、探索も構築も明示スタックで反復する（BUG-12C）。

#include "lgt_prog.hpp"

#include "mosa/writer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mosa {
namespace {

using NodeKind = LgtNodeKind;
using Node = LgtNode;
using Prog = LgtProg;
using RunnerMemo = std::unordered_map<std::uint64_t, bool>;

int add_node(Prog& prog, Node node) {
  prog.nodes.push_back(std::move(node));
  return static_cast<int>(prog.nodes.size() - 1);
}

// lgtunit 自身の述語のうち、ランナーが判定するもの（assertion/1、assertion/2、variant/2）。
bool lgtunit_check_term(const Heap& heap, Cell cell) {
  cell = heap.deref(cell);
  if (cell.tag() != Tag::Str) return false;
  const auto name = heap.atoms().name(heap.functor_atom(cell));
  const auto arity = heap.functor_arity(cell);
  if (name == "assertion") return arity == 1 || arity == 2;
  return name == "variant" && arity == 2;
}

bool runner_functor(std::string_view name, std::uint16_t arity) {
  if (name == "^^") return true;
  if (name == "assertion" && (arity == 1 || arity == 2)) return true;
  if (name == "forall" && arity == 2) return true;
  if (arity != 2) return false;
  return name == "variant" || name == "subsumes" || name == "=~=";
}

bool control_goal(std::string_view name, std::uint16_t arity) {
  if (arity == 2 && (name == "," || name == ";" || name == "->" || name == "*->")) return true;
  return arity == 1 && (name == "\\+" || name == "once" || name == "call" || name == "{}");
}

void finish_runner_frame(const Heap& heap, Cell cell, std::unordered_set<std::uint64_t>& active, RunnerMemo& memo) {
  active.erase(cell.raw());
  bool found = false;
  for (std::uint16_t i = 0; i < heap.functor_arity(cell); ++i) {
    const Cell child = heap.deref(heap.arg(cell, i));
    if (child.tag() != Tag::Str) continue;
    if (const auto it = memo.find(child.raw()); it != memo.end() && it->second) {
      found = true;
      break;
    }
  }
  memo.emplace(cell.raw(), found);
}

// ランナー目標を含むか反復後順 DFS とメモ化で判定する。深い選言・if 連鎖での O(N^2) 走査を防ぐ。
bool has_runner(const Heap& heap, Cell root, RunnerMemo& memo) {
  struct Frame {
    bool done = false;
    Cell cell;
  };
  std::unordered_set<std::uint64_t> active;
  std::vector<Frame> todo{{false, root}};
  while (!todo.empty()) {
    const Frame frame = todo.back();
    todo.pop_back();
    const Cell cell = frame.done ? frame.cell : heap.deref(frame.cell);
    if (frame.done) {
      finish_runner_frame(heap, cell, active, memo);
      continue;
    }
    if (cell.tag() != Tag::Str) continue;
    if (memo.contains(cell.raw()) || active.contains(cell.raw())) continue;
    const auto name = heap.atoms().name(heap.functor_atom(cell));
    const auto arity = heap.functor_arity(cell);
    if (runner_functor(name, arity)) {
      memo.emplace(cell.raw(), true);
      continue;
    }
    if (!control_goal(name, arity)) {
      memo.emplace(cell.raw(), false);
      continue;
    }
    active.insert(cell.raw());
    todo.push_back(Frame{true, cell});
    for (std::uint16_t i = arity; i > 0; --i) {
      todo.push_back(Frame{false, heap.arg(cell, static_cast<std::uint16_t>(i - 1))});
    }
  }
  const Cell top = heap.deref(root);
  if (top.tag() != Tag::Str) return false;
  const auto it = memo.find(top.raw());
  return it != memo.end() && it->second;
}

// 本体の変数と重ならない印の変数の名前。節点ごとに変え、別の節点の印の写しが貼られないようにする。前は節点の数で
// 名付け、else の頭の Pick が外の Pick と同じ名前になった（RV-I02 の直しの後の確かめ）。
std::string marker_name(Prog& prog, const std::vector<VarName>& names) {
  std::string name = "LgtBranch" + std::to_string(prog.markers.size());
  while (std::any_of(names.begin(), names.end(), [&](const VarName& var) { return var.name == name; })) name += "_";
  prog.markers.push_back(name);
  return name;
}

// 名前のある変数は本体の names で書くので、項ごとに書いて貼っても同じ変数のまま。名前の無い変数は _ で 1 度しか出ない。
int plain_run(Prog& prog, const Heap& heap, const OperatorTable& ops, const std::vector<Cell>& items,
              std::size_t begin, std::size_t end, const std::vector<VarName>& names) {
  Node plain;
  for (std::size_t index = begin; index < end; ++index) {
    if (index > begin) plain.text += ", ";
    plain.text += "(" + write_term(heap, ops, items[index], lgt_write_options(), names) + ")";
  }
  return add_node(prog, std::move(plain));
}

// 左に入れ子の連言も平らにする。(A, B), C のままだと外の連言が A の query のやり直しを持ち、B の assertion を次の解で
// 動かし直さない（レビュー M-49）。連言は結合的で、括弧の中のカットも節のカットなので、並べ直しても意味は変わらない。
void conj_items(const Heap& heap, Cell root, std::vector<Cell>& items) {
  std::vector<Cell> todo{root};
  while (!todo.empty()) {
    const Cell cell = heap.deref(todo.back());
    todo.pop_back();
    if (lgt_functor_is(heap, cell, ",", 2)) {
      todo.push_back(heap.arg(cell, 1));
      todo.push_back(heap.arg(cell, 0));
    } else {
      items.push_back(cell);
    }
  }
}

enum class TaskKind { Expand, PushId, MakePair, MakeSoft, FinishPick, FinishAssert, MakeConj };

struct BuildTask {
  TaskKind kind = TaskKind::Expand;
  NodeKind node_kind = NodeKind::Plain;
  Cell cell{};
  int id = -1;
  std::size_t count = 0;
};

struct BuildCtx {
  Prog& prog;
  const Heap& heap;
  const OperatorTable& ops;
  const std::vector<VarName>& names;
  RunnerMemo memo;
  std::vector<BuildTask> tasks;
  std::vector<int> built;
};

void push_plain(BuildCtx& ctx, Cell cell) {
  Node plain;
  plain.text = write_term(ctx.heap, ctx.ops, cell, lgt_write_options(), ctx.names);
  ctx.built.push_back(add_node(ctx.prog, std::move(plain)));
}

void push_pair(BuildCtx& ctx, NodeKind kind, Cell left, Cell right) {
  ctx.tasks.push_back(BuildTask{TaskKind::MakePair, kind, Cell{}, -1, 0});
  ctx.tasks.push_back(BuildTask{TaskKind::Expand, NodeKind::Plain, right, -1, 0});
  ctx.tasks.push_back(BuildTask{TaskKind::Expand, NodeKind::Plain, left, -1, 0});
}

// else にだけランナー目標がある (C -> T ; E) と (C *-> T ; E)。marker 採番順を保つため節点を先に追加する。
void expand_pick(BuildCtx& ctx, Cell cell, std::string_view op) {
  const Cell arrow = ctx.heap.deref(ctx.heap.arg(cell, 0));
  const std::string cond = write_term(ctx.heap, ctx.ops, ctx.heap.arg(arrow, 0), lgt_write_options(), ctx.names);
  const std::string then = write_term(ctx.heap, ctx.ops, ctx.heap.arg(arrow, 1), lgt_write_options(), ctx.names);
  Node node;
  node.kind = NodeKind::Pick;
  node.marker = marker_name(ctx.prog, ctx.names);
  // 印は then の後に付ける。((C -> T), M = then ; M = else) は if-then-else でなく選言になる。
  node.text = "((" + cond + ") " + std::string{op} + " ((" + then + "), " + node.marker + " = then) ; " +
              node.marker + " = else)";
  node.arrow = "((" + cond + ") " + std::string{op} + " (" + then + "))";
  node.cond = cond;
  const int id = add_node(ctx.prog, std::move(node));
  ctx.tasks.push_back(BuildTask{TaskKind::FinishPick, NodeKind::Plain, Cell{}, id, 0});
  ctx.tasks.push_back(BuildTask{TaskKind::Expand, NodeKind::Plain, ctx.heap.arg(cell, 1), -1, 0});
}

// 左が -> でないか、ランナー目標の無い ; は false。else を同じ節点に置き、成功した条件が切れるようにする。
bool expand_soft_or_pick(BuildCtx& ctx, Cell cell) {
  const Cell arrow = ctx.heap.deref(ctx.heap.arg(cell, 0));
  if (arrow.tag() != Tag::Str || ctx.heap.functor_arity(arrow) != 2) return false;
  const auto op = ctx.heap.atoms().name(ctx.heap.functor_atom(arrow));
  if (op != "->" && op != "*->") return false;
  if (!has_runner(ctx.heap, cell, ctx.memo)) return false;
  if (!has_runner(ctx.heap, arrow, ctx.memo)) {
    expand_pick(ctx, cell, op);
    return true;
  }
  // 条件か then にランナー目標がある *-> は、条件をやり直す節点が無い。前と同じく選言にする（open-items）。
  if (op != "->") return false;
  ctx.tasks.push_back(BuildTask{TaskKind::MakeSoft, NodeKind::Plain, Cell{}, -1, 0});
  ctx.tasks.push_back(BuildTask{TaskKind::Expand, NodeKind::Plain, ctx.heap.arg(cell, 1), -1, 0});
  ctx.tasks.push_back(BuildTask{TaskKind::Expand, NodeKind::Plain, ctx.heap.arg(arrow, 1), -1, 0});
  ctx.tasks.push_back(BuildTask{TaskKind::Expand, NodeKind::Plain, ctx.heap.arg(arrow, 0), -1, 0});
  return true;
}

// ランナー目標を含む連言。隣り合うランナー目標の無い項は 1 つの query にまとめる。
void expand_conj(BuildCtx& ctx, Cell cell) {
  std::vector<Cell> items;
  conj_items(ctx.heap, cell, items);
  std::vector<BuildTask> runs;
  std::size_t index = 0;
  while (index < items.size()) {
    std::size_t end = index + 1;
    if (!has_runner(ctx.heap, items[index], ctx.memo)) {
      while (end < items.size() && !has_runner(ctx.heap, items[end], ctx.memo)) ++end;
    }
    if (end - index == 1) {
      runs.push_back(BuildTask{TaskKind::Expand, NodeKind::Plain, items[index], -1, 0});
    } else {
      const int id = plain_run(ctx.prog, ctx.heap, ctx.ops, items, index, end, ctx.names);
      runs.push_back(BuildTask{TaskKind::PushId, NodeKind::Plain, Cell{}, id, 0});
    }
    index = end;
  }
  ctx.tasks.push_back(BuildTask{TaskKind::MakeConj, NodeKind::Plain, Cell{}, -1, runs.size()});
  for (std::size_t at = runs.size(); at-- > 0;) ctx.tasks.push_back(runs[at]);
}

void expand_leaf_special(BuildCtx& ctx, Cell cell, std::string_view name, std::uint16_t arity) {
  if (name == "^^") {
    Node node;
    node.kind = NodeKind::Super;
    if (arity == 1) node.text = write_term(ctx.heap, ctx.ops, ctx.heap.arg(cell, 0), lgt_write_options(), ctx.names);
    else node.note = "^^/" + std::to_string(arity);
    ctx.built.push_back(add_node(ctx.prog, std::move(node)));
    return;
  }
  Node node;
  node.text = write_term(ctx.heap, ctx.ops, cell, lgt_write_options(), ctx.names);
  if (name == "variant") node.kind = NodeKind::Variant;
  else if (name == "=~=") node.kind = NodeKind::Approx;
  else node.kind = NodeKind::Subsumes;
  ctx.built.push_back(add_node(ctx.prog, std::move(node)));
}

void expand_cell(BuildCtx& ctx, Cell cell) {
  cell = ctx.heap.deref(cell);
  // 入出力表に渡すと未知の assertion/N や variant/2 になり、前のゴールの束縛が表明に届かない。
  while (lgt_functor_is(ctx.heap, cell, "^^", 1) && lgtunit_check_term(ctx.heap, ctx.heap.arg(cell, 0))) {
    cell = ctx.heap.deref(ctx.heap.arg(cell, 0));
  }
  if (cell.tag() != Tag::Str) return push_plain(ctx, cell);
  const auto name = ctx.heap.atoms().name(ctx.heap.functor_atom(cell));
  const auto arity = ctx.heap.functor_arity(cell);
  if (name == "->" && arity == 2 && has_runner(ctx.heap, cell, ctx.memo)) {
    return push_pair(ctx, NodeKind::If, ctx.heap.arg(cell, 0), ctx.heap.arg(cell, 1));
  }
  if (name == ";" && arity == 2 && expand_soft_or_pick(ctx, cell)) return;
  if ((name == "," || name == ";") && arity == 2 && !has_runner(ctx.heap, cell, ctx.memo)) {
    return push_plain(ctx, cell);
  }
  if (name == "," && arity == 2) return expand_conj(ctx, cell);
  if ((name == ";" || name == "forall") && arity == 2) {
    return push_pair(ctx, name == ";" ? NodeKind::Disj : NodeKind::Forall, ctx.heap.arg(cell, 0),
                     ctx.heap.arg(cell, 1));
  }
  if (name == "assertion" && (arity == 1 || arity == 2)) {
    Node node;
    node.kind = NodeKind::Assert;
    if (arity == 2) node.note = write_term(ctx.heap, ctx.ops, ctx.heap.arg(cell, 0), lgt_write_options(), ctx.names);
    const int id = add_node(ctx.prog, std::move(node));
    ctx.tasks.push_back(BuildTask{TaskKind::FinishAssert, NodeKind::Plain, Cell{}, id, 0});
    ctx.tasks.push_back(BuildTask{TaskKind::Expand, NodeKind::Plain, ctx.heap.arg(cell, arity == 1 ? 0 : 1), -1, 0});
    return;
  }
  if (name == "^^" || (arity == 2 && (name == "variant" || name == "subsumes" || name == "=~="))) {
    return expand_leaf_special(ctx, cell, name, arity);
  }
  push_plain(ctx, cell);
}

void finish_task(BuildCtx& ctx, const BuildTask& task) {
  switch (task.kind) {
    case TaskKind::Expand: expand_cell(ctx, task.cell); return;
    case TaskKind::PushId: ctx.built.push_back(task.id); return;
    case TaskKind::MakePair: {
      const int right = ctx.built.back();
      ctx.built.pop_back();
      const int left = ctx.built.back();
      ctx.built.pop_back();
      Node node;
      node.kind = task.node_kind;
      node.left = left;
      node.right = right;
      ctx.built.push_back(add_node(ctx.prog, std::move(node)));
      return;
    }
    case TaskKind::MakeSoft: {
      const int other = ctx.built.back();
      ctx.built.pop_back();
      const int right = ctx.built.back();
      ctx.built.pop_back();
      const int left = ctx.built.back();
      ctx.built.pop_back();
      Node node;
      node.kind = NodeKind::Soft;
      node.left = left;
      node.right = right;
      node.other = other;
      ctx.built.push_back(add_node(ctx.prog, std::move(node)));
      return;
    }
    case TaskKind::FinishPick:
      ctx.prog.nodes[static_cast<std::size_t>(task.id)].other = ctx.built.back();
      ctx.built.pop_back();
      ctx.built.push_back(task.id);
      return;
    case TaskKind::FinishAssert:
      ctx.prog.nodes[static_cast<std::size_t>(task.id)].left = ctx.built.back();
      ctx.built.pop_back();
      ctx.built.push_back(task.id);
      return;
    case TaskKind::MakeConj: {
      int right = ctx.built.back();
      ctx.built.pop_back();
      for (std::size_t i = 1; i < task.count; ++i) {
        const int left = ctx.built.back();
        ctx.built.pop_back();
        Node node;
        node.kind = NodeKind::Conj;
        node.left = left;
        node.right = right;
        right = add_node(ctx.prog, std::move(node));
      }
      ctx.built.push_back(right);
      return;
    }
  }
}

}  // namespace

int lgt_build_node(LgtProg& prog, const Heap& heap, const OperatorTable& ops, Cell cell,
                   const std::vector<VarName>& names) {
  BuildCtx ctx{prog, heap, ops, names, {}, {}, {}};
  ctx.tasks.push_back(BuildTask{TaskKind::Expand, NodeKind::Plain, cell, -1, 0});
  while (!ctx.tasks.empty()) {
    const BuildTask task = ctx.tasks.back();
    ctx.tasks.pop_back();
    finish_task(ctx, task);
  }
  return ctx.built.back();
}

}  // namespace mosa
