// ADR 0009。生成関数の選択点（Pick::Native）と継続枠（Ctrl::Native）。
// どちらも生成関数を同じ枠と別の状態で呼び直すだけで、C++ の呼び出しはトランポリンの 1 歩を越えて積まない。

#include "internal.hpp"

#include <bit>
#include <cassert>
#include <cstdint>
#include <span>
#include <utility>

namespace mosa {

// 枠の語 4 に関数の番地を語として置く。番地が 1 語に収まらない環境では枠の形が成り立たない。
static_assert(sizeof(rt::NativeProc) == sizeof(std::uint64_t));
// Ctrl::Native 語 1 のビット配分（0..31: state、32..52: vars.size、53..62: unit slot、63: kNativeBit）が重ならないこと。
static_assert(rt::kNativeUnitShift + 10 == 63);
static_assert(((rt::kNativeCountMask << 32) & (std::uint64_t{rt::kNativeUnitUnknown} << rt::kNativeUnitShift)) == 0);
static_assert((rt::kNativeBit & (std::uint64_t{rt::kNativeUnitUnknown} << rt::kNativeUnitShift)) == 0);

rt::Regs make_native_regs(Impl& machine, const rt::UnitState* unit, std::size_t cut) {
  return rt::Regs{machine.heap.data(), unit == nullptr ? nullptr : unit->atoms.data(), unit, cut,
                  machine.native_args.data(), &machine.native_cont, &machine.native_module};
}

const rt::UnitState* frame_native_unit(const Impl& machine, std::uint64_t frame) {
  assert(frame != rt::kRegFrame && frame != kNoFrame && machine.heap.word_at(frame) == 0 &&
         (machine.heap.word_at(frame + 1) & rt::kNativeBit) != 0);
  const std::uint64_t* base = machine.heap.data() + frame;
  const std::uint64_t info = base[1];
  const auto packed = static_cast<std::uint32_t>((info >> rt::kNativeUnitShift) & rt::kNativeUnitUnknown);
  if (packed < rt::kNativeUnitUnknown) {
    return packed < machine.native_unit_ptrs.size() ? machine.native_unit_ptrs[packed] : nullptr;
  }
  const auto count = static_cast<std::size_t>((info >> 32) & rt::kNativeCountMask);
  const std::uint64_t ext_slot = base[rt::kNativeVars + count];
  return ext_slot < machine.native_unit_ptrs.size()
             ? machine.native_unit_ptrs[static_cast<std::size_t>(ext_slot)]
             : nullptr;
}

void resume_native(Impl& machine) {
  const std::uint64_t* base = machine.heap.data() + machine.ip;
  const auto word = base[1];
  const auto proc = std::bit_cast<rt::NativeProc>(base[4]);
  const rt::UnitState* unit = frame_native_unit(machine, machine.ip);
  // 再開の状態ではカット境界を枠の語 2 から読むので、native_cut は設定しない。
  machine.native_pred = PredKey{};
  rt::Regs& regs = prepare_native_regs(machine, unit, machine.native_cut);
  proc(machine, regs, machine.ip, static_cast<std::uint32_t>(word));
}

namespace {

std::uint32_t pop_native_span(Entry& top, bool& last) {
  // 2 本の静的 span は節の昇順なので、先頭が小さい側から 1 つ取り出して進める。
  const bool from_states =
      top.native_other.empty() || (!top.native_states.empty() && top.native_states.front() <= top.native_other.front());
  std::span<const std::uint32_t>& source = from_states ? top.native_states : top.native_other;
  const std::uint32_t state = source.front();
  source = source.subspan(1);
  last = top.native_states.empty() && top.native_other.empty();
  return state;
}

// 選択点作成時点で解決済みの定義先 PredKey を刻印し、aux == nullptr のまま欄名で構築する（ADR 0031, 0032）。
Entry make_native_choice(const Impl& machine, const rt::Regs& regs, std::uint64_t frame, rt::NativeProc proc,
                         std::span<const std::uint32_t> states, std::span<const std::uint32_t> other) noexcept {
  Entry entry;
  entry.pick = Pick::Native;
  entry.pred_arity = machine.native_pred.arity;
  entry.pred_module = machine.native_pred.module;
  entry.pred_name = machine.native_pred.name;
  entry.heap_mark = machine.heap.size();
  entry.trail_mark = machine.trail.slots.size();
  entry.redo_goal = frame;
  entry.cut = regs.cut;
  entry.native = proc;
  entry.native_unit = regs.unit;
  entry.native_states = states;
  entry.native_other = other;
  return entry;
}

}  // namespace

bool redo_native(Impl& machine) {
  Entry& top = machine.stack.back();
  std::uint32_t state = 0;
  bool last = false;
  if (top.aux == nullptr) {
    // 通常の節選択点（push_alternative）は soft_id も candidates も持たないため直進する（ADR 0032）。
    if (top.native_states.empty() && top.native_other.empty()) {
      machine.stack.pop_back();
      return false;
    }
    apply_catches(machine, top);
    state = pop_native_span(top, last);
  } else {
    // *-> の条件が一度成功した else は飛ばす（redo_else と同じ）。
    if (!native_has_more(top)) {
      machine.stack.pop_back();
      return false;
    }
    apply_catches(machine, top);
    if (!top.native_states.empty() || !top.native_other.empty()) {
      state = pop_native_span(top, last);
    } else {
      state = static_cast<std::uint32_t>(top.aux->candidates[top.next]);
      top.next += 1;
      last = top.next >= top.aux->candidates.size();
    }
  }
  const auto proc = top.native;
  const rt::UnitState* unit = top.native_unit;
  const PredKey pred{top.pred_module, top.pred_name, top.pred_arity};
  const auto frame = top.redo_goal;
  const auto cut = top.cut;
  // 最後の候補なら選択点を外してから入る。残すと、その節のカットより下に空の選択点が残る。
  if (last) machine.stack.pop_back();
  // クエリ途中でデバッガ（DebugConsole 接続時）が有効化された場合でも、選択点作成時の翻訳単位が未変更のまま
  // アタッチされている節先頭の有効ゴール枠（push_alternative）なら IR 実行へ切り替えて 4 ポートを通す（M-10）。
  // デタッチ後の旧世代選択点（meta 変更の恐れ）や非ゴール枠・アリティ不一致・位置未対応の手書き proc はそのまま戻す。
  if (debug_active(machine) && pred.module != 0 && (state & 0xFFFFU) == 0 &&
      is_native_goal_frame(machine, frame, pred.arity)) {
    const Predicate* predicate = find_pred(machine, pred);
    if (predicate != nullptr && predicate->native == proc && predicate->native_unit == unit) {
      if (const std::optional<std::size_t> position = native_position(*predicate, state >> 16U)) {
        enter_clause(machine, *predicate, *position, frame, cut);
        return true;
      }
    }
  }
  machine.native_cut = cut;
  machine.native_pred = pred;
  rt::Regs& regs = prepare_native_regs(machine, unit, cut);
  proc(machine, regs, frame, state);
  return true;
}

namespace rt {

std::uint64_t resume_frame(Machine::Impl& machine, const Regs& regs, NativeProc proc, std::uint32_t state,
                           std::size_t cut, std::uint64_t cont, std::span<const Cell> vars) {
  assert(proc != nullptr && cont != kRegFrame);
  if (vars.size() > kNativeCountMask) [[unlikely]] throw ResourceLimit("heap_limit");
  const bool inline_unit = regs.unit != nullptr && regs.unit->slot < kNativeUnitUnknown;
  const std::uint64_t packed =
      inline_unit ? regs.unit->packed_slot : (std::uint64_t{kNativeUnitUnknown} << kNativeUnitShift);
  const auto at = machine.heap.allocate_words(kNativeVars + vars.size() + (inline_unit ? 0 : 1));
  auto* words = const_cast<std::uint64_t*>(machine.heap.data()) + at;
  words[0] = 0;
  words[1] = kNativeBit | packed | (static_cast<std::uint64_t>(vars.size()) << 32) | state;
  words[2] = cut;
  words[3] = cont;
  words[4] = std::bit_cast<std::uint64_t>(proc);
  for (std::size_t index = 0; index < vars.size(); ++index) words[kNativeVars + index] = vars[index].raw();
  if (!inline_unit) {
    words[kNativeVars + vars.size()] = regs.unit != nullptr ? static_cast<std::uint64_t>(regs.unit->slot) : ~std::uint64_t{0};
  }
  return at;
}

std::uint64_t push_alternative(Machine::Impl& machine, const Regs& regs, std::uint64_t frame, NativeProc proc,
                               std::span<const std::uint32_t> states, std::span<const std::uint32_t> other) {
  assert(proc != nullptr);
  // バックトラックの restore_state で枠ごと消えないよう、entry.heap_mark の取得前にヒープへ実体化する。
  if (frame == kRegFrame) frame = spill_native_regs(machine, regs.cut);
  push_frame(machine, make_native_choice(machine, regs, frame, proc, states, other));
  return frame;
}

}  // namespace rt
}  // namespace mosa
