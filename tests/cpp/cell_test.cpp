#include "abort_probe.hpp"
#include "harness.hpp"
#include "mosa/atom.hpp"
#include "mosa/cell.hpp"
#include "mosa/heap.hpp"
#include "mosa/path_text.hpp"
#include "mosa/runtime.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

void check_functor_and_atoms() {
  mosa_test::check(static_cast<unsigned>(mosa::Tag::Ref) == 0 && static_cast<unsigned>(mosa::Tag::Atom) == 1 &&
                       static_cast<unsigned>(mosa::Tag::Int) == 2 && static_cast<unsigned>(mosa::Tag::Str) == 3 &&
                       static_cast<unsigned>(mosa::Tag::Lis) == 4 && static_cast<unsigned>(mosa::Tag::Float) == 5 &&
                       static_cast<unsigned>(mosa::Tag::Big) == 6 && static_cast<unsigned>(mosa::Tag::IntBox) == 7,
                   "tags 0 through 7");
  mosa_test::check(mosa::pack_functor(1, 2) == ((std::uint64_t{1} << 14) | (std::uint64_t{2} << 3)),
                   "functor word");
  mosa_test::check(mosa::functor_arity(mosa::pack_functor(3, 1024)) == 1024, "arity 1024");
  mosa_test::check((mosa::pack_functor(3, 1024) & 7U) == 0, "functor low bits clear");
  mosa::AtomTable atoms;
  mosa_test::check(atoms.intern("foo") == 1 && atoms.intern("foo") == 1, "intern stable");
  mosa_test::check(atoms.intern("foo") != 0 && !atoms.valid(0), "atom id 0 is unused");
  mosa_test::check(atoms.intern("") == 2 && atoms.intern("") != 0, "empty atom is not zero");
  mosa_test::check(atoms.ascii(atoms.intern("abc")), "ascii flag");
  const auto kanji = atoms.intern("親");
  mosa_test::check(!atoms.ascii(kanji), "non ascii");
  mosa_test::check(atoms.intern_char(U'\u6771') == atoms.intern("東"), "char atom");
  const auto composed = atoms.intern("\u304c");
  const auto decomposed = atoms.intern("\u304b\u3099");
  mosa_test::check(composed != decomposed, "no normalization");
  mosa_test::check(atoms.name(atoms.intern("foo")) == "foo", "name roundtrip");
}

bool second_ref_hits_cap(mosa::Heap& heap) {
  try {
    (void)heap.fresh_ref();
  } catch (const mosa::ResourceLimit& error) {
    return std::string_view{error.what()} == "heap_limit";
  }
  return false;
}

void check_heap_cap_and_ref() {
  mosa::AtomTable atoms;
  // REF は 1 語。上限 1 の次の REF が、メッセージを出して既存の語を残す。
  mosa::Heap heap(atoms, 1);
  const auto* base = heap.data();
  const auto first = heap.fresh_ref();
  mosa_test::check(base != nullptr && first.tag() == mosa::Tag::Ref &&
                       first.raw() == std::bit_cast<std::uint64_t>(base) && *base == first.raw() &&
                       heap.unbound(first),
                   "unbound ref holds its own address");
  mosa_test::check(second_ref_hits_cap(heap) && heap.unbound(first) && *base == first.raw(),
                   "cap throws and keeps the first ref");
  mosa::Heap two(atoms, 2);
  const auto left = two.fresh_ref();
  const auto right = two.fresh_ref();
  mosa_test::check(two.unbound(left) && two.unbound(right) && second_ref_hits_cap(two),
                   "cap 2 holds two refs");
}

void check_numbers_and_terms() {
  mosa::AtomTable atoms;
  mosa::Heap wide(atoms);
  mosa_test::check(wide.limit() == mosa::kDefaultHeapMax, "default cap");
  const auto* base = wide.data();
  const auto reserved = wide.capacity();
  const auto small = wide.integer((std::int64_t{1} << 60) - 1);
  const auto edge = wide.integer(std::int64_t{1} << 60);
  const auto neg = wide.integer(-(std::int64_t{1} << 60));
  const auto boxed_neg = wide.integer(-(std::int64_t{1} << 60) - 1);
  mosa_test::check(small.tag() == mosa::Tag::Int && edge.tag() == mosa::Tag::IntBox, "positive edge");
  mosa_test::check(neg.tag() == mosa::Tag::Int && boxed_neg.tag() == mosa::Tag::IntBox, "negative edge");
  mosa_test::check(wide.integer_value(edge) == (std::int64_t{1} << 60), "box value");
  mosa_test::check(wide.integer_value(small) == (std::int64_t{1} << 60) - 1, "small value");
  mosa_test::check(wide.integer_value(neg) == -(std::int64_t{1} << 60), "neg value");
  mosa_test::check(wide.integer_value(boxed_neg) == -(std::int64_t{1} << 60) - 1, "boxed neg value");
  const auto term =
      wide.structure(atoms.intern("f"), std::array<mosa::Cell, 2>{wide.atom(atoms.intern("a")), small});
  mosa_test::check(term.tag() == mosa::Tag::Str && wide.functor_arity(term) == 2 &&
                       wide.functor_atom(term) == atoms.intern("f"),
                   "structure");
  const auto empty = wide.atom(atoms.intern("[]"));
  const auto cons = wide.list(wide.atom(atoms.intern("a")), empty);
  mosa_test::check(empty.tag() == mosa::Tag::Atom && empty.tag() != mosa::Tag::Lis, "empty list is atom");
  mosa_test::check(cons.tag() == mosa::Tag::Lis && wide.list_tail(cons).raw() == empty.raw(), "lis cell");
  const auto flt = wide.floating(1.25);
  mosa_test::check(flt.tag() == mosa::Tag::Float && wide.float_value(flt) == 1.25, "boxed float");
  mosa_test::check(small.tag() != mosa::Tag::Big && edge.tag() != mosa::Tag::Big &&
                       term.tag() != mosa::Tag::Big && cons.tag() != mosa::Tag::Big &&
                       flt.tag() != mosa::Tag::Big && static_cast<unsigned>(mosa::Tag::Big) == 6,
                   "big cells are not created");
  mosa_test::check(wide.data() == base && wide.capacity() == reserved, "heap does not reallocate");
  const auto payload = wide.word(edge);
  mosa_test::check(payload != nullptr && wide.word(flt) != nullptr &&
                       (edge.raw() & 7U) == static_cast<unsigned>(mosa::Tag::IntBox),
                   "box payload is a separate word");
}

// 全体レビュー推奨4。関数語の項数欄は 11bit。2048 以上を黙って詰めるとアトム番号のビットへ
// 溢れて関数子まで壊れるので、上限超は ResourceLimit で止める（rt::put_struct も同じ）。
void check_structure_limit() {
  mosa::AtomTable atoms;
  mosa::Heap heap(atoms);
  const auto f = atoms.intern("f");
  const std::vector<mosa::Cell> args(2048, heap.atom(atoms.intern("a")));
  const auto maxed = heap.structure(f, std::span<const mosa::Cell>(args.data(), 2047));
  mosa_test::check(heap.functor_arity(maxed) == 2047 && heap.functor_atom(maxed) == f, "arity 2047 fits the field");
  bool threw = false;
  try {
    (void)heap.structure(f, args);
  } catch (const mosa::ResourceLimit&) {
    threw = true;
  }
  mosa_test::check(threw, "arity 2048 stops instead of overflowing into the atom");
  std::vector<std::uint64_t> slot(2049, 0);
  threw = false;
  try {
    (void)mosa::rt::put_struct(slot.data(), f, args);
  } catch (const mosa::ResourceLimit&) {
    threw = true;
  }
  mosa_test::check(threw, "put_struct arity 2048 stops");
  const auto made = mosa::rt::put_struct(slot.data(), f, std::span<const mosa::Cell>(args.data(), 2047));
  mosa_test::check(mosa::functor_arity(slot[0]) == 2047 && mosa::functor_atom_id(slot[0]) == f &&
                       made.tag() == mosa::Tag::Str,
                   "put_struct arity 2047 fits");
}

// M-9: 空セル Cell{} の deref/unbound 安全化と、Heap::structure による Atom / Lis 正規形強制。
void check_null_and_canonical_structure() {
  mosa::AtomTable atoms;
  mosa::Heap heap(atoms);
  const mosa::Cell empty{};
  mosa_test::check(heap.deref(empty).raw() == 0 && !heap.unbound(empty),
                   "default empty cell is safe in deref and unbound");
  const auto f = atoms.intern("f");
  const auto dot = atoms.intern(".");
  const auto a = heap.atom(atoms.intern("a"));
  const auto b = heap.atom(atoms.intern("b"));
  const auto c = heap.atom(atoms.intern("c"));
  const auto zero = heap.structure(f, {});
  mosa_test::check(zero.tag() == mosa::Tag::Atom && zero.raw() == heap.atom(f).raw(),
                   "0-arg structure returns canonical Atom");
  const auto pair = heap.structure(dot, std::array<mosa::Cell, 2>{a, b});
  mosa_test::check(pair.tag() == mosa::Tag::Lis && heap.list_head(pair).raw() == a.raw() &&
                       heap.list_tail(pair).raw() == b.raw(),
                   "dot/2 structure returns canonical Lis");
  const auto dot1 = heap.structure(dot, std::array<mosa::Cell, 1>{a});
  const auto dot3 = heap.structure(dot, std::array<mosa::Cell, 3>{a, b, c});
  mosa_test::check(dot1.tag() == mosa::Tag::Str && heap.functor_arity(dot1) == 1 &&
                       dot3.tag() == mosa::Tag::Str && heap.functor_arity(dot3) == 3,
                   "dot/1 and dot/3 stay Str");
}

int run_str_probe(std::string_view mode, mosa::Heap& heap, mosa::AtomTable& atoms) {
  const auto a = heap.atom(atoms.intern("a"));
  const auto b = heap.atom(atoms.intern("b"));
  const auto list = heap.list(a, b);
  const auto str = heap.structure(atoms.intern("p"), std::array<mosa::Cell, 2>{a, b});
  const mosa::Cell null_str{static_cast<std::uint64_t>(mosa::Tag::Str)};
  if (mode == "--abort-arity-atom") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.functor_arity(a) << '\n'; });
  }
  if (mode == "--abort-arity-list") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.functor_arity(list) << '\n'; });
  }
  if (mode == "--abort-arity-null") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.functor_arity(null_str) << '\n'; });
  }
  if (mode == "--abort-fatom-atom") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.functor_atom(a) << '\n'; });
  }
  if (mode == "--abort-fatom-list") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.functor_atom(list) << '\n'; });
  }
  if (mode == "--abort-arg-atom") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.arg(a, 0).raw() << '\n'; });
  }
  if (mode == "--abort-arg-oob") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.arg(str, 2).raw() << '\n'; });
  }
  if (mode == "--abort-arg-oob-far") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.arg(str, 3).raw() << '\n'; });
  }
  return -1;
}

int run_list_and_bind_probe(std::string_view mode, mosa::Heap& heap, mosa::AtomTable& atoms) {
  const auto a = heap.atom(atoms.intern("a"));
  const auto b = heap.atom(atoms.intern("b"));
  const auto str = heap.structure(atoms.intern("p"), std::array<mosa::Cell, 2>{a, b});
  const mosa::Cell null_lis{static_cast<std::uint64_t>(mosa::Tag::Lis)};
  if (mode == "--abort-head-atom") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.list_head(a).raw() << '\n'; });
  }
  if (mode == "--abort-head-str") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.list_head(str).raw() << '\n'; });
  }
  if (mode == "--abort-head-null") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.list_head(null_lis).raw() << '\n'; });
  }
  if (mode == "--abort-tail-atom") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.list_tail(a).raw() << '\n'; });
  }
  if (mode == "--abort-tail-str") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.list_tail(str).raw() << '\n'; });
  }
  if (mode == "--abort-bind-null") {
    return mosa_test::invoke_abort_target([&] { heap.bind(mosa::Cell{}, a); });
  }
  if (mode == "--abort-bind-atom") {
    return mosa_test::invoke_abort_target([&] { heap.bind(a, a); });
  }
  return 2;
}

int run_box_and_struct_probe(std::string_view mode, mosa::Heap& heap, mosa::AtomTable& atoms) {
  const auto a = heap.atom(atoms.intern("a"));
  const auto b = heap.atom(atoms.intern("b"));
  const mosa::Cell null_intbox{static_cast<std::uint64_t>(mosa::Tag::IntBox)};
  const mosa::Cell null_big{static_cast<std::uint64_t>(mosa::Tag::Big)};
  const mosa::Cell null_float{static_cast<std::uint64_t>(mosa::Tag::Float)};
  if (mode == "--abort-intbox-null") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.integer_value(null_intbox) << '\n'; });
  }
  if (mode == "--abort-big-mag-null") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.big_magnitude(null_big).size() << '\n'; });
  }
  if (mode == "--abort-big-neg-null") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.big_negative(null_big) << '\n'; });
  }
  if (mode == "--abort-float-null") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.float_value(null_float) << '\n'; });
  }
  if (mode == "--abort-struct-invalid-atom0") {
    return mosa_test::invoke_abort_target([&] { std::cerr << heap.structure(0, {}).raw() << '\n'; });
  }
  if (mode == "--abort-struct-invalid-atom-oob") {
    return mosa_test::invoke_abort_target(
        [&] { std::cerr << heap.structure(999999U, std::array<mosa::Cell, 1>{a}).raw() << '\n'; });
  }
  if (mode == "--abort-bind-already-bound") {
    const auto x = heap.fresh_ref();
    heap.bind(x, a);
    return mosa_test::invoke_abort_target([&] { heap.bind(x, b); });
  }
  return -1;
}

int run_bind_and_truncate_probe(std::string_view mode, mosa::Heap& heap) {
  const auto x = heap.fresh_ref();
  const auto y = heap.fresh_ref();
  if (mode == "--abort-bind-val-null") {
    return mosa_test::invoke_abort_target([&] { heap.bind(x, mosa::Cell{}); });
  }
  if (mode == "--abort-bind-self") {
    return mosa_test::invoke_abort_target([&] { heap.bind(x, x); });
  }
  if (mode == "--abort-bind-cycle") {
    heap.bind(x, y);
    return mosa_test::invoke_abort_target([&] { heap.bind(y, x); });
  }
  if (mode == "--abort-truncate-grow") {
    return mosa_test::invoke_abort_target([&] { heap.truncate(heap.size() + 1); });
  }
  if (mode == "--abort-gc-reset-grow") {
    return mosa_test::invoke_abort_target([&] { heap.reset_size_after_gc(heap.size() + 1); });
  }
  return -1;
}

int run_probe(std::string_view mode) {
  mosa::AtomTable atoms;
  mosa::Heap heap(atoms);
  const int first = run_str_probe(mode, heap, atoms);
  if (first >= 0) return first;
  const int second = run_box_and_struct_probe(mode, heap, atoms);
  if (second >= 0) return second;
  const int third = run_bind_and_truncate_probe(mode, heap);
  if (third >= 0) return third;
  return run_list_and_bind_probe(mode, heap, atoms);
}

void check_heap_guard_aborts(const std::filesystem::path& dir) {
  constexpr std::array<std::string_view, 27> kModes{{
      "--abort-arity-atom",
      "--abort-arity-list",
      "--abort-arity-null",
      "--abort-fatom-atom",
      "--abort-fatom-list",
      "--abort-arg-atom",
      "--abort-arg-oob",
      "--abort-arg-oob-far",
      "--abort-intbox-null",
      "--abort-big-mag-null",
      "--abort-big-neg-null",
      "--abort-float-null",
      "--abort-struct-invalid-atom0",
      "--abort-struct-invalid-atom-oob",
      "--abort-bind-already-bound",
      "--abort-bind-val-null",
      "--abort-bind-self",
      "--abort-bind-cycle",
      "--abort-truncate-grow",
      "--abort-gc-reset-grow",
      "--abort-head-atom",
      "--abort-head-str",
      "--abort-head-null",
      "--abort-tail-atom",
      "--abort-tail-str",
      "--abort-bind-null",
      "--abort-bind-atom",
  }};
  mosa_test::check_abort_modes("cell", dir, kModes);
}

int main(int argc, char** argv) {
  if (argc == 2) return run_probe(argv[1]);
  const std::filesystem::path dir = mosa::path_from_utf8(MOSA_SOURCE_DIR) / "tests" / "tmp" / "cell_abort";
  check_functor_and_atoms();
  check_heap_cap_and_ref();
  check_numbers_and_terms();
  check_structure_limit();
  check_null_and_canonical_structure();
  check_heap_guard_aborts(dir);
  return mosa_test::failures();
}
