// 規格 13211-1 に無い。with_output_to/2 は ADR 0005。最初の成功だけ取り、現在出力は必ず戻す。
// atom/1 と codes/1 のために作ったメモリは、成功・失敗・例外・停止のあと閉じる。渡された流れは閉じない。
// with_output_to(+sink, :goal)。sink は atom(A)、codes(Cs)、または流れ（別名を含む）。
//   instantiation_error, type_error(callable), type_error(atom), type_error(list),
//   domain_error(stream_or_alias), existence_error(stream),
//   permission_error(output, stream), permission_error(output, binary_stream)
// テスト: tests/pl/write.pl, tests/pl/control.pl, tests/pl/close.pl, tests/cpp/output_stop_test.cpp, tests/cpp/gc_test.cpp,
//   tests/cpp/file_flush_test.cpp, tests/stack/deep_collect.pl

#include "write_internal.hpp"

#include "../machine/internal.hpp"

#include <array>
#include <cassert>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa {
using namespace write_internal;
namespace {

bool callable_cell(const Impl& machine, Cell cell) {
  cell = machine.heap.deref(cell);
  return cell.tag() == Tag::Atom || cell.tag() == Tag::Str || cell.tag() == Tag::Lis;
}

bool reject_goal(Impl& machine, const Goal& goal, Cell cell, Compiled& compiled) {
  cell = machine.heap.deref(cell);
  if (machine.heap.unbound(cell)) return raise_inst(machine, goal);
  if (!callable_cell(machine, cell)) return raise_type(machine, goal, "callable", cell);
  compiled = compile_goal(machine.heap, cell);
  if (!body_callable(*compiled.term)) return raise_type(machine, goal, "callable", cell);
  return raise_cyclic_goal(machine, compiled, goal.name, goal.arity);
}

int prepare_capture(Impl& machine, const Goal& goal, Cell cell, Sink& sink) {
  std::string_view name;
  Cell arg{};
  if (!compound_named(machine, cell, name, arg)) return 0;
  if (name != "atom" && name != "codes") return 0;
  arg = machine.heap.deref(arg);
  if (name == "atom") {
    if (!machine.heap.unbound(arg) && arg.tag() != Tag::Atom) {
      raise_type(machine, goal, "atom", arg);
      return 1;
    }
    sink.kind = SinkKind::Atom;
    sink.slot = arg;
    return 2;
  }
  if (!machine.heap.unbound(arg)) {
    const WalkedList walked = walk_list(machine, arg);
    if (walked.shape == ListShape::Partial) {
      raise_inst(machine, goal);
      return 1;
    }
    if (walked.shape != ListShape::Proper) {
      raise_type(machine, goal, "list", arg);
      return 1;
    }
  }
  sink.kind = SinkKind::Codes;
  sink.slot = arg;
  return 2;
}

bool prepare_with(Impl& machine, const Goal& goal, Sink& sink, Compiled& compiled) {
  const Cell sink_cell = machine.heap.deref(goal.arg(machine, 0));
  if (machine.heap.unbound(sink_cell)) return raise_inst(machine, goal);
  if (reject_goal(machine, goal, goal.arg(machine, 1), compiled)) return true;
  const int captured = prepare_capture(machine, goal, sink_cell, sink);
  if (captured == 1) return true;
  if (captured == 2) return false;
  ResolvedStream resolved;
  if (resolve_stream(machine, goal, sink_cell, resolved)) return true;
  const Cell culprit = goal.arg(machine, 0);
  if (reject_closed(machine, goal, resolved, culprit) ||
      reject_output(machine, goal, machine.streams.at(resolved.id), culprit)) {
    return true;
  }
  sink.index = resolved.id;
  return false;
}

Cell captured_value(Impl& machine, SinkKind kind, const Stream& stream) {
  const std::string& bytes = stream.bytes;
  if (kind == SinkKind::Atom) return machine.heap.atom(machine.atoms.intern(bytes));
  const CodeText codes = decode_codes(bytes);
  std::vector<Cell> items;
  items.reserve(codes.codes.size());
  for (const char32_t code : codes.codes) items.push_back(machine.heap.integer(static_cast<std::int64_t>(code)));
  return list_from_cells(machine, items);
}

}  // namespace

bool builtin_with_output_to(Impl& machine, const Goal& goal) {
  Sink sink;
  Compiled compiled;
  if (prepare_with(machine, goal, sink, compiled)) return true;
  // 収集（ADR 0013）と同じく、外側の catch を有効に保ったまま、呼び手のループで動かす。
  // GC は Entry::pattern と Extra::cont を辿る。中のカットは Capture を外さない。
  Entry entry;
  entry.pick = Pick::Capture;
  entry.next = machine.current_out;
  entry.ensure_aux(machine.heap).pattern = sink.slot;
  entry.heap_mark = machine.heap.size();
  entry.trail_mark = machine.trail.slots.size();
  push_frame(machine, std::move(entry));
  Extra done;
  done.ctrl = Ctrl::CaptureExit;
  done.trim_to = machine.stack.size() - 1;
  done.cont = goal.cont;
  const auto at = push_extra(machine, std::move(done));
  // メモリを開けた後でだけその所有を記録する。確保の途中で停止したら元の流れに戻すだけでよい。
  if (sink.kind != SinkKind::Stream) sink.index = push_memory(machine);
  assert(machine.stack.back().aux != nullptr);
  machine.stack.back().cursor = sink.index;
  machine.stack.back().aux->sink_kind = sink.kind;
  machine.current_out = sink.index;
  launch(machine, compiled.term, at, machine.stack.size(), compiled.env, goal.module);
  return true;
}

void finish_capture(Impl& machine, std::size_t index, std::uint64_t cont) {
  // 最初の解で切った setup_call_cleanup/3 の書き出しも捕獲する。ip はこの枠のままにし、
  // settle_cleanups が後始末をつないだら、済んでからここへ戻る（ADR 0016）。
  trim_stack(machine, index + 1);
  if (!machine.pending_cleanups.empty()) return;
  const Entry& entry = machine.stack.back();
  assert(entry.aux != nullptr);
  if (entry.aux->sink_kind != SinkKind::Stream) {
    const Stream* captured = machine.streams.find(entry.cursor);
    if (captured == nullptr) {
      // ゴールや後始末が内部の捕獲用ストリームを閉じた場合は、print/1 の下書き閉鎖（M-31）と揃えて
      // 元の出力先へ戻した上で existence_error(stream, '$stream'(N)) を送出する。
      const std::size_t closed_id = entry.cursor;
      shrink_extras(machine, entry.extras_mark);
      trim_stack(machine, index);
      const Cell culprit = machine.heap.structure(
          machine.atoms.intern("$stream"),
          std::array<Cell, 1>{machine.heap.integer(static_cast<std::int64_t>(closed_id))});
      raise_formal(machine, formal_existence(machine, "stream", culprit),
                   machine.atoms.intern("with_output_to"), 2);
      return;
    }
    if (!do_unify(machine, entry.aux->pattern, captured_value(machine, entry.aux->sink_kind, *captured))) {
      machine.failed = true;
    }
  }
  machine.ip = cont;
  shrink_extras(machine, entry.extras_mark);
  trim_stack(machine, index);
}

void restore_capture(Impl& machine, const Entry& entry) noexcept {
  assert(entry.aux != nullptr);
  restore_output(machine, entry.next);
  if (entry.aux->sink_kind == SinkKind::Stream) return;
  // 番号は再利用せず、内部一時ストリームの本体だけを即座に解放する（ADR 0005 改訂）。
  machine.streams.erase_unaliased(entry.cursor);
}

void unwind_captures(Impl& machine) noexcept {
  // halt・abort・C++ の例外は通常の出口を通らない。portray/1 の下の出力先は外のループが戻す。
  for (auto it = machine.stack.rbegin(); it != machine.stack.rend() && it->pick != Pick::Barrier; ++it) {
    if (it->pick == Pick::Capture) restore_capture(machine, *it);
  }
}

}  // namespace mosa
