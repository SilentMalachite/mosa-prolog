#include "harness.hpp"
#include "mosa/atom.hpp"
#include "mosa/heap.hpp"
#include "mosa/writer.hpp"

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

// 全引数が次ノードを指すアリティ arity・周期 period の高アリティ循環項を作る。
mosa::Cell make_wide_cycle(mosa::AtomTable& atoms, mosa::Heap& heap, std::string_view functor, std::size_t arity,
                           std::size_t period) {
  const auto f = atoms.intern(functor);
  const mosa::Cell root = heap.fresh_ref();
  mosa::Cell term = root;
  std::vector<mosa::Cell> args(arity);
  for (std::size_t step = 0; step < period; ++step) {
    args.assign(arity, term);
    term = heap.structure(f, args);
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

// 片側だけ共有 DAG・他方が非共有の展開木でも、ペア単位で正しく比較できること。
void check_dag_vs_tree() {
  mosa::AtomTable left_atoms;
  mosa::Heap left_heap(left_atoms);
  mosa::AtomTable right_atoms;
  mosa::Heap right_heap(right_atoms);
  (void)right_atoms.intern("pad_for_id_shift");

  const auto lf = left_atoms.intern("f");
  const auto lg = left_atoms.intern("g");
  const auto rf = right_atoms.intern("f");
  const auto rg = right_atoms.intern("g");
  const mosa::Cell s =
      left_heap.structure(lg, std::array<mosa::Cell, 2>{left_heap.atom(left_atoms.intern("a")),
                                                        left_heap.atom(left_atoms.intern("b"))});
  const mosa::Cell dag = left_heap.structure(lf, std::array<mosa::Cell, 2>{s, s});

  const mosa::Cell ra = right_heap.atom(right_atoms.intern("a"));
  const mosa::Cell rb = right_heap.atom(right_atoms.intern("b"));
  const mosa::Cell rc = right_heap.atom(right_atoms.intern("c"));
  const mosa::Cell tree_eq = right_heap.structure(
      rf, std::array<mosa::Cell, 2>{right_heap.structure(rg, std::array<mosa::Cell, 2>{ra, rb}),
                                    right_heap.structure(rg, std::array<mosa::Cell, 2>{ra, rb})});
  const mosa::Cell tree_ne = right_heap.structure(
      rf, std::array<mosa::Cell, 2>{right_heap.structure(rg, std::array<mosa::Cell, 2>{ra, rb}),
                                    right_heap.structure(rg, std::array<mosa::Cell, 2>{ra, rc})});
  mosa_test::check(mosa::same_term(left_heap, dag, {}, right_heap, tree_eq, {}), "dag vs unfolded tree equal");
  mosa_test::check(!mosa::same_term(left_heap, dag, {}, right_heap, tree_ne, {}), "dag vs unfolded tree mismatch");
}

// 別 AtomTable で数値アトム ID がずれていても、名前で正しく比較する（L-1）。
void check_shifted_atom_ids() {
  mosa::AtomTable left_atoms;
  mosa::Heap left_heap(left_atoms);
  mosa::AtomTable right_atoms;
  mosa::Heap right_heap(right_atoms);
  (void)right_atoms.intern("shift_0");
  (void)right_atoms.intern("shift_1");
  (void)right_atoms.intern("shift_2");

  const mosa::Cell lf = make_unary_cycle(left_atoms, left_heap, "f", 1);
  const mosa::Cell rf = make_unary_cycle(right_atoms, right_heap, "f", 1);
  const mosa::Cell rg = make_unary_cycle(right_atoms, right_heap, "g", 1);
  mosa_test::check(left_atoms.intern("f") != right_atoms.intern("f"), "shifted functor ids differ");
  mosa_test::check(mosa::same_term(left_heap, lf, {}, right_heap, rf, {}), "shifted ids cyclic f == f");
  mosa_test::check(!mosa::same_term(left_heap, lf, {}, right_heap, rg, {}), "shifted ids cyclic f != g");

  const mosa::Cell la = left_heap.atom(left_atoms.intern("a"));
  const mosa::Cell ra = right_heap.atom(right_atoms.intern("a"));
  const mosa::Cell rb = right_heap.atom(right_atoms.intern("b"));
  mosa_test::check(left_atoms.intern("a") != right_atoms.intern("a"), "shifted atom ids differ");
  mosa_test::check(mosa::same_term(left_heap, la, {}, right_heap, ra, {}), "shifted ids atom a == a");
  mosa_test::check(!mosa::same_term(left_heap, la, {}, right_heap, rb, {}), "shifted ids atom a != b");

  const mosa::Cell ldag = make_struct_dag(left_atoms, left_heap, 70, la);
  const mosa::Cell rdag = make_struct_dag(right_atoms, right_heap, 70, ra);
  mosa_test::check(mosa::same_term(left_heap, ldag, {}, right_heap, rdag, {}), "shifted ids dag70 equal");
  mosa_test::check(mosa::same_term(left_heap, la, {}, left_heap, la, {}), "same-heap atom a == a");
  mosa_test::check(!mosa::same_term(left_heap, la, {}, left_heap, left_heap.atom(left_atoms.intern("b")), {}),
                   "same-heap atom a != b");
}

bool hits_heap_limit(const mosa::Heap& left_heap, mosa::Cell left, const mosa::Heap& right_heap, mosa::Cell right) {
  try {
    (void)mosa::same_term(left_heap, left, {}, right_heap, right, {});
  } catch (const mosa::ResourceLimit& error) {
    return std::string_view{error.what()} == "heap_limit";
  }
  return false;
}

// 互いに素な周期の循環項では組表が p*q に膨張するため、PairNumbers と同様に上限で止まる（M-2）。
void check_heap_limit() {
  constexpr std::size_t kLimit16MiB = std::size_t{16} << 17;
  constexpr std::size_t kLimit1MiB = std::size_t{1} << 17;

  mosa::AtomTable atoms;
  mosa::Heap heap(atoms, kLimit16MiB);
  const mosa::Cell p200 = make_unary_cycle(atoms, heap, "f", 200);
  const mosa::Cell p201 = make_unary_cycle(atoms, heap, "f", 201);
  mosa_test::check(mosa::same_term(heap, p200, {}, heap, p201, {}), "16 MiB allows period 200 == 201");

  const mosa::Cell p2000 = make_unary_cycle(atoms, heap, "f", 2000);
  const mosa::Cell p2001 = make_unary_cycle(atoms, heap, "f", 2001);
  mosa_test::check(hits_heap_limit(heap, p2000, heap, p2001), "16 MiB stops period 2000 vs 2001");

  // 片側だけ小さい上限でも、別ヒープ比較の両方を検査して止める。
  mosa::AtomTable small_atoms;
  mosa::Heap small_heap(small_atoms, kLimit1MiB);
  mosa::AtomTable wide_atoms;
  mosa::Heap wide_heap(wide_atoms);
  const mosa::Cell s500 = make_unary_cycle(small_atoms, small_heap, "f", 500);
  const mosa::Cell w501 = make_unary_cycle(wide_atoms, wide_heap, "f", 501);
  mosa_test::check(hits_heap_limit(small_heap, s500, wide_heap, w501), "cross-heap stops when left limit is small");
  mosa_test::check(hits_heap_limit(wide_heap, w501, small_heap, s500), "cross-heap stops when right limit is small");

  // インライン 64 組以内で完結する比較は極小上限でも例外を出さない。
  mosa::AtomTable tiny_atoms;
  mosa::Heap tiny_heap(tiny_atoms, 1024);
  const mosa::Cell t4 = make_unary_cycle(tiny_atoms, tiny_heap, "f", 4);
  const mosa::Cell t5 = make_unary_cycle(tiny_atoms, tiny_heap, "f", 5);
  mosa_test::check(mosa::same_term(tiny_heap, t4, {}, tiny_heap, t5, {}), "tiny heap inline cycle 4 == 5");
}

// 64 組のインライン枠を埋めた直後の 65 個目が不一致の Str なら、表を拡張・課金せず false を返す（L-2）。
void check_mismatch_at_65th_str_no_grow() {
  mosa::AtomTable atoms;
  mosa::Heap tiny_heap(atoms, 100);
  const mosa::Cell a = tiny_heap.atom(atoms.intern("a"));
  const std::array<mosa::Cell, 7> elems7{a, a, a, a, a, a, a};
  const std::array<mosa::Cell, 9> elems9{a, a, a, a, a, a, a, a, a};
  const mosa::Cell c7 = make_list_cycle(tiny_heap, elems7);
  const mosa::Cell c9 = make_list_cycle(tiny_heap, elems9);

  // pair/2 の 1 組と C7×C9 の 63 組でインライン 64 枠をちょうど使い切り、65 個目で第 2 引数を比べる。
  const auto pair_fn = atoms.intern("pair");
  const auto f = atoms.intern("f");
  const auto g = atoms.intern("g");
  const mosa::Cell fa = tiny_heap.structure(f, std::array<mosa::Cell, 1>{a});
  const mosa::Cell ga = tiny_heap.structure(g, std::array<mosa::Cell, 1>{a});
  const mosa::Cell faa = tiny_heap.structure(f, std::array<mosa::Cell, 2>{a, a});

  const mosa::Cell left = tiny_heap.structure(pair_fn, std::array<mosa::Cell, 2>{c7, fa});
  const mosa::Cell right_diff_fn = tiny_heap.structure(pair_fn, std::array<mosa::Cell, 2>{c9, ga});
  const mosa::Cell right_diff_arity = tiny_heap.structure(pair_fn, std::array<mosa::Cell, 2>{c9, faa});
  const mosa::Cell right_same_fn = tiny_heap.structure(pair_fn, std::array<mosa::Cell, 2>{c9, fa});

  mosa_test::check(!mosa::same_term(tiny_heap, left, {}, tiny_heap, right_diff_fn, {}),
                   "65th mismatching functor returns false without growing");
  mosa_test::check(!mosa::same_term(tiny_heap, left, {}, tiny_heap, right_diff_arity, {}),
                   "65th mismatching arity returns false without growing");
  mosa_test::check(hits_heap_limit(tiny_heap, left, tiny_heap, right_same_fn),
                   "65th matching Str still grows and hits tiny heap limit");
}

// 256 枠へ昇格後に 128 組埋めた直後の 129 個目が不一致の Str なら、再拡張・課金せず false を返す（L-1）。
void check_mismatch_at_129th_str_no_grow() {
  mosa::AtomTable atoms;
  mosa::Heap bounded_heap(atoms, 500);
  const mosa::Cell a = bounded_heap.atom(atoms.intern("a"));
  const std::vector<mosa::Cell> elems7(7, a);
  const std::vector<mosa::Cell> elems18(18, a);
  const mosa::Cell c7 = make_list_cycle(bounded_heap, elems7);
  const mosa::Cell c18 = make_list_cycle(bounded_heap, elems18);

  // pair/2（1 組）+ C7×C18（126 組）+ wrap/1（128 組目）で 256 枠の半数をちょうど埋め、129 個目で中身を比べる。
  const auto pair_fn = atoms.intern("pair");
  const auto wrap_fn = atoms.intern("wrap");
  const auto f = atoms.intern("f");
  const auto g = atoms.intern("g");
  const mosa::Cell w_fa = bounded_heap.structure(wrap_fn, std::array<mosa::Cell, 1>{
                                                              bounded_heap.structure(f, std::array<mosa::Cell, 1>{a})});
  const mosa::Cell w_ga = bounded_heap.structure(wrap_fn, std::array<mosa::Cell, 1>{
                                                              bounded_heap.structure(g, std::array<mosa::Cell, 1>{a})});
  const mosa::Cell w_faa =
      bounded_heap.structure(wrap_fn, std::array<mosa::Cell, 1>{
                                          bounded_heap.structure(f, std::array<mosa::Cell, 2>{a, a})});

  const mosa::Cell left = bounded_heap.structure(pair_fn, std::array<mosa::Cell, 2>{c7, w_fa});
  const mosa::Cell right_diff_fn = bounded_heap.structure(pair_fn, std::array<mosa::Cell, 2>{c18, w_ga});
  const mosa::Cell right_diff_arity = bounded_heap.structure(pair_fn, std::array<mosa::Cell, 2>{c18, w_faa});
  const mosa::Cell right_same_fn = bounded_heap.structure(pair_fn, std::array<mosa::Cell, 2>{c18, w_fa});

  mosa_test::check(!mosa::same_term(bounded_heap, left, {}, bounded_heap, right_diff_fn, {}),
                   "129th mismatching functor returns false without regrowing");
  mosa_test::check(!mosa::same_term(bounded_heap, left, {}, bounded_heap, right_diff_arity, {}),
                   "129th mismatching arity returns false without regrowing");
  mosa_test::check(hits_heap_limit(bounded_heap, left, bounded_heap, right_same_fn),
                   "129th matching Str still regrows and hits bounded heap limit");
}

// 高アリティ×異周期の循環項でもイテレータ枠により OOM せず、歩行枠を含めた上限で止まる（M-1）。
void check_high_arity_cycle_limit() {
  constexpr std::size_t kLimit1MiB = std::size_t{1} << 17;
  constexpr std::size_t kLimit16MiB = std::size_t{16} << 17;
  constexpr std::size_t kArity = 1024;

  // 1 MiB 上限の周期 60 vs 61（合計 124,027 語）が省メモリで正常完了し、末尾引数だけの差も検出する。
  mosa::AtomTable small_atoms;
  mosa::Heap small_heap(small_atoms, kLimit1MiB);
  const mosa::Cell s60 = make_wide_cycle(small_atoms, small_heap, "f", kArity, 60);
  const mosa::Cell s61 = make_wide_cycle(small_atoms, small_heap, "f", kArity, 61);
  mosa_test::check(mosa::same_term(small_heap, s60, {}, small_heap, s61, {}),
                   "1 MiB arity-1024 cycle 60 == 61 succeeds without todo blowup");

  const mosa::Cell a = small_heap.atom(small_atoms.intern("a"));
  const mosa::Cell b = small_heap.atom(small_atoms.intern("b"));
  std::vector<mosa::Cell> wide_a(kArity, a);
  std::vector<mosa::Cell> wide_b(kArity, a);
  wide_b.back() = b;
  const auto f = small_atoms.intern("f");
  mosa_test::check(!mosa::same_term(small_heap, small_heap.structure(f, wide_a), {}, small_heap,
                                    small_heap.structure(f, wide_b), {}),
                   "arity-1024 mismatch at last argument is detected");

  // 16 MiB 上限の周期 800 vs 801（合計 1,641,027 語）は組表＋歩行枠の合算が上限を超え、OOM 前に止まる。
  mosa::AtomTable atoms;
  mosa::Heap heap(atoms, kLimit16MiB);
  const mosa::Cell p800 = make_wide_cycle(atoms, heap, "f", kArity, 800);
  const mosa::Cell p801 = make_wide_cycle(atoms, heap, "f", kArity, 801);
  mosa_test::check(hits_heap_limit(heap, p800, heap, p801),
                   "16 MiB arity-1024 cycle 800 vs 801 stops at heap_limit");
}

mosa::Cell make_var_list(mosa::Heap& heap, std::span<const mosa::Cell> vars, mosa::Cell tail) {
  mosa::Cell list = tail;
  for (std::size_t index = vars.size(); index > 0; --index) {
    list = heap.list(vars[index - 1U], list);
  }
  return list;
}

// 多数変数・多数名前表の移行（inline 64 / linear 32 超）と昇格後の共有変数一致を確認する（H-1, L-3）。
void check_many_vars_and_names() {
  constexpr std::size_t kVars = 1000;
  mosa::AtomTable left_atoms;
  mosa::Heap left_heap(left_atoms);
  mosa::AtomTable right_atoms;
  mosa::Heap right_heap(right_atoms);
  (void)right_heap.fresh_ref();

  std::vector<mosa::Cell> lvars;
  std::vector<mosa::Cell> lvars2;
  std::vector<mosa::Cell> rvars;
  std::vector<mosa::VarName> lnames;
  std::vector<mosa::VarName> rnames;
  for (std::size_t i = 0; i < kVars; ++i) {
    const mosa::Cell lv = left_heap.fresh_ref();
    const mosa::Cell lv2 = left_heap.fresh_ref();
    const mosa::Cell rv = right_heap.fresh_ref();
    lvars.push_back(lv);
    lvars2.push_back(lv2);
    rvars.push_back(rv);
    const std::string label = "V" + std::to_string(i);
    lnames.push_back(mosa::VarName{label, lv});
    rnames.push_back(mosa::VarName{label, rv});
  }
  // 同一セルに重複した名前がある場合、先頭のエントリを優先する。
  lnames.push_back(mosa::VarName{"DUP_L", lvars[0]});
  rnames.push_back(mosa::VarName{"DUP_R", rvars[0]});

  // 昇格後に先頭・中央・末尾の既出変数が再出現する共有リストを作る。
  auto with_revisits = [](mosa::Heap& heap, mosa::AtomTable& atoms, const std::vector<mosa::Cell>& vars) {
    std::vector<mosa::Cell> seq = vars;
    seq.push_back(vars[0]);
    seq.push_back(vars[kVars / 2U]);
    seq.push_back(vars[kVars - 1U]);
    return make_var_list(heap, seq, heap.atom(atoms.intern("[]")));
  };
  const mosa::Cell llist = with_revisits(left_heap, left_atoms, lvars);
  const mosa::Cell llist2 = with_revisits(left_heap, left_atoms, lvars2);
  const mosa::Cell rlist = with_revisits(right_heap, right_atoms, rvars);
  mosa_test::check(lvars[0].raw() != lvars2[0].raw(), "same-heap distinct var cells differ");
  mosa_test::check(mosa::same_term(left_heap, llist, {}, right_heap, rlist, {}),
                   "1000 vars with shared revisits cross-heap equal");
  mosa_test::check(mosa::same_term(left_heap, llist, {}, left_heap, llist2, {}),
                   "1000 vars with shared revisits same-heap distinct cells equal");
  mosa_test::check(mosa::same_term(left_heap, llist, lnames, right_heap, rlist, rnames),
                   "1000 vars named equal with shared revisits and duplicate tail");

  rnames[kVars - 1U].name = "OTHER";
  mosa_test::check(!mosa::same_term(left_heap, llist, lnames, right_heap, rlist, rnames),
                   "1000 vars last name mismatch");
}

// 昇格後（64 変数超）の全単射違反（片側共有・逆側共有・既出変数の交差）を検出する（H-1）。
void check_many_vars_bijection_mismatch() {
  constexpr std::size_t kVars = 1000;
  mosa::AtomTable left_atoms;
  mosa::Heap left_heap(left_atoms);
  mosa::AtomTable right_atoms;
  mosa::Heap right_heap(right_atoms);

  std::vector<mosa::Cell> lvars;
  std::vector<mosa::Cell> rvars;
  for (std::size_t i = 0; i < kVars; ++i) {
    lvars.push_back(left_heap.fresh_ref());
    rvars.push_back(right_heap.fresh_ref());
  }
  const mosa::Cell lnil = left_heap.atom(left_atoms.intern("[]"));
  const mosa::Cell rnil = right_heap.atom(right_atoms.intern("[]"));
  const mosa::Cell lfresh = left_heap.fresh_ref();
  const mosa::Cell rfresh = right_heap.fresh_ref();

  const mosa::Cell l_extra = make_var_list(left_heap, lvars, left_heap.list(lfresh, lnil));
  const mosa::Cell r_extra = make_var_list(right_heap, rvars, right_heap.list(rfresh, rnil));
  const mosa::Cell l_revisit0 = make_var_list(left_heap, lvars, left_heap.list(lvars[0], lnil));
  const mosa::Cell r_revisit0 = make_var_list(right_heap, rvars, right_heap.list(rvars[0], rnil));
  const mosa::Cell r_revisit1 = make_var_list(right_heap, rvars, right_heap.list(rvars[1], rnil));

  mosa_test::check(!mosa::same_term(left_heap, l_extra, {}, right_heap, r_revisit0, {}),
                   "1000 vars right-only sharing mismatch");
  mosa_test::check(!mosa::same_term(left_heap, l_revisit0, {}, right_heap, r_extra, {}),
                   "1000 vars left-only sharing mismatch");
  mosa_test::check(!mosa::same_term(left_heap, l_revisit0, {}, right_heap, r_revisit1, {}),
                   "1000 vars crossed known vars mismatch");
}

}  // namespace

int main() {
  check_single_branch_cycles();
  check_multi_branch_cycles();
  check_cycles_with_vars();
  check_shared_dag_depth(64, "dag64");
  check_shared_dag_depth(65, "dag65");
  check_shared_dag_depth(128, "dag128");
  check_shared_dag_depth(300, "dag300");
  check_same_heap_shared_subterm_vars();
  check_dag_vs_tree();
  check_shifted_atom_ids();
  check_heap_limit();
  check_mismatch_at_65th_str_no_grow();
  check_mismatch_at_129th_str_no_grow();
  check_high_arity_cycle_limit();
  check_many_vars_and_names();
  check_many_vars_bijection_mismatch();
  return mosa_test::failures();
}
