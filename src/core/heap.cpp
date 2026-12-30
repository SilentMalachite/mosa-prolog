#include "mosa/heap.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace mosa {
namespace {

constexpr std::int64_t k_min_immediate = -(std::int64_t{1} << 60);
constexpr std::int64_t k_max_immediate = std::int64_t{1} << 60;

std::uint64_t tagged(std::uint64_t payload, Tag tag) {
  return payload | static_cast<std::uint64_t>(tag);
}

// 伸ばす単位は 1 MiB（語で 2^17）。小刻みに mprotect/VirtualAlloc を呼ばないための粒度。
constexpr std::size_t k_commit_step = std::size_t{1} << 17;

AddressRange reserve_or_throw(std::size_t limit) {
  // 語数からバイト数への掛け算があふれる上限は、予約できないものとして同じ止め方にする。
  if (limit > std::numeric_limits<std::size_t>::max() / sizeof(std::uint64_t)) throw HeapReserveFailed();
  auto range = AddressRange::reserve(limit * sizeof(std::uint64_t));
  if (!range) throw HeapReserveFailed();
  return std::move(*range);
}

}  // namespace

Heap::Heap(AtomTable& atoms, std::size_t limit)
    : atoms_(atoms), limit_(limit), range_(reserve_or_throw(limit)) {
  grow(std::min(kInitialHeapCommit, limit));
}

void Heap::grow(std::size_t need) {
  const std::size_t rounded = (need + k_commit_step - 1) / k_commit_step * k_commit_step;
  const std::size_t target = std::min(rounded, limit_);
  if (target < need || !range_.commit(target * sizeof(std::uint64_t))) throw ResourceLimit("heap_limit");
  committed_words_ = target;
  reset_ceiling();
}

// 外に持つ語も上限に数える（ADR 0010 の改訂 2）。持った分だけ伸ばせる語が減る。
// 呼ぶのは allocate が天井を越えたときだけで、天井は reset_ceiling が commit した語と残りの小さい方に保つ。だから
// 残りの確かめを通れば、いつも commit を伸ばす。伸ばさずに天井だけ決め直す枝は通らなかった（レビュー N-02）。
void Heap::grow_for(std::size_t count) {
  const std::size_t room = held_ < limit_ ? limit_ - held_ : 0;
  if (count > room || used_ > room - count) throw ResourceLimit("heap_limit");
  assert(used_ + count > committed_words_);
  grow(used_ + count);
}

void Heap::reset_ceiling() {
  const std::size_t room = held_ < limit_ ? limit_ - held_ : 0;
  ceiling_ = std::max(used_, std::min(committed_words_, room));
}

void Heap::hold(std::size_t words) {
  held_ += words;
  reset_ceiling();
}

// 返すのは足した収集だけで、足した分を超えない。超えれば別の収集の分まで消えるので、黙って 0 にしない。
// 前は 0 で切り詰め、注釈と食い違っていた（レビュー M-04）。切り詰めなければ、対が崩れたときに held が上限を
// 超えて次の確保が heap_limit で止まり、collect_limit_test の held() == 0 も落ちる。drop_state も切り詰めない。
void Heap::release(std::size_t words) {
  assert(words <= held_);
  held_ -= words;
  reset_ceiling();
}

// どちらも used_ を縮める方向（size <= used_ <= committed_words_ <= limit_）だけを受ける。
void Heap::truncate(std::size_t size) {
  if (size > used_) [[unlikely]] std::abort();
  used_ = size;
  reset_ceiling();
}

void Heap::reset_size_after_gc(std::size_t used) {
  if (used > used_) [[unlikely]] std::abort();
  used_ = used;
  reset_ceiling();
}

std::uint64_t Heap::word_at(std::size_t index) const {
  assert(index < used_);
  return range_.words()[index];
}

void Heap::set_word(std::size_t index, std::uint64_t value) {
  assert(index < used_);
  range_.words()[index] = value;
}

const std::uint64_t* Heap::pointer(Cell cell) const {
  const auto address = cell.raw() & ~std::uint64_t{7};
  return std::bit_cast<const std::uint64_t*>(address);
}

const std::uint64_t* Heap::word(Cell cell) const { return pointer(cell); }

Cell Heap::fresh_ref() {
  auto* slot = allocate(1);
  const auto address = std::bit_cast<std::uint64_t>(slot);
  *slot = address;
  return Cell{address};
}

bool Heap::unbound(Cell cell) const {
  // 既定の空セル Cell{}（raw() == 0）の NULL 逆参照を避ける（M-9）。
  return cell.raw() != 0 && cell.tag() == Tag::Ref && *pointer(cell) == cell.raw();
}

Cell Heap::deref(Cell cell) const {
  while (cell.raw() != 0 && cell.tag() == Tag::Ref) {
    const Cell next{*pointer(cell)};
    if (next.raw() == cell.raw()) return cell;
    cell = next;
  }
  return cell;
}

void Heap::bind(Cell variable, Cell value) {
  // 未束縛の Ref 以外への束縛、空セル Cell{} の混入、および deref を無限ループさせる Ref 閉路は std::abort() で止める。
  if (!unbound(variable) || value.raw() == 0) [[unlikely]] std::abort();
  if (value.tag() == Tag::Ref && deref(value).raw() == variable.raw()) [[unlikely]] std::abort();
  // 未束縛のスロットはヒープの語そのもの。const の番地計算から書き戻す。
  auto* slot = const_cast<std::uint64_t*>(pointer(variable));
  *slot = value.raw();
}

Cell Heap::atom(std::uint32_t id) const {
  return Cell{tagged(static_cast<std::uint64_t>(id) << 3, Tag::Atom)};
}

Cell Heap::integer(std::int64_t value) {
  // 61bit 符号付きに収まる値だけ即値。2^60 はその範囲の外なので箱にする。
  if (value >= k_min_immediate && value < k_max_immediate) {
    return Cell{tagged(static_cast<std::uint64_t>(value) << 3, Tag::Int)};
  }
  auto* slot = allocate(1);
  *slot = std::bit_cast<std::uint64_t>(value);
  return Cell{tagged(std::bit_cast<std::uint64_t>(slot), Tag::IntBox)};
}

std::int64_t Heap::integer_value(Cell cell) const {
  if (cell.tag() == Tag::Int) {
    const auto cleared = static_cast<std::int64_t>(cell.raw() & ~std::uint64_t{7});
    return cleared >> 3;
  }
  // Big の頭の語を値として読むと、黙って別の整数になる。CI は Release だけを作るので assert では止まらない。
  // 取りこぼした道は、ここで落ちて見つかるようにする（ADR 0025）。即値の道には足さない。
  // IntBox 以外（Atom や Float など）も同じく止める。前はそのまま語を読んでいた（全体レビュー推奨4）。
  if (cell.tag() != Tag::IntBox || pointer(cell) == nullptr) [[unlikely]] std::abort();
  return std::bit_cast<std::int64_t>(*pointer(cell));
}

Cell Heap::big(const BigInt& value) {
  if (const std::optional<std::int64_t> small = value.to_int64()) return integer(*small);
  const std::vector<std::uint64_t> words = value.words();
  auto* slot = allocate(words.size() + 1);
  slot[0] = big_header(words.size(), value.negative());
  std::copy(words.begin(), words.end(), slot + 1);
  return Cell{tagged(std::bit_cast<std::uint64_t>(slot), Tag::Big)};
}

BigInt Heap::big_value(Cell cell) const {
  if (cell.tag() != Tag::Big) return BigInt(integer_value(cell));
  return BigInt::from_words(big_magnitude(cell), big_negative(cell));
}

// Big でないセルの頭の語を読むと、黙って別の値になる。integer_value と同じく Release でも止める（ADR 0025）。
std::span<const std::uint64_t> Heap::big_magnitude(Cell cell) const {
  if (cell.tag() != Tag::Big || pointer(cell) == nullptr) [[unlikely]] std::abort();
  const std::uint64_t* head = pointer(cell);
  return {head + 1, static_cast<std::size_t>(big_header_words(*head))};
}

bool Heap::big_negative(Cell cell) const {
  if (cell.tag() != Tag::Big || pointer(cell) == nullptr) [[unlikely]] std::abort();
  return big_header_negative(*pointer(cell));
}

Cell Heap::floating(double value) {
  auto* slot = allocate(1);
  *slot = std::bit_cast<std::uint64_t>(value);
  return Cell{tagged(std::bit_cast<std::uint64_t>(slot), Tag::Float)};
}

// integer_value と同じく、タグが違うセルは黙って読まずに止める（全体レビュー推奨4）。
double Heap::float_value(Cell cell) const {
  if (cell.tag() != Tag::Float || pointer(cell) == nullptr) [[unlikely]] std::abort();
  return std::bit_cast<double>(*pointer(cell));
}

Cell Heap::structure(std::uint32_t functor, std::span<const Cell> args) {
  if (!atoms_.valid(functor)) [[unlikely]] std::abort();
  // 正規形を守る（ADR 0001）。0 引数は Atom、'.'/2 は Lis にし、非正規形の Str をヒープに置かない（M-9）。
  if (args.empty()) return atom(functor);
  if (args.size() == 2 && atoms_.name(functor) == ".") return list(args[0], args[1]);
  // 項数欄を超えたら、slot_number と同じくヒープ上限の止め方にする（全体レビュー推奨4）。
  if (args.size() > kMaxFunctorArity) throw ResourceLimit("heap_limit");
  auto* slot = allocate(1 + args.size());
  slot[0] = pack_functor(functor, static_cast<std::uint16_t>(args.size()));
  for (std::size_t index = 0; index < args.size(); ++index) slot[index + 1] = args[index].raw();
  return Cell{tagged(std::bit_cast<std::uint64_t>(slot), Tag::Str)};
}

std::uint16_t Heap::functor_arity(Cell cell) const {
  if (cell.tag() != Tag::Str || pointer(cell) == nullptr) [[unlikely]] std::abort();
  return mosa::functor_arity(*pointer(cell));
}

std::uint32_t Heap::functor_atom(Cell cell) const {
  if (cell.tag() != Tag::Str || pointer(cell) == nullptr) [[unlikely]] std::abort();
  return functor_atom_id(*pointer(cell));
}

Cell Heap::arg(Cell cell, std::size_t index) const {
  if (cell.tag() != Tag::Str || pointer(cell) == nullptr) [[unlikely]] std::abort();
  const std::uint64_t* head = pointer(cell);
  if (index >= mosa::functor_arity(*head)) [[unlikely]] std::abort();
  return Cell{head[index + 1]};
}

Cell Heap::list(Cell head, Cell tail) {
  auto* slot = allocate(2);
  slot[0] = head.raw();
  slot[1] = tail.raw();
  return Cell{tagged(std::bit_cast<std::uint64_t>(slot), Tag::Lis)};
}

Cell Heap::list_head(Cell cell) const {
  if (cell.tag() != Tag::Lis || pointer(cell) == nullptr) [[unlikely]] std::abort();
  return Cell{*pointer(cell)};
}

Cell Heap::list_tail(Cell cell) const {
  if (cell.tag() != Tag::Lis || pointer(cell) == nullptr) [[unlikely]] std::abort();
  return Cell{pointer(cell)[1]};
}

}
