// L-4: 7 引数 unify の bound.reserve 失敗時・trail 確保失敗時・6 引数 unify 確保失敗時に、
// 束縛・ヒープ水位・trail・bound をすべて呼び出し前へ戻す強い例外安全を検証する。
// 確保を失敗させるため、この試験の実行ファイルだけ大域の operator new と operator delete を置き換える。

#include "harness.hpp"
#include "mosa/heap.hpp"
#include "mosa/unify.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <vector>

namespace {

std::size_t g_fail_at = 0;
std::size_t g_news = 0;

}  // namespace

void* operator new(std::size_t size) {
  if (g_fail_at != 0 && ++g_news == g_fail_at) throw std::bad_alloc{};
  void* block = std::malloc(size == 0 ? 1 : size);
  if (block == nullptr) throw std::bad_alloc{};
  return block;
}

void operator delete(void* block) noexcept { std::free(block); }

void operator delete(void* block, std::size_t) noexcept { operator delete(block); }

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

}  // namespace

int main() {
  check_seven_arg_bound_reserve_rollback();
  check_seven_arg_trail_and_bound_rollback();
  check_six_arg_rollback();
  return mosa_test::failures();
}
