// ADR 0009、計画 Task 7。生成コードの制御構文が積む選択点。インタプリタの同じ構文（cut.cpp、control.cpp）と
// 同じ Entry を同じ順で積むので、has_more と backtrack の見え方が変わらない。やり直しは継続枠の状態で生成関数を
// 呼び直す（native_redo.cpp）。

#include "internal.hpp"

#include "../module/module.hpp"

#include <bit>
#include <cassert>
#include <cstdint>
#include <utility>

namespace mosa::rt {

std::size_t choice_mark(Machine::Impl& machine) { return machine.stack.size(); }

// 継続枠の語 1 の下位 32 ビットが状態、語 4 が生成関数（resume_frame の置き方）。枠から読めば、生成コードが
// 状態と関数を二度書かずに済む。
void push_branch(Machine::Impl& machine, std::uint64_t frame, std::size_t cut) {
  Entry entry;
  entry.pick = Pick::Native;
  entry.native = std::bit_cast<NativeProc>(machine.heap.word_at(frame + 4));
  entry.native_unit = frame_native_unit(machine, frame);
  entry.redo_goal = frame;
  entry.ensure_aux(machine.heap).candidates.push_back(static_cast<std::uint32_t>(machine.heap.word_at(frame + 1)));
  entry.cut = cut;
  entry.heap_mark = machine.heap.size();
  entry.trail_mark = machine.trail.slots.size();
  push_frame(machine, std::move(entry));
}

// (A *-> B ; C) の C。条件が成功したら soft_commit が印を付けるか外し、やり直しは C を飛ばす（Pick::ElseGoal の soft_id と同じ）。
std::size_t push_soft(Machine::Impl& machine, std::uint64_t frame, std::size_t cut) {
  const std::uint64_t soft_id = machine.next_soft++;
  push_branch(machine, frame, cut);
  machine.stack.back().aux->soft_id = soft_id;
  return static_cast<std::size_t>(soft_id);
}

// 印は 1 つの else にしか付かず、else は条件の選択点より下にあるので、上から探して最初の一致で止める。
// 一番上なら条件の選択点は残っていないので、印を付けずに外す（ADR 0012、launch_control の SoftCommit と同じ）。
void soft_commit(Machine::Impl& machine, std::size_t soft_id) {
  for (std::size_t index = machine.stack.size(); index-- > 0;) {
    Entry& entry = machine.stack[index];
    if (entry.aux == nullptr || entry.aux->soft_id != soft_id) continue;
    if (index + 1 == machine.stack.size()) trim_stack(machine, index);
    else entry.aux->cond_ok = true;
    return;
  }
}

// \+ A の床（run_not の Pick::Negation）。A が成功したら生成コードが床まで切って失敗し、A が失敗して床へ戻れば
// redo_not が cont へ進む。
void push_negation(Machine::Impl& machine, std::uint64_t cont) {
  assert(cont != kRegFrame);
  Entry entry;
  entry.pick = Pick::Negation;
  entry.ensure_aux(machine.heap).cont = cont;
  entry.heap_mark = machine.heap.size();
  entry.trail_mark = machine.trail.slots.size();
  push_frame(machine, std::move(entry));
}

// throw/1（arm_throw と同じ本体）。回復ゴールは propagate_throw が ip に置くので、生成コードは戻るだけでよい。
void throw_term(Machine::Impl& machine, Cell ball) { throw_ball(machine, ball); }

// catch/3（arm_catch の Entry）。回復ゴールは IR ではなく継続枠なので redo_goal に置き、propagate_throw はそれが
// あれば launch の代わりに ip に置く。枠の状態の関数が入口で局所のカット境界を取る（7.8.9）。
void push_catch(Machine::Impl& machine, Cell pattern, std::uint64_t recovery, std::size_t cut) {
  assert(recovery != kRegFrame && recovery != kNoFrame && machine.heap.word_at(recovery) == 0 &&
         (machine.heap.word_at(recovery + 1) & kNativeBit) != 0);
  Entry entry;
  entry.pick = Pick::Catch;
  EntryAux& aux = entry.ensure_aux(machine.heap);
  aux.pattern = pattern;
  aux.armed = true;
  entry.redo_goal = recovery;
  entry.cut = cut;
  entry.heap_mark = machine.heap.size();
  entry.trail_mark = machine.trail.slots.size();
  push_frame(machine, std::move(entry));
}

void catch_exit(Machine::Impl& machine, std::size_t index) { disarm_catch(machine, index); }

// meta_predicate の引数（enter_clause の meta_argument と同じ包み方）。どの引数を包むかは翻訳のときに決まっている。
Cell qualify(Machine::Impl& machine, Cell actual, std::uint32_t context) {
  return qualify_goal(machine, context, actual);
}

Cell qualify_caret(Machine::Impl& machine, Cell actual, std::uint32_t context) {
  return mosa::qualify_caret(machine, context, actual);
}

}  // namespace mosa::rt
