#include "harness.hpp"
#include "mosa/atom.hpp"
#include "mosa/heap.hpp"
#include "mosa/writer.hpp"

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace {

// f(f(...(X)...)) の周期 period の自己循環項を作る。
mosa::Cell make_unary_cycle(mosa::AtomTable& atoms, mosa::Heap& heap, std::string_view functor, std::size_t period) {
  const auto f = atoms.intern(functor);
  const mosa::Cell root = heap.fresh_ref();
  mosa::Cell term = root;
  for (std::size_t step = 0; step < period; ++step) {
    term = heap.structure(f, std::array<mosa::Cell, 1>{term});
  }
  heap.bind(root, term);
  return root;
}

// 要素列 elems を繰り返す循環リストを作る。
mosa::Cell make_list_cycle(mosa::Heap& heap, std::span<const mosa::Cell> elems) {
  const mosa::Cell root = heap.fresh_ref();
  mosa::Cell tail = root;
  for (std::size_t index = elems.size(); index > 0; --index) {
    tail = heap.list(elems[index - 1U], tail);
  }
  heap.bind(root, tail);
  return root;
}

// 深さ depth の二分共有 DAG T_{i+1} = f(T_i, T_i) を作る。
mosa::Cell make_struct_dag(mosa::AtomTable& atoms, mosa::Heap& heap, std::size_t depth, mosa::Cell leaf) {
  const auto f = atoms.intern("f");
  mosa::Cell current = leaf;
  for (std::size_t level = 0; level < depth; ++level) {
    current = heap.structure(f, std::array<mosa::Cell, 2>{current, current});
  }
  return current;
}

// 深さ depth のリスト共有 DAG L_{i+1} = [L_i|L_i] を作る。
mosa::Cell make_list_dag(mosa::Heap& heap, std::size_t depth, mosa::Cell leaf) {
  mosa::Cell current = leaf;
  for (std::size_t level = 0; level < depth; ++level) {
    current = heap.list(current, current);
  }
  return current;
}

void check_single_branch_cycles() {
  mosa::AtomTable atoms;
  mosa::Heap heap(atoms);
  const mosa::Cell x = make_unary_cycle(atoms, heap, "f", 1);
  const mosa::Cell y = make_unary_cycle(atoms, heap, "f", 1);
  mosa_test::check(mosa::same_term(heap, x, {}, heap, y, {}), "same-heap f(X) == f(Y)");

  mosa::AtomTable other_atoms;
  mosa::Heap other_heap(other_atoms);
  const mosa::Cell z = make_unary_cycle(other_atoms, other_heap, "f", 1);
  mosa_test::check(mosa::same_term(heap, x, {}, other_heap, z, {}), "cross-heap f(X) == f(Z)");

  // 周期が異なっても展開した無限有理木が同じなら一致する。
  const mosa::Cell p2 = make_unary_cycle(other_atoms, other_heap, "f", 2);
  const mosa::Cell p3 = make_unary_cycle(atoms, heap, "f", 3);
  const mosa::Cell p5 = make_unary_cycle(other_atoms, other_heap, "f", 5);
  mosa_test::check(mosa::same_term(heap, x, {}, other_heap, p2, {}), "period 1 == period 2");
  mosa_test::check(mosa::same_term(heap, p3, {}, other_heap, p5, {}), "coprime periods 3 == 5");

  // 関数子が途中で異なる循環項や有限項とは一致しない。
  const mosa::Cell fg = heap.fresh_ref();
  const mosa::Cell inner_g = heap.structure(atoms.intern("g"), std::array<mosa::Cell, 1>{fg});
  heap.bind(fg, heap.structure(atoms.intern("f"), std::array<mosa::Cell, 1>{inner_g}));
  mosa_test::check(!mosa::same_term(heap, x, {}, heap, fg, {}), "f(X) != f(g(Y))");

  const auto f = atoms.intern("f");
  mosa::Cell finite = heap.atom(atoms.intern("a"));
  for (int i = 0; i < 3; ++i) finite = heap.structure(f, std::array<mosa::Cell, 1>{finite});
  mosa_test::check(!mosa::same_term(heap, x, {}, heap, finite, {}), "cyclic != finite");

  const mosa::Cell a = heap.atom(atoms.intern("a"));
  const mosa::Cell b = heap.atom(atoms.intern("b"));
  const mosa::Cell c = heap.atom(atoms.intern("c"));
  const mosa::Cell l1 = make_list_cycle(heap, std::array<mosa::Cell, 1>{a});
  const mosa::Cell l2 = make_list_cycle(heap, std::array<mosa::Cell, 2>{a, a});
  const mosa::Cell lab = make_list_cycle(heap, std::array<mosa::Cell, 2>{a, b});
  const mosa::Cell lac = make_list_cycle(heap, std::array<mosa::Cell, 2>{a, c});
  mosa_test::check(mosa::same_term(heap, l1, {}, heap, l2, {}), "cyclic list period 1 == 2");
  mosa_test::check(!mosa::same_term(heap, lab, {}, heap, lac, {}), "cyclic list element mismatch");
}

void check_multi_branch_cycles() {
  mosa::AtomTable left_atoms;
  mosa::Heap left_heap(left_atoms);
  mosa::AtomTable right_atoms;
  mosa::Heap right_heap(right_atoms);

  // 多分岐の自己循環はメモ化なしだと todo が無限伸長して OOM になる。
  const auto lf = left_atoms.intern("f");
  const auto rf = right_atoms.intern("f");
  const mosa::Cell x1 = left_heap.fresh_ref();
  left_heap.bind(x1, left_heap.structure(lf, std::array<mosa::Cell, 2>{x1, x1}));
  const mosa::Cell x2 = left_heap.fresh_ref();
  left_heap.bind(x2, left_heap.structure(lf, std::array<mosa::Cell, 2>{x2, x2}));
  const mosa::Cell y = right_heap.fresh_ref();
  right_heap.bind(y, right_heap.structure(rf, std::array<mosa::Cell, 2>{y, y}));
  mosa_test::check(mosa::same_term(left_heap, x1, {}, left_heap, x2, {}), "same-heap f(X,X) == f(Y,Y)");
  mosa_test::check(mosa::same_term(left_heap, x1, {}, right_heap, y, {}), "cross-heap f(X,X) == f(Y,Y)");

  const mosa::Cell l1 = left_heap.fresh_ref();
  left_heap.bind(l1, left_heap.list(l1, l1));
  const mosa::Cell l2 = right_heap.fresh_ref();
  right_heap.bind(l2, right_heap.list(l2, l2));
  mosa_test::check(mosa::same_term(left_heap, l1, {}, right_heap, l2, {}), "bi-cyclic list [L1|L1] == [L2|L2]");

  // 第 1 引数の戻り辺をスキップしても、第 2 引数の違いは見落とさない。
  const mosa::Cell xa = left_heap.fresh_ref();
  left_heap.bind(xa, left_heap.structure(lf, std::array<mosa::Cell, 2>{xa, left_heap.atom(left_atoms.intern("a"))}));
  const mosa::Cell yb = right_heap.fresh_ref();
  right_heap.bind(yb, right_heap.structure(rf, std::array<mosa::Cell, 2>{yb, right_heap.atom(right_atoms.intern("b"))}));
  mosa_test::check(!mosa::same_term(left_heap, xa, {}, right_heap, yb, {}), "f(X,a) != f(Y,b)");
}

void check_cycles_with_vars() {
  mosa::AtomTable left_atoms;
  mosa::Heap left_heap(left_atoms);
  mosa::AtomTable right_atoms;
  mosa::Heap right_heap(right_atoms);

  const auto lf = left_atoms.intern("f");
  const auto rf = right_atoms.intern("f");
  const mosa::Cell v1 = left_heap.fresh_ref();
  const mosa::Cell cx = left_heap.fresh_ref();
  left_heap.bind(cx, left_heap.structure(lf, std::array<mosa::Cell, 2>{v1, cx}));

  // 右辺が同一変数 V2 を 2 段で繰り返す場合のみ、左辺の単一変数 V1 と全単射になる。
  const mosa::Cell v2 = right_heap.fresh_ref();
  const mosa::Cell cy_same = right_heap.fresh_ref();
  const mosa::Cell inner_same = right_heap.structure(rf, std::array<mosa::Cell, 2>{v2, cy_same});
  right_heap.bind(cy_same, right_heap.structure(rf, std::array<mosa::Cell, 2>{v2, inner_same}));

  const std::array<mosa::VarName, 1> left_v{mosa::VarName{"V", v1}};
  const std::array<mosa::VarName, 1> right_v{mosa::VarName{"V", v2}};
  const std::array<mosa::VarName, 1> right_w{mosa::VarName{"W", v2}};
  mosa_test::check(mosa::same_term(left_heap, cx, {}, right_heap, cy_same, {}), "cyclic same var unnamed");
  mosa_test::check(mosa::same_term(left_heap, cx, left_v, right_heap, cy_same, right_v), "cyclic same var named");
  mosa_test::check(!mosa::same_term(left_heap, cx, left_v, right_heap, cy_same, right_w), "cyclic var name mismatch");

  // 右辺が別変数 V2, V3 を交互に含む場合は全単射が崩れる。
  const mosa::Cell v3 = right_heap.fresh_ref();
  const mosa::Cell cy_diff = right_heap.fresh_ref();
  const mosa::Cell inner_diff = right_heap.structure(rf, std::array<mosa::Cell, 2>{v3, cy_diff});
  right_heap.bind(cy_diff, right_heap.structure(rf, std::array<mosa::Cell, 2>{v2, inner_diff}));
  mosa_test::check(!mosa::same_term(left_heap, cx, {}, right_heap, cy_diff, {}), "cyclic distinct vars mismatch");
}

void check_shared_dag_depth(std::size_t depth, std::string_view label) {
  mosa::AtomTable left_atoms;
  mosa::Heap left_heap(left_atoms);
  mosa::AtomTable right_atoms;
  mosa::Heap right_heap(right_atoms);

  const mosa::Cell la = make_struct_dag(left_atoms, left_heap, depth, left_heap.atom(left_atoms.intern("a")));
  const mosa::Cell ra = make_struct_dag(right_atoms, right_heap, depth, right_heap.atom(right_atoms.intern("a")));
  const mosa::Cell rb = make_struct_dag(right_atoms, right_heap, depth, right_heap.atom(right_atoms.intern("b")));
  mosa_test::check(mosa::same_term(left_heap, la, {}, right_heap, ra, {}), std::string{label} + " struct atom equal");
  mosa_test::check(!mosa::same_term(left_heap, la, {}, right_heap, rb, {}), std::string{label} + " struct atom differs");

  const mosa::Cell ll = make_list_dag(left_heap, depth, left_heap.atom(left_atoms.intern("a")));
  const mosa::Cell rl = make_list_dag(right_heap, depth, right_heap.atom(right_atoms.intern("a")));
  mosa_test::check(mosa::same_term(left_heap, ll, {}, right_heap, rl, {}), std::string{label} + " list equal");

  // 同一ヒープ・同一セルでも VarName 表が異なれば最深部の葉まで検査して不一致を返す。
  const mosa::Cell lv = left_heap.fresh_ref();
  const mosa::Cell rv = right_heap.fresh_ref();
  const mosa::Cell ldag = make_struct_dag(left_atoms, left_heap, depth, lv);
  const mosa::Cell rdag = make_struct_dag(right_atoms, right_heap, depth, rv);
  const std::array<mosa::VarName, 1> left_a{mosa::VarName{"A", lv}};
  const std::array<mosa::VarName, 1> left_b{mosa::VarName{"B", lv}};
  const std::array<mosa::VarName, 1> right_a{mosa::VarName{"A", rv}};
  const std::array<mosa::VarName, 1> right_b{mosa::VarName{"B", rv}};
  mosa_test::check(mosa::same_term(left_heap, ldag, left_a, right_heap, rdag, right_a),
                   std::string{label} + " cross-heap var equal");
  mosa_test::check(!mosa::same_term(left_heap, ldag, left_a, right_heap, rdag, right_b),
                   std::string{label} + " cross-heap var differs");
  mosa_test::check(!mosa::same_term(left_heap, ldag, left_a, left_heap, ldag, left_b),
                   std::string{label} + " same-cell different VarName");
}

void check_same_heap_shared_subterm_vars() {
  mosa::AtomTable atoms;
  mosa::Heap heap(atoms);
  const auto f = atoms.intern("f");
  const auto g = atoms.intern("g");
  const auto h = atoms.intern("h");

  // 同一ヒープ上の同一複合セル s = f(v2) を共有していても、外側の変数共有関係が違えば不一致。
  // 安易な (left.raw() == right.raw()) 短絡があると g(v1, s) と g(v2, s) を誤って true にしてしまう。
  const mosa::Cell v1 = heap.fresh_ref();
  const mosa::Cell v2 = heap.fresh_ref();
  const mosa::Cell s = heap.structure(f, std::array<mosa::Cell, 1>{v2});
  const mosa::Cell g1 = heap.structure(g, std::array<mosa::Cell, 2>{v1, s});
  const mosa::Cell g2 = heap.structure(g, std::array<mosa::Cell, 2>{v2, s});
  mosa_test::check(!mosa::same_term(heap, g1, {}, heap, g2, {}), "same-heap shared subterm g(v1,s) != g(v2,s)");

  const mosa::Cell h1 = heap.structure(h, std::array<mosa::Cell, 3>{s, v1, s});
  const mosa::Cell h2 = heap.structure(h, std::array<mosa::Cell, 3>{s, v2, s});
  mosa_test::check(!mosa::same_term(heap, h1, {}, heap, h2, {}), "same-heap shared subterm h(s,v1,s) != h(s,v2,s)");
  mosa_test::check(mosa::same_term(heap, h2, {}, heap, h2, {}), "same-heap shared subterm h(s,v2,s) == h(s,v2,s)");
}

}  // namespace

int main() {
  check_single_branch_cycles();
  check_multi_branch_cycles();
  check_cycles_with_vars();
  check_shared_dag_depth(64, "dag64");
  check_shared_dag_depth(300, "dag300");
  check_same_heap_shared_subterm_vars();
  return mosa_test::failures();
}
