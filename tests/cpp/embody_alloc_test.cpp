// Phase A: embody_leaf の 16 引数以下ゼロアロケーション・17 引数以上フォールバック・引数順序・共有項・heap_limit 安全性を検証する。
// 確保回数を数えるため、この試験の実行ファイルだけ大域の operator new と operator delete を置き換える。

#include "harness.hpp"
#include "machine/internal.hpp"
#include "mosa/machine.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

std::size_t g_news = 0;
std::size_t g_live = 0;

void* alloc_counted(std::size_t size) noexcept {
  ++g_news;
  void* block = std::malloc(size == 0 ? 1 : size);
  if (block != nullptr) ++g_live;
  return block;
}

void free_counted(void* block) noexcept {
  if (block == nullptr) return;
  --g_live;
  std::free(block);
}

// 3 OS（MSVC 含む）で std::aligned_alloc の有無や制約に依存せず C++17 std::align_val_t 確保を計数するため、
// 返却ポインタの手前への負オフセット参照（GCC -Warray-bounds）を避け、元ポインタとの対応を単方向リストで管理する
// （パディング幅の算出のみ std::bit_cast<std::uintptr_t> を使い、整数からポインタへの逆変換は行わない。
// g_news はアラインメントとオーバーフローの検査を通過した確保要求だけを数える）。
static_assert(sizeof(void*) == sizeof(std::uintptr_t));

struct AlignedNode {
  void* aligned;
  void* raw;
  AlignedNode* next;
};
static_assert(std::is_trivial_v<AlignedNode>);

AlignedNode* g_aligned_head = nullptr;

void* alloc_aligned_counted(std::size_t size, std::align_val_t alignment) noexcept {
  const auto raw_align = static_cast<std::size_t>(alignment);
  if (!std::has_single_bit(raw_align)) return nullptr;
  const std::size_t align = raw_align;
  const std::size_t payload = size == 0 ? 1 : size;
  if (payload > std::numeric_limits<std::size_t>::max() - align) return nullptr;
  ++g_news;
  void* const raw = std::malloc(payload + align);
  if (raw == nullptr) return nullptr;
  auto* const node = static_cast<AlignedNode*>(std::malloc(sizeof(AlignedNode)));
  if (node == nullptr) {
    std::free(raw);
    return nullptr;
  }
  auto* const raw_bytes = static_cast<unsigned char*>(raw);
  const std::uintptr_t base_addr = std::bit_cast<std::uintptr_t>(raw_bytes);
  const std::size_t pad = static_cast<std::size_t>((align - (base_addr & (align - 1))) & (align - 1));
  unsigned char* const aligned = raw_bytes + pad;
  node->aligned = aligned;
  node->raw = raw;
  node->next = g_aligned_head;
  g_aligned_head = node;
  ++g_live;
  return aligned;
}

void free_aligned_counted(void* block) noexcept {
  if (block == nullptr) return;
  AlignedNode** link = &g_aligned_head;
  while (*link != nullptr && (*link)->aligned != block) link = &(*link)->next;
  if (*link == nullptr) std::abort();
  AlignedNode* const node = *link;
  *link = node->next;
  void* const raw = node->raw;
  std::free(node);
  std::free(raw);
  --g_live;
}

}  // namespace

void* operator new(std::size_t size) {
  void* block = alloc_counted(size);
  if (block == nullptr) throw std::bad_alloc{};
  return block;
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return alloc_counted(size); }

void* operator new[](std::size_t size) {
  void* block = alloc_counted(size);
  if (block == nullptr) throw std::bad_alloc{};
  return block;
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return alloc_counted(size); }

void operator delete(void* block) noexcept { free_counted(block); }
void operator delete(void* block, std::size_t) noexcept { free_counted(block); }
void operator delete(void* block, const std::nothrow_t&) noexcept { free_counted(block); }
void operator delete[](void* block) noexcept { free_counted(block); }
void operator delete[](void* block, std::size_t) noexcept { free_counted(block); }
void operator delete[](void* block, const std::nothrow_t&) noexcept { free_counted(block); }

void* operator new(std::size_t size, std::align_val_t alignment) {
  void* block = alloc_aligned_counted(size, alignment);
  if (block == nullptr) throw std::bad_alloc{};
  return block;
}

void* operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept {
  return alloc_aligned_counted(size, alignment);
}

void* operator new[](std::size_t size, std::align_val_t alignment) {
  void* block = alloc_aligned_counted(size, alignment);
  if (block == nullptr) throw std::bad_alloc{};
  return block;
}

void* operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept {
  return alloc_aligned_counted(size, alignment);
}

void operator delete(void* block, std::align_val_t) noexcept { free_aligned_counted(block); }
void operator delete(void* block, std::size_t, std::align_val_t) noexcept { free_aligned_counted(block); }
void operator delete(void* block, std::align_val_t, const std::nothrow_t&) noexcept { free_aligned_counted(block); }
void operator delete[](void* block, std::align_val_t) noexcept { free_aligned_counted(block); }
void operator delete[](void* block, std::size_t, std::align_val_t) noexcept { free_aligned_counted(block); }
void operator delete[](void* block, std::align_val_t, const std::nothrow_t&) noexcept { free_aligned_counted(block); }

namespace {

void check_allocator_overloads() {
  const std::size_t live0 = g_live;
  const std::size_t news0 = g_news;
  void* const p = ::operator new(16, std::nothrow);
  void* volatile keep_p = p;
  mosa_test::check(keep_p != nullptr && g_news == news0 + 1 && g_live == live0 + 1, "nothrow scalar new counted");
  ::operator delete(p, std::nothrow);
  mosa_test::check(g_live == live0, "nothrow scalar delete balanced");

  const std::size_t news1 = g_news;
  void* const q = ::operator new[](32);
  void* volatile keep_q = q;
  mosa_test::check(keep_q != nullptr && g_news == news1 + 1 && g_live == live0 + 1, "array new counted");
  ::operator delete[](q, 32);
  mosa_test::check(g_live == live0, "sized array delete balanced");

  const std::size_t news2 = g_news;
  void* const r = ::operator new[](32, std::nothrow);
  void* volatile keep_r = r;
  mosa_test::check(keep_r != nullptr && g_news == news2 + 1 && g_live == live0 + 1, "nothrow array new counted");
  ::operator delete[](r, std::nothrow);
  mosa_test::check(g_live == live0, "nothrow array delete balanced");
}

void check_aligned_allocator_overloads() {
  constexpr std::align_val_t kAlign{64};
  const std::size_t live0 = g_live;

  const std::size_t news0 = g_news;
  void* const p = ::operator new(32, kAlign);
  void* volatile keep_p = p;
  mosa_test::check(keep_p != nullptr && (std::bit_cast<std::uintptr_t>(p) % 64) == 0 && g_news == news0 + 1 &&
                       g_live == live0 + 1,
                   "aligned scalar new counted and aligned");
  ::operator delete(p, 32, kAlign);
  mosa_test::check(g_live == live0, "sized aligned scalar delete balanced");

  const std::size_t news1 = g_news;
  void* const q = ::operator new(32, kAlign, std::nothrow);
  void* volatile keep_q = q;
  mosa_test::check(keep_q != nullptr && (std::bit_cast<std::uintptr_t>(q) % 64) == 0 && g_news == news1 + 1 &&
                       g_live == live0 + 1,
                   "nothrow aligned scalar new counted and aligned");
  ::operator delete(q, kAlign, std::nothrow);
  mosa_test::check(g_live == live0, "nothrow aligned scalar delete balanced");

  const std::size_t news2 = g_news;
  void* const r = ::operator new[](64, kAlign);
  void* volatile keep_r = r;
  mosa_test::check(keep_r != nullptr && (std::bit_cast<std::uintptr_t>(r) % 64) == 0 && g_news == news2 + 1 &&
                       g_live == live0 + 1,
                   "aligned array new counted and aligned");
  ::operator delete[](r, 64, kAlign);
  mosa_test::check(g_live == live0, "sized aligned array delete balanced");

  const std::size_t news3 = g_news;
  void* const s = ::operator new[](64, kAlign, std::nothrow);
  void* volatile keep_s = s;
  mosa_test::check(keep_s != nullptr && (std::bit_cast<std::uintptr_t>(s) % 64) == 0 && g_news == news3 + 1 &&
                       g_live == live0 + 1,
                   "nothrow aligned array new counted and aligned");
  ::operator delete[](s, kAlign, std::nothrow);
  mosa_test::check(g_live == live0, "nothrow aligned array delete balanced");
}

void check_aligned_allocator_unsized_and_invalid() {
  constexpr std::align_val_t kAlign{64};
  const std::size_t live0 = g_live;

  void* const u = ::operator new(32, kAlign);
  void* volatile keep_u = u;
  mosa_test::check(keep_u != nullptr && g_live == live0 + 1, "aligned scalar new for unsized delete");
  ::operator delete(u, kAlign);
  mosa_test::check(g_live == live0, "unsized aligned scalar delete balanced");

  void* const v = ::operator new[](64, kAlign);
  void* volatile keep_v = v;
  mosa_test::check(keep_v != nullptr && g_live == live0 + 1, "aligned array new for unsized delete");
  ::operator delete[](v, kAlign);
  mosa_test::check(g_live == live0, "unsized aligned array delete balanced");

  // 0・非 2 べき・size_t 上限付近のアライメントは std::bit_ceil の UB を踏まず nullptr を返すこと。
  // ::operator new の直接呼び出しはコンパイラの alloc_align 属性が 2 べき前提を仮定するため、alloc_aligned_counted を直接検証する。
  const std::size_t news_before_rejected = g_news;
  constexpr std::size_t kTopBit = std::size_t{1} << (std::numeric_limits<std::size_t>::digits - 1);
  mosa_test::check(alloc_aligned_counted(16, std::align_val_t{0}) == nullptr,
                   "zero alignment rejected");
  mosa_test::check(alloc_aligned_counted(16, std::align_val_t{24}) == nullptr,
                   "non-power-of-two alignment rejected");
  mosa_test::check(alloc_aligned_counted(std::numeric_limits<std::size_t>::max() - 32, std::align_val_t{kTopBit}) == nullptr,
                   "oversized power-of-two alignment overflow rejected");
  mosa_test::check(alloc_aligned_counted(16, std::align_val_t{kTopBit + 1}) == nullptr,
                   "oversized non-power-of-two alignment rejected without UB");
  mosa_test::check(g_news == news_before_rejected, "rejected aligned allocations do not increment g_news");
  mosa_test::check(g_live == live0, "rejected aligned allocations leave live count intact");
}

std::size_t measure_vector_allocs(std::size_t arity) {
  const std::size_t before = g_news;
  std::vector<mosa::Cell> probe(arity);
  // C++20 のヒープ確保除去（[expr.new]/13）を防ぐため、要素値に加えてバッファ先頭番地も volatile 経由で観測する。
  const void* volatile keep_ptr = probe.data();
  const volatile std::uint64_t touched = probe.empty() ? 0 : probe[0].raw();
  (void)keep_ptr;
  (void)touched;
  return g_news - before;
}

mosa::IrTerm make_leaf_goal(std::uint32_t atom, std::size_t arity, std::uint32_t arg_atom) {
  mosa::IrTerm goal;
  goal.atom = atom;
  goal.arity = static_cast<std::uint16_t>(arity);
  if (arity == 0) {
    goal.tag = mosa::IrTag::Atom;
    return goal;
  }
  goal.tag = mosa::IrTag::Fun;
  goal.args.reserve(arity);
  for (std::size_t i = 0; i < arity; ++i) {
    mosa::IrTerm arg;
    const std::size_t kind = i % 4;
    if (kind == 0) {
      arg.tag = mosa::IrTag::Var;
      arg.slot = 0;
    } else if (kind == 1) {
      arg.tag = mosa::IrTag::Atom;
      arg.atom = arg_atom;
    } else if (kind == 2) {
      arg.tag = mosa::IrTag::Int;
      arg.integer = static_cast<std::int64_t>(i);
    } else {
      arg.tag = mosa::IrTag::Anon;
    }
    goal.args.push_back(std::move(arg));
  }
  return goal;
}

void check_zero_alloc_up_to_16() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const auto pred = impl.atoms.intern("leaf_p");
  const auto val_atom = impl.atoms.intern("leaf_a");
  const std::vector<mosa::Cell> env{impl.heap.fresh_ref()};
  const std::array<std::size_t, 5> arities{0, 1, 2, 8, 16};
  for (const std::size_t arity : arities) {
    const mosa::IrTerm goal = make_leaf_goal(pred, arity, val_atom);
    const std::size_t live_before = g_live;
    const std::size_t before = g_news;
    const std::uint64_t at = mosa::embody_leaf(impl, goal, 42, 7, env, impl.user_module);
    const std::size_t news = g_news - before;
    const std::size_t live_after = g_live;
    const std::string label = "arity " + std::to_string(arity);
    mosa_test::check(news == 0, label + ": expected 0 allocations, got " + std::to_string(news));
    mosa_test::check(live_after == live_before, label + ": live allocations unchanged");
    const mosa::Goal frame = mosa::read_goal(impl, at);
    mosa_test::check(frame.name == pred && frame.arity == arity && frame.module == impl.user_module &&
                         frame.cut == 7 && frame.cont == 42,
                     label + ": frame header matches");
    bool has_prev_anon = false;
    mosa::Cell prev_anon{};
    for (std::size_t i = 0; i < arity; ++i) {
      const mosa::Cell cell = frame.arg(impl, i);
      const std::size_t kind = i % 4;
      if (kind == 0) mosa_test::check(cell.raw() == env[0].raw(), label + ": var arg matches");
      else if (kind == 1) mosa_test::check(cell.raw() == impl.heap.atom(val_atom).raw(), label + ": atom arg matches");
      else if (kind == 2) mosa_test::check(cell.tag() == mosa::Tag::Int && impl.heap.integer_value(cell) == static_cast<std::int64_t>(i), label + ": int arg matches");
      else {
        mosa_test::check(impl.heap.unbound(cell), label + ": anon arg is unbound ref");
        // 引数の実体化が枠確保より先に行われたことをヒープ番地の大小で確かめる。
        mosa_test::check(impl.heap.word(cell) < impl.heap.data() + at, label + ": anon allocated before goal frame");
        if (has_prev_anon) {
          mosa_test::check(mosa::compare_cells(impl, prev_anon, cell) < 0, label + ": anon args strictly ordered");
        }
        prev_anon = cell;
        has_prev_anon = true;
      }
    }
  }
}

void check_zero_alloc_call_leaf() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const auto call_atom = impl.atoms.intern("call");
  const std::vector<mosa::Cell> env{impl.heap.fresh_ref()};
  mosa::IrTerm goal;
  goal.tag = mosa::IrTag::Call;
  goal.atom = call_atom;
  goal.arity = 1;
  mosa::IrTerm arg;
  arg.tag = mosa::IrTag::Var;
  arg.slot = 0;
  goal.args.push_back(std::move(arg));
  const std::size_t live_before = g_live;
  const std::size_t before = g_news;
  const std::uint64_t at = mosa::embody_leaf(impl, goal, 99, 5, env, impl.user_module);
  const std::size_t news = g_news - before;
  const std::size_t live_after = g_live;
  mosa_test::check(news == 0, "IrTag::Call: expected 0 allocations, got " + std::to_string(news));
  mosa_test::check(live_after == live_before, "IrTag::Call: live allocations unchanged");
  const mosa::Goal frame = mosa::read_goal(impl, at);
  mosa_test::check(frame.name == call_atom && frame.arity == 1 && frame.cut == 5 && frame.cont == 99,
                   "IrTag::Call: frame header matches");
  mosa_test::check(frame.arg(impl, 0).raw() == env[0].raw(), "IrTag::Call: arg matches");
}

void check_fallback_above_16_and_order() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const auto pred = impl.atoms.intern("wide_p");
  const std::vector<mosa::Cell> env;
  const std::array<std::size_t, 2> arities{17, 32};
  for (const std::size_t arity : arities) {
    mosa::IrTerm goal;
    goal.tag = mosa::IrTag::Fun;
    goal.atom = pred;
    goal.arity = static_cast<std::uint16_t>(arity);
    goal.args.resize(arity);
    for (mosa::IrTerm& arg : goal.args) arg.tag = mosa::IrTag::Anon;
    const std::size_t expected_news = measure_vector_allocs(arity);
    const std::size_t live_before = g_live;
    const std::size_t before = g_news;
    const std::uint64_t at = mosa::embody_leaf(impl, goal, mosa::kNoFrame, 3, env, impl.user_module);
    const std::size_t news = g_news - before;
    const std::size_t live_after = g_live;
    const std::string label = "wide arity " + std::to_string(arity);
    mosa_test::check(expected_news >= 1 && news == expected_news,
                     label + ": expected " + std::to_string(expected_news) +
                         " fallback allocations, got " + std::to_string(news));
    mosa_test::check(live_after == live_before, label + ": fallback buffer freed");
    const mosa::Goal frame = mosa::read_goal(impl, at);
    mosa_test::check(frame.name == pred && frame.arity == arity, label + ": header ok");
    for (std::size_t i = 0; i < arity; ++i) {
      const mosa::Cell cur = frame.arg(impl, i);
      mosa_test::check(cur.tag() == mosa::Tag::Ref && impl.heap.unbound(cur), label + ": arg is unbound Ref");
      if (i + 1 < arity) {
        mosa_test::check(mosa::compare_cells(impl, cur, frame.arg(impl, i + 1)) < 0, label + ": @< order preserved");
      }
    }
    const mosa::Cell last = frame.arg(impl, arity - 1);
    mosa_test::check(impl.heap.word(last) < impl.heap.data() + at, label + ": args allocated before goal frame");
  }
}

mosa::Cell make_shared_clause(mosa::Impl& impl, std::size_t arity, std::uint32_t f_atom, std::uint32_t g_atom,
                              std::uint32_t h_atom) {
  // compile_data.cpp の kShareWeight (= 64) を確実に超えるよう、f(g(1, 2), h(3, 4)) を 4 段重ねた共有項を組む。
  const std::array<mosa::Cell, 2> g_args{impl.heap.integer(1), impl.heap.integer(2)};
  const std::array<mosa::Cell, 2> h_args{impl.heap.integer(3), impl.heap.integer(4)};
  mosa::Cell shared_term = impl.heap.structure(
      f_atom, std::array<mosa::Cell, 2>{impl.heap.structure(g_atom, g_args), impl.heap.structure(h_atom, h_args)});
  for (int depth = 0; depth < 4; ++depth) {
    shared_term = impl.heap.structure(f_atom, std::array<mosa::Cell, 2>{shared_term, shared_term});
  }
  const mosa::Cell filler = impl.heap.atom(impl.atoms.intern("x"));
  std::vector<mosa::Cell> body_args(arity, filler);
  body_args[0] = shared_term;
  body_args[arity / 2] = shared_term;
  body_args[arity - 1] = shared_term;
  const mosa::Cell body = impl.heap.structure(impl.atoms.intern("sh_body"), body_args);
  const std::array<mosa::Cell, 2> clause_args{impl.heap.atom(impl.atoms.intern("sh_head")), body};
  return impl.heap.structure(impl.atoms.intern(":-"), clause_args);
}

void verify_shared_term(const mosa::Impl& impl, mosa::Cell root, std::uint32_t f_atom, std::uint32_t g_atom,
                        std::uint32_t h_atom, const std::string& label) {
  mosa::Cell leaf_pair = root;
  for (int depth = 0; depth < 4; ++depth) {
    mosa_test::check(leaf_pair.tag() == mosa::Tag::Str && impl.heap.functor_atom(leaf_pair) == f_atom &&
                         impl.heap.functor_arity(leaf_pair) == 2 &&
                         mosa::compare_cells(impl, impl.heap.arg(leaf_pair, 0), impl.heap.arg(leaf_pair, 1)) == 0,
                     label + ": nested f/2 intact after GC");
    leaf_pair = impl.heap.arg(leaf_pair, 0);
  }
  const mosa::Cell left = impl.heap.arg(leaf_pair, 0);
  const mosa::Cell right = impl.heap.arg(leaf_pair, 1);
  mosa_test::check(left.tag() == mosa::Tag::Str && impl.heap.functor_atom(left) == g_atom &&
                       impl.heap.integer_value(impl.heap.arg(left, 0)) == 1 &&
                       impl.heap.integer_value(impl.heap.arg(left, 1)) == 2,
                   label + ": g(1, 2) intact after GC");
  mosa_test::check(right.tag() == mosa::Tag::Str && impl.heap.functor_atom(right) == h_atom &&
                       impl.heap.integer_value(impl.heap.arg(right, 0)) == 3 &&
                       impl.heap.integer_value(impl.heap.arg(right, 1)) == 4,
                   label + ": h(3, 4) intact after GC");
}

void check_shared_clause_arity(std::size_t arity) {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const auto f_atom = impl.atoms.intern("f");
  const auto g_atom = impl.atoms.intern("g");
  const auto h_atom = impl.atoms.intern("h");
  const mosa::Cell clause_cell = make_shared_clause(impl, arity, f_atom, g_atom, h_atom);
  mosa::Clause clause;
  const std::string label = "shared arity " + std::to_string(arity);
  mosa_test::check(mosa::compile_asserted(impl.heap, clause_cell, clause), label + ": compile_asserted ok");
  mosa_test::check(clause.shared != nullptr && !clause.shared->terms.empty(), label + ": shared table created");
  const std::vector<mosa::Cell> env = mosa::clause_env(impl, clause);
  const std::uint64_t at =
      mosa::embody_leaf(impl, *clause.body, mosa::kNoFrame, 0, env, impl.user_module, clause.shared.get());
  const mosa::Goal before_gc = mosa::read_goal(impl, at);
  mosa_test::check(before_gc.arg(impl, 0).raw() == before_gc.arg(impl, arity / 2).raw() &&
                       before_gc.arg(impl, arity / 2).raw() == before_gc.arg(impl, arity - 1).raw(),
                   label + ": shared args have identical Cell");

  impl.ip = at;
  mosa::collect_garbage(impl);
  const mosa::Goal after_gc = mosa::read_goal(impl, impl.ip);
  const mosa::Cell g0 = after_gc.arg(impl, 0);
  mosa_test::check(g0.raw() == after_gc.arg(impl, arity / 2).raw() &&
                       g0.raw() == after_gc.arg(impl, arity - 1).raw(),
                   label + ": sharing survives GC");
  verify_shared_term(impl, g0, f_atom, g_atom, h_atom, label);
}

mosa::IrTerm make_limit_goal(std::uint32_t pred, std::uint32_t box_atom, std::size_t arity,
                             bool fail_during_materialize) {
  mosa::IrTerm goal;
  goal.tag = mosa::IrTag::Fun;
  goal.atom = pred;
  goal.arity = static_cast<std::uint16_t>(arity);
  goal.args.reserve(arity);
  for (std::size_t i = 0; i < arity; ++i) {
    mosa::IrTerm arg;
    if (fail_during_materialize) {
      arg.tag = mosa::IrTag::Fun;
      arg.atom = box_atom;
      arg.arity = 3;
      for (int k = 0; k < 3; ++k) {
        mosa::IrTerm item;
        item.tag = mosa::IrTag::Int;
        item.integer = k;
        arg.args.push_back(std::move(item));
      }
    } else {
      arg.tag = mosa::IrTag::Int;
      arg.integer = static_cast<std::int64_t>(i);
    }
    goal.args.push_back(std::move(arg));
  }
  return goal;
}

void check_heap_limit_case(std::size_t arity, bool fail_during_materialize) {
  // drop_run 後の回復クエリ X is 1 + 1 が通る極小上限を使い、embody_leaf の途中と枠確保で確実に上限到達させる。
  constexpr std::size_t kSmallLimit = 512;
  auto machine = mosa::Machine::create(kSmallLimit);
  auto& impl = mosa::engine_impl(*machine);
  const mosa::IrTerm goal =
      make_limit_goal(impl.atoms.intern("lim_p"), impl.atoms.intern("box"), arity, fail_during_materialize);
  if (fail_during_materialize) {
    // 1 引数あたり 4 語なので、残り 24 語に詰めておけば引数 materialize 途中で確実に heap_limit に達する。
    (void)impl.heap.allocate_words(kSmallLimit - 24);
  } else {
    // 枠確保（kFrameHead + arity 語）だけが上限を超えるように手前まで埋める。
    const std::size_t pad = kSmallLimit - (mosa::kFrameHead + arity) + 1;
    (void)impl.heap.allocate_words(pad);
  }
  const std::vector<mosa::Cell> env;
  bool caught = false;
  // arity > 16 の一時 vector が例外巻き戻しで確実に解放されることを、ラベル文字列確保前の g_live で確かめる。
  const std::size_t live_before = g_live;
  try {
    (void)mosa::embody_leaf(impl, goal, mosa::kNoFrame, 0, env, impl.user_module);
  } catch (const mosa::ResourceLimit& error) {
    caught = std::string_view{error.what()} == "heap_limit";
  }
  const std::size_t live_after = g_live;
  const std::string label =
      "heap_limit arity " + std::to_string(arity) + (fail_during_materialize ? " materialize" : " frame");
  mosa_test::check(caught, label + ": threw ResourceLimit(heap_limit)");
  mosa_test::check(live_after == live_before, label + ": temporary allocations reclaimed on throw");
  mosa::drop_run(impl);
  const mosa::Stop after = machine->query("X is 1 + 1.");
  mosa_test::check(after.kind == mosa::StopKind::Success && after.bindings.size() == 1, label + ": recovery succeeds");
  const mosa::Cell val = impl.heap.deref(after.bindings[0].variable);
  mosa_test::check(val.tag() == mosa::Tag::Int && impl.heap.integer_value(val) == 2, label + ": X is 2");
}

void check_heap_limit_safety() {
  check_heap_limit_case(16, true);
  check_heap_limit_case(16, false);
  check_heap_limit_case(17, true);
  check_heap_limit_case(17, false);
}

}  // namespace

int main() {
  check_allocator_overloads();
  check_aligned_allocator_overloads();
  check_aligned_allocator_unsized_and_invalid();
  check_zero_alloc_up_to_16();
  check_zero_alloc_call_leaf();
  check_fallback_above_16_and_order();
  check_shared_clause_arity(16);
  check_shared_clause_arity(17);
  check_heap_limit_safety();
  return mosa_test::failures();
}
