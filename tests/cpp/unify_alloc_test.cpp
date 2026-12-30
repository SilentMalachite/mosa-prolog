// L-4: 7 引数 unify の bound.reserve 失敗時・trail 確保失敗時・6 引数 unify 確保失敗時に、
// 束縛・ヒープ水位・trail・bound をすべて呼び出し前へ戻す強い例外安全を検証する。
// 確保を失敗させるため、この試験の実行ファイルだけ大域の operator new と operator delete を置き換える。

#include "harness.hpp"
#include "mosa/heap.hpp"
#include "mosa/unify.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>
#include <type_traits>
#include <vector>

namespace {

std::size_t g_fail_at = 0;
std::size_t g_news = 0;
std::size_t g_live = 0;

void* alloc_counted(std::size_t size) noexcept {
  if (g_fail_at != 0 && ++g_news == g_fail_at) return nullptr;
  void* block = std::malloc(size == 0 ? 1 : size);
  if (block != nullptr) ++g_live;
  return block;
}

void free_counted(void* block) noexcept {
  if (block == nullptr) return;
  --g_live;
  std::free(block);
}

// 3 OS（MSVC 含む）で std::aligned_alloc に依存せず std::align_val_t 確保を計数・失敗注入するため、
// 返却ポインタの手前への負オフセット参照（GCC -Warray-bounds）を避け、元ポインタとの対応を単方向リストで管理する。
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
  if (g_fail_at != 0 && ++g_news == g_fail_at) return nullptr;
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

struct Fixture {
  mosa::AtomTable atoms;
  mosa::Heap heap{atoms};
  std::array<mosa::Cell, 4> vars{};
  mosa::Cell left{};
  mosa::Cell right{};
  mosa::Cell sentinel_atom{};
  std::uint64_t trail_sentinel = 0;
  std::size_t heap_mark = 0;

  Fixture() {
    const std::uint32_t f = atoms.intern("f");
    sentinel_atom = heap.atom(atoms.intern("sentinel"));
    const std::array<mosa::Cell, 4> vals{
        heap.atom(atoms.intern("a")),
        heap.atom(atoms.intern("b")),
        heap.atom(atoms.intern("c")),
        heap.atom(atoms.intern("d")),
    };
    for (mosa::Cell& var : vars) var = heap.fresh_ref();
    left = heap.structure(f, vars);
    right = heap.structure(f, vals);
    // vars を boundary より前に置き、keep と undo の両方へ 4 件すべて積まれるようにする。
    heap_mark = heap.size();
  }

  [[nodiscard]] bool all_unbound() const {
    for (const mosa::Cell var : vars) {
      if (!heap.unbound(var)) return false;
    }
    return true;
  }

  [[nodiscard]] bool all_bound() const {
    for (const mosa::Cell var : vars) {
      if (heap.unbound(var)) return false;
    }
    return true;
  }
};

void fill_to_capacity(std::vector<mosa::Cell>& vec, mosa::Cell value) {
  vec.push_back(value);
  vec.shrink_to_fit();
  while (vec.size() < vec.capacity()) vec.push_back(value);
}

void fill_trail_to_capacity(std::vector<std::uint64_t*>& vec, std::uint64_t* value) {
  vec.push_back(value);
  vec.shrink_to_fit();
  while (vec.size() < vec.capacity()) vec.push_back(value);
}

void check_seven_arg_bound_reserve_rollback() {
  Fixture fix;
  mosa::Trail trail;
  trail.slots.reserve(64);
  trail.slots.push_back(&fix.trail_sentinel);
  trail.mark = fix.heap.data() + fix.heap_mark;
  const std::size_t trail_mark = trail.slots.size();
  std::vector<mosa::Cell> bound;
  fill_to_capacity(bound, fix.sentinel_atom);
  const std::size_t bound_mark = bound.size();
  std::size_t failures = 0;
  bool succeeded = false;
  for (std::size_t fail_at = 1; fail_at <= 64; ++fail_at) {
    g_news = 0;
    g_fail_at = fail_at;
    bool threw = false;
    bool ok = false;
    try {
      ok = mosa::unify(fix.heap, trail, trail_mark, fix.heap_mark, fix.left, fix.right, bound);
    } catch (const std::bad_alloc&) {
      threw = true;
    }
    g_fail_at = 0;
    if (!threw) {
      mosa_test::check(ok && fix.all_bound() && bound.size() == bound_mark + 4 &&
                           trail.slots.size() == trail_mark + 4,
                       "7-arg bound reserve: final success binds all 4 vars");
      succeeded = true;
      break;
    }
    ++failures;
    const bool trail_kept = trail.slots.size() == trail_mark && trail.slots[0] == &fix.trail_sentinel;
    const bool bound_kept = bound.size() == bound_mark && bound[0].raw() == fix.sentinel_atom.raw();
    mosa_test::check(fix.all_unbound() && fix.heap.size() == fix.heap_mark && trail_kept && bound_kept,
                     "7-arg bound reserve: failure rolls back bindings, heap, trail, and bound");
  }
  mosa_test::check(failures > 0 && succeeded, "7-arg bound reserve: exercised failures and succeeded");
}

void check_seven_arg_trail_and_bound_rollback() {
  Fixture fix;
  mosa::Trail trail;
  fill_trail_to_capacity(trail.slots, &fix.trail_sentinel);
  trail.mark = fix.heap.data() + fix.heap_mark;
  const std::size_t trail_mark = trail.slots.size();
  std::vector<mosa::Cell> bound;
  fill_to_capacity(bound, fix.sentinel_atom);
  const std::size_t bound_mark = bound.size();
  std::size_t failures = 0;
  bool succeeded = false;
  for (std::size_t fail_at = 1; fail_at <= 64; ++fail_at) {
    g_news = 0;
    g_fail_at = fail_at;
    bool threw = false;
    bool ok = false;
    try {
      ok = mosa::unify(fix.heap, trail, trail_mark, fix.heap_mark, fix.left, fix.right, bound);
    } catch (const std::bad_alloc&) {
      threw = true;
    }
    g_fail_at = 0;
    if (!threw) {
      mosa_test::check(ok && fix.all_bound() && bound.size() == bound_mark + 4 &&
                           trail.slots.size() == trail_mark + 4,
                       "7-arg trail and bound: final success");
      succeeded = true;
      break;
    }
    ++failures;
    const bool trail_kept = trail.slots.size() == trail_mark && trail.slots[0] == &fix.trail_sentinel;
    const bool bound_kept = bound.size() == bound_mark && bound[0].raw() == fix.sentinel_atom.raw();
    mosa_test::check(fix.all_unbound() && fix.heap.size() == fix.heap_mark && trail_kept && bound_kept,
                     "7-arg trail and bound: failure rolls back all state");
  }
  mosa_test::check(failures > 0 && succeeded, "7-arg trail and bound: exercised failures and succeeded");
}

void check_six_arg_rollback() {
  Fixture fix;
  mosa::Trail trail;
  fill_trail_to_capacity(trail.slots, &fix.trail_sentinel);
  trail.mark = fix.heap.data() + fix.heap_mark;
  const std::size_t trail_mark = trail.slots.size();
  std::size_t failures = 0;
  bool succeeded = false;
  for (std::size_t fail_at = 1; fail_at <= 64; ++fail_at) {
    g_news = 0;
    g_fail_at = fail_at;
    bool threw = false;
    bool ok = false;
    try {
      ok = mosa::unify(fix.heap, trail, trail_mark, fix.heap_mark, fix.left, fix.right);
    } catch (const std::bad_alloc&) {
      threw = true;
    }
    g_fail_at = 0;
    if (!threw) {
      mosa_test::check(ok && fix.all_bound() && trail.slots.size() == trail_mark + 4,
                       "6-arg trail: final success");
      succeeded = true;
      break;
    }
    ++failures;
    const bool trail_kept = trail.slots.size() == trail_mark && trail.slots[0] == &fix.trail_sentinel;
    mosa_test::check(fix.all_unbound() && fix.heap.size() == fix.heap_mark && trail_kept,
                     "6-arg trail: failure rolls back bindings, heap, and trail");
  }
  mosa_test::check(failures > 0 && succeeded, "6-arg trail: exercised failures and succeeded");
}

void check_allocator_overloads() {
  const std::size_t live0 = g_live;
  void* const p = ::operator new(16, std::nothrow);
  mosa_test::check(p != nullptr && g_live == live0 + 1, "nothrow scalar new succeeds");
  ::operator delete(p, std::nothrow);
  mosa_test::check(g_live == live0, "nothrow scalar delete balanced");
  void* const q = ::operator new[](32);
  mosa_test::check(q != nullptr && g_live == live0 + 1, "array new succeeds");
  ::operator delete[](q, 32);
  mosa_test::check(g_live == live0, "sized array delete balanced");
  void* const r = ::operator new(24, std::align_val_t{64});
  mosa_test::check(r != nullptr && g_live == live0 + 1 && (std::bit_cast<std::uintptr_t>(r) & 63U) == 0,
                   "aligned new returns 64-byte aligned block");
  ::operator delete(r, 24, std::align_val_t{64});
  mosa_test::check(g_live == live0, "sized aligned delete balanced");
  void* const s = ::operator new[](48, std::align_val_t{64}, std::nothrow);
  mosa_test::check(s != nullptr && g_live == live0 + 1 && (std::bit_cast<std::uintptr_t>(s) & 63U) == 0,
                   "aligned nothrow array new succeeds");
  ::operator delete[](s, std::align_val_t{64}, std::nothrow);
  mosa_test::check(g_live == live0, "aligned nothrow array delete balanced");
  void* const a1 = ::operator new(24, std::align_val_t{64});
  void* const a2 = ::operator new(40, std::align_val_t{128});
  mosa_test::check(a1 != nullptr && a2 != nullptr && g_live == live0 + 2 &&
                       (std::bit_cast<std::uintptr_t>(a1) & 63U) == 0 &&
                       (std::bit_cast<std::uintptr_t>(a2) & 127U) == 0,
                   "concurrent aligned allocations succeed and stay aligned");
  ::operator delete(a1, 24, std::align_val_t{64});
  ::operator delete(a2, 40, std::align_val_t{128});
  mosa_test::check(g_live == live0, "non-LIFO aligned deletes balanced");
  g_news = 0;
  g_fail_at = 1;
  void* const fail_nothrow = ::operator new(16, std::nothrow);
  g_news = 0;
  void* const fail_aligned = ::operator new(16, std::align_val_t{64}, std::nothrow);
  g_fail_at = 0;
  mosa_test::check(fail_nothrow == nullptr && fail_aligned == nullptr && g_live == live0,
                   "injected failure returns nullptr for nothrow and aligned new");
}

void check_seven_arg_shrink_mark_preserves_trail() {
  Fixture fix;
  std::uint64_t trail_sentinel2 = 0;
  mosa::Trail trail;
  trail.slots.push_back(&fix.trail_sentinel);
  trail.slots.push_back(&trail_sentinel2);
  trail.slots.shrink_to_fit();
  while (trail.slots.size() < trail.slots.capacity()) trail.slots.push_back(&fix.trail_sentinel);
  trail.slots.back() = &trail_sentinel2;
  trail.mark = fix.heap.data() + fix.heap_mark;
  const std::size_t initial_size = trail.slots.size();
  const std::size_t trail_mark = initial_size - 1;
  std::vector<mosa::Cell> bound;
  fill_to_capacity(bound, fix.sentinel_atom);
  const std::size_t bound_mark = bound.size();
  std::size_t failures = 0;
  bool succeeded = false;
  for (std::size_t fail_at = 1; fail_at <= 64; ++fail_at) {
    g_news = 0;
    g_fail_at = fail_at;
    bool threw = false;
    bool ok = false;
    try {
      ok = mosa::unify(fix.heap, trail, trail_mark, fix.heap_mark, fix.left, fix.right, bound);
    } catch (const std::bad_alloc&) {
      threw = true;
    }
    g_fail_at = 0;
    if (!threw) {
      mosa_test::check(ok && fix.all_bound() && trail.slots.size() == trail_mark + 4 &&
                           trail.slots.front() == &fix.trail_sentinel && bound.size() == bound_mark + 4,
                       "shrink mark: final success resizes from trail_mark and appends 4 entries");
      succeeded = true;
      break;
    }
    ++failures;
    const bool trail_preserved = trail.slots.size() == initial_size && trail.slots.front() == &fix.trail_sentinel &&
                                 trail.slots.back() == &trail_sentinel2;
    const bool bound_kept = bound.size() == bound_mark && bound[0].raw() == fix.sentinel_atom.raw();
    mosa_test::check(fix.all_unbound() && fix.heap.size() == fix.heap_mark && trail_preserved && bound_kept,
                     "shrink mark: exception keeps existing trail entries beyond trail_mark");
  }
  mosa_test::check(failures > 0 && succeeded, "shrink mark: exercised failures and succeeded");
}

// 1 要素ずつの連続 unify で trail.slots と bound が幾何級数的に拡張され、
// 毎回再確保する O(N^2) に退化しないことを検証する。
void check_trail_and_bound_geometric_growth() {
  constexpr std::size_t kSteps = 4096;
  mosa::AtomTable atoms;
  mosa::Heap heap{atoms};
  const mosa::Cell val = heap.atom(atoms.intern("ok"));
  std::vector<mosa::Cell> vars;
  vars.reserve(kSteps);
  for (std::size_t i = 0; i < kSteps; ++i) vars.push_back(heap.fresh_ref());
  const std::size_t heap_mark = heap.size();
  mosa::Trail trail;
  trail.mark = heap.data() + heap_mark;
  std::vector<mosa::Cell> bound;
  std::size_t last_trail_cap = trail.slots.capacity();
  std::size_t last_bound_cap = bound.capacity();
  std::size_t trail_grows = 0;
  std::size_t bound_grows = 0;
  bool all_ok = true;
  for (std::size_t i = 0; i < kSteps; ++i) {
    if (!mosa::unify(heap, trail, trail.slots.size(), heap_mark, vars[i], val, bound)) all_ok = false;
    if (trail.slots.capacity() != last_trail_cap) {
      ++trail_grows;
      last_trail_cap = trail.slots.capacity();
    }
    if (bound.capacity() != last_bound_cap) {
      ++bound_grows;
      last_bound_cap = bound.capacity();
    }
  }
  mosa_test::check(all_ok && trail.slots.size() == kSteps && bound.size() == kSteps,
                   "geometric growth: all 4096 bindings recorded");
  // cap=0→8 から 2 倍成長なら 4096 到達までの拡張回数は 10 回前後（余裕を見て 32 回以下を要求）。
  mosa_test::check(trail_grows <= 32 && bound_grows <= 32,
                   "geometric growth: capacity grows O(log N), got trail=" + std::to_string(trail_grows) +
                       " bound=" + std::to_string(bound_grows));
}

}  // namespace

int main() {
  check_allocator_overloads();
  check_seven_arg_bound_reserve_rollback();
  check_seven_arg_trail_and_bound_rollback();
  check_seven_arg_shrink_mark_preserves_trail();
  check_six_arg_rollback();
  check_trail_and_bound_geometric_growth();
  return mosa_test::failures();
}
