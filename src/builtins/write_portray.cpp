// print/1,2 の portray/1 の道（規格 8.14 の外の print/1。write_pred.cpp の頭の注釈）と、入れ子の実行 run_goal。
// portray/1 は user から呼び、その束縛は字面を取った後に戻す（レビュー H-24、H-25）。halt と例外の扱いは
// write_pred.cpp の頭の注釈のとおり。引数の検査と誤り（existence_error(stream) を含む）は write_pred.cpp の
// run_out と emit_written が受け持ち、ここは誤りを投げない。
// write_pred.cpp から分けた（800 行の上限のため）。run_goal は Barrier より下の枠を保持し、disarm した Catch の
// armed とログのみ戻す（レビュー AB3-I01）。
// テスト: tests/pl/print.pl, tests/pl/print_module.pl, tests/cpp/portray_halt_test.cpp, tests/pl/write.pl,
//   tests/pl/native.pl, tests/cpp/choice_exit_test.cpp, tests/cpp/debugger_abort_test.cpp

#include "write_internal.hpp"

#include "../machine/internal.hpp"

#include "mosa/writer.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace mosa {
using namespace write_internal;
namespace {

struct Snap {
  std::size_t stack_floor = 0;
  std::size_t pending_floor = 0;
  std::vector<CatchRecord> disarmed_catches;
  bool failed = false;
  bool exception = false;
  bool eval_abort = false;
  Cell ball{};
  std::size_t heap_mark = 0;
  std::size_t trail_mark = 0;
  std::size_t extras_mark = 0;
  // portray/1 は出力フックであり束縛も破棄されるため、入れ子実行中は証明木観測者を退避して隔離する。
  TraceObserver* trace_observer = nullptr;
};

struct StreamSpot {
  std::size_t bytes = 0;
  std::size_t cursor = 0;
  std::size_t char_no = 0;
  std::size_t line = 1;
  std::size_t line_pos = 1;
  bool past_end = false;
};

StreamSpot spot_of(const Stream& stream) {
  return StreamSpot{stream.bytes.size(), stream.cursor, stream.char_no, stream.line, stream.line_pos,
                    stream.past_end};
}

void rewind_spot(Stream& stream, const StreamSpot& spot) {
  if (spot.bytes == 0 && stream.bytes.capacity() > 4096) std::string{}.swap(stream.bytes);
  else stream.bytes.resize(spot.bytes);
  stream.cursor = spot.cursor;
  stream.char_no = spot.char_no;
  stream.line = spot.line;
  stream.line_pos = spot.line_pos;
  stream.past_end = spot.past_end;
}

// portray/1 実行中だけ親 Printer の蓄積出力バイト数を機械の予算計算へ加算し、例外脱出でも必ず戻す（Wave 3 再レビュー）。
class ActiveWriteScope {
 public:
  ActiveWriteScope(Impl& machine, std::size_t bytes) noexcept : machine_(machine) {
    const std::size_t room = std::numeric_limits<std::size_t>::max() - machine.active_write_bytes;
    added_ = bytes > room ? room : bytes;
    machine.active_write_bytes += added_;
  }
  ActiveWriteScope(const ActiveWriteScope&) = delete;
  ActiveWriteScope& operator=(const ActiveWriteScope&) = delete;
  ~ActiveWriteScope() { machine_.active_write_bytes -= added_; }

 private:
  Impl& machine_;
  std::size_t added_ = 0;
};

IrTerm portray_call(std::uint32_t name) {
  // 引数は変数スロットのまま渡す。data に通すと単項のマイナスが数に畳まれる。
  IrTerm arg;
  arg.tag = IrTag::Var;
  arg.slot = 0;
  IrTerm goal;
  goal.tag = IrTag::Fun;
  goal.atom = name;
  goal.arity = 1;
  goal.args.push_back(arg);
  return goal;
}

// writer の訪問を GC の訪問へつなぐ。名前の無い変数の表は弱い参照の番地で持つ。
class HeldRoots final : public WriteRoots {
 public:
  explicit HeldRoots(GcVisitor& visitor) : visitor_(visitor) {}
  void cell(Cell& slot) override { visitor_.cell(slot); }
  void weak(std::uint64_t& raw) override { visitor_.weak_address(raw); }

 private:
  GcVisitor& visitor_;
};

Snap take_snap(const Impl& machine) {
  Snap saved;
  saved.stack_floor = machine.stack.size();
  saved.pending_floor = machine.pending_cleanups.size();
  saved.failed = machine.failed;
  saved.exception = machine.exception;
  saved.eval_abort = machine.eval_abort;
  saved.ball = machine.ball;
  saved.heap_mark = machine.heap.size();
  saved.trail_mark = machine.trail.slots.size();
  saved.extras_mark = machine.extras.size();
  saved.trace_observer = machine.trace_observer;
  return saved;
}

void disarm(Impl& machine, std::size_t floor, std::vector<CatchRecord>& disarmed) {
  for (std::size_t index = 0; index < floor; ++index) {
    Entry& entry = machine.stack[index];
    if (entry.pick == Pick::Catch) {
      assert(entry.aux != nullptr);
      if (entry.aux->armed) {
        entry.aux->armed = false;
        disarmed.push_back(CatchRecord{index, entry.effect_id});
      }
    }
  }
}

void restore_armed(Impl& machine, const std::vector<CatchRecord>& disarmed) {
  for (const CatchRecord& record : disarmed) {
    assert(record.index < machine.stack.size() && machine.stack[record.index].pick == Pick::Catch &&
           machine.stack[record.index].effect_id == record.id);
    if (record.index >= machine.stack.size()) continue;
    Entry& entry = machine.stack[record.index];
    if (entry.pick == Pick::Catch && entry.effect_id == record.id) {
      assert(entry.aux != nullptr);
      entry.aux->armed = true;
    }
  }
}

void trim_extras(Impl& machine, std::size_t mark) { shrink_extras(machine, mark); }

// Barrier より下の枠（hold_native_scans や abolish による in-place 更新、GC リロケート結果）を古い写しで
// 上書きせず、Barrier 以上だけを切り詰めて disarm した Catch の armed とログを復元する（レビュー AB3-I01）。
void restore_goal_stack(Impl& machine, const Snap& saved) {
  if (machine.pending_cleanups.size() > saved.pending_floor) {
    machine.pending_cleanups.resize(saved.pending_floor);
  }
  assert(machine.stack.size() >= saved.stack_floor);
  if (machine.stack.size() > saved.stack_floor) {
    machine.stack.resize(saved.stack_floor);
  }
  restore_armed(machine, saved.disarmed_catches);
  // 入れ子の枠の catch を無効にした印と節走査の記録も、戻したスタックまで削る（レビュー L-32、AB3-I01）。
  prune_catch_log(machine);
  prune_scan_log(machine);
  count_vectors(machine);
  trim_extras(machine, saved.extras_mark);
  machine.trace_observer = saved.trace_observer;
}

// run_loop と close_cleanups の間だけを守り、ResourceLimit で抜けたときに Barrier 以上の枠・disarm した Catch・束縛を戻す。
// finish() より後の手順（export_term / import_term / propagate_throw 等）で上限に達した場合は、外側の drop_run に片付けを委ねる。
class GoalStackGuard {
 public:
  GoalStackGuard(Impl& machine, const Snap& saved) : machine_(machine), saved_(saved) {}
  GoalStackGuard(const GoalStackGuard&) = delete;
  GoalStackGuard& operator=(const GoalStackGuard&) = delete;
  ~GoalStackGuard() {
    if (!active_) return;
    clear_native_call(machine_);
    machine_.ip = kNoFrame;
    restore_goal_stack(machine_, saved_);
    restore_state(machine_, saved_.heap_mark, saved_.trail_mark, saved_.extras_mark);
    machine_.failed = saved_.failed;
    machine_.exception = saved_.exception;
    machine_.eval_abort = saved_.eval_abort;
    machine_.ball = saved_.ball;
  }
  void finish() {
    if (!active_) return;
    active_ = false;
    restore_goal_stack(machine_, saved_);
  }

 private:
  Impl& machine_;
  const Snap& saved_;
  bool active_ = true;
};

// 入れ子の run_loop の間に GC が動かす値（gc.hpp）。下層のスタック枠自体は machine.stack 側で visit_roots が辿る。
void visit_snap(GcVisitor& visitor, Snap& saved) {
  // exception が偽のときの ball は古い番地でありうる（gc.hpp の Impl::ball と同じ）。辿らずに消す。
  if (saved.exception) visitor.cell(saved.ball);
  else saved.ball = Cell{};
  visitor.heap_mark(saved.heap_mark);
  visitor.trail_mark(saved.trail_mark);
  visitor.extras_mark(saved.extras_mark);
}

// 入れ子の run_loop から戻った後の束縛巻き戻しと状態復元。成功・失敗・例外・halt・abort のどの経路でも
// saved の水位まで restore_state し、切り詰めた領域を指すダングリング ip も必ず落とす（BUG-07）。
Ran settle_goal_stop(Impl& machine, const Snap& saved, StopKind kind) {
  if (kind == StopKind::Exception) {
    // 例外項は巻き戻し前にヒープ外へ退避する（portray 内の束縛を参照する例外項の具体値を保つため）。
    const ExportedTerm ball = export_term(machine, machine.ball);
    clear_native_call(machine);
    machine.ip = kNoFrame;
    restore_state(machine, saved.heap_mark, saved.trail_mark, saved.extras_mark);
    machine.failed = saved.failed;
    machine.exception = false;
    machine.eval_abort = saved.eval_abort;
    machine.ball = Cell{};
    propagate_throw(machine, import_term(machine, ball));
    return Ran::Threw;
  }
  clear_native_call(machine);
  machine.ip = kNoFrame;
  restore_state(machine, saved.heap_mark, saved.trail_mark, saved.extras_mark);
  machine.failed = false;
  machine.exception = false;
  machine.eval_abort = saved.eval_abort;
  machine.ball = saved.ball;
  if (kind == StopKind::Halt) {
    machine.halt_now = true;
    return Ran::Halted;
  }
  // デバッガの a（Abort）は halt と分けて途中出力を破棄する。abort_now は立ったまま外の run_loop に届く。
  if (kind == StopKind::Abort) {
    machine.abort_now = true;
    return Ran::Aborted;
  }
  if (kind != StopKind::Success) {
    machine.failed = true;
    machine.exception = saved.exception;
    return Ran::Fail;
  }
  return Ran::Ok;
}

}  // namespace

namespace write_internal {

// apply_portray は portray/1 を user から呼ぶので、同じ引き当てで user から見える portray/1（user の定義か取り込み）
// だけを見る。前はどのモジュールの portray/1 も見たので、user から見えない portray/1 があると user から呼んで
// existence_error になった（レビュー 2026-11-20 の H-24）。
bool portray_ready(Impl& machine, std::uint32_t& name) {
  const std::uint32_t portray = machine.atoms.intern("portray");
  const auto [predicate, builtin] = resolve_pred(machine, machine.user_module, portray, 1);
  if (!builtin && (predicate == nullptr || predicate->abolished || live_count(*predicate) == 0)) return false;
  name = portray;
  return true;
}

WriteCut apply_portray(void* raw, Cell term, std::string& out, WriteHeld& held) {
  auto* hook = static_cast<PortrayHook*>(raw);
  if (hook->stop) return WriteCut::Stop;
  Impl& machine = *hook->machine;
  // 変数には portray を呼ばない。呼ぶと、どの節の頭にも合って束縛を作り、変数の字面の代わりにその書き出しが出た
  // （レビュー 2026-11-20 の H-25）。writer の掛け金は変数でも呼ぶ（lgt_exec の paste_saved が変数を差し替える）ので、
  // ここで外す。
  if (machine.heap.unbound(machine.heap.deref(term))) return WriteCut::Keep;
  if (!hook->have_scratch) {
    hook->scratch = push_memory(machine);
    hook->have_scratch = true;
  }
  const StreamSpot spot = spot_of(machine.streams.at(hook->scratch));
  // write/1 は現在出力へ書く。親の字面へ挟むため、成功と halt の分だけメモリから戻す。scratch は hook が閉じる。
  // portray/1 は user の述語を探して呼ぶ（portray_ready）。入れ子の GC は書きかけの項を動かすので、writer が
  // 積んだ仕事と表を見せる（ADR 0011）。
  const RootScope roots(machine, [&held](GcVisitor& visitor) {
    HeldRoots adapter(visitor);
    held.visit(adapter);
  });
  // print/1 は何も束縛しない（@term）ので、portray/1 の束縛は字面を取った後に戻す（レビュー 2026-11-20 の H-25）。
  // 残すと、portray/1 に合った束縛済みの項の中の変数まで呼び手の側で束縛された。
  const ActiveWriteScope active_write(machine, held.buffered_bytes());
  const Ran ran = run_goal(machine, make_run_goal(machine.heap, portray_call(hook->name)),
                           make_env(machine.heap, {term}), hook->scratch);
  // substr 等が bad_alloc を投げても ~PortrayHook が未確定の halt_now を清掃できるよう直後に記録する（Wave 3 再レビュー）。
  if (ran == Ran::Halted) hook->halted = true;
  // 下書きを閉じたら、print を止める。続けると次の portray の write/1 が閉じた流れを名指し、閉じた後の書き出しが
  // print の字面より先に出た（レビュー M-31）。閉じた流れの中身は読まない。例外と halt は今までどおり止める。
  Stream* stream_ptr = machine.streams.find(hook->scratch);
  if (stream_ptr == nullptr) {
    hook->stop = true;
    hook->scratch_closed = ran == Ran::Ok || ran == Ran::Fail;
    if (hook->scratch_closed) machine.failed = false;
    return hook->halted ? WriteCut::Last : WriteCut::Stop;
  }
  Stream& stream = *stream_ptr;
  // halt は write/1 の後の halt と同じく、それまでに書いた分を行き先に残す（レビュー L14）。例外とデバッガの a は
  // 書きかけを残さない（BUG-07）。
  if (ran == Ran::Ok || ran == Ran::Halted) out = stream.bytes.substr(spot.bytes);
  // ゴール全体が失敗した書き出しを残すと、続く write の字面と重なる。
  rewind_spot(stream, spot);
  if (ran == Ran::Ok) return WriteCut::Swap;
  if (ran == Ran::Fail) {
    machine.failed = false;
    return WriteCut::Keep;
  }
  hook->stop = true;
  return hook->halted ? WriteCut::Last : WriteCut::Stop;
}


Ran run_goal(Impl& machine, const GoalRef& goal, const EnvRef& env, std::size_t scratch) {
  Snap saved = take_snap(machine);
  const RootScope roots(machine, [&saved](GcVisitor& visitor) { visit_snap(visitor, saved); });
  GoalStackGuard stack_guard(machine, saved);
  machine.trace_observer = nullptr;
  disarm(machine, saved.stack_floor, saved.disarmed_catches);
  Entry barrier;
  barrier.pick = Pick::Barrier;
  barrier.heap_mark = saved.heap_mark;
  barrier.trail_mark = saved.trail_mark;
  barrier.extras_mark = saved.extras_mark;
  push_frame(machine, std::move(barrier));
  machine.failed = false;
  machine.exception = false;
  machine.eval_abort = false;
  Stop stop;
  {
    // 外の with_output_to/2 が例外を受けて流れを戻す前に、内側の下書きから戻す。
    const OutputScope scope(machine, scratch);
    launch(machine, goal, kNoFrame, machine.stack.size(), env, machine.user_module);
    stop = run_loop(machine);
    // portray は 1 回だけ解く。残った選択点を切り、setup_call_cleanup/3 の後始末を動かす（ADR 0016）。
    if (stop.kind == StopKind::Success) {
      Stop closed = close_cleanups(machine, saved.stack_floor + 1);
      if (closed.kind != StopKind::Success) stop = std::move(closed);
    }
  }
  stack_guard.finish();
  return settle_goal_stop(machine, saved, stop.kind);
}

std::size_t push_memory(Impl& machine) {
  Stream made;
  made.kind = Stream::Kind::Memory;
  made.data = Stream::Data::Text;
  made.mode = Stream::Mode::Write;
  made.reposition = true;
  return machine.streams.insert(std::move(made));
}

}  // namespace write_internal

}  // namespace mosa
