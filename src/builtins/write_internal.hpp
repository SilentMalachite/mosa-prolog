#pragma once
// write_pred.cpp、write_capture.cpp、write_portray.cpp が分け合う流れの検査と portray/1 の掛け金。

#include "../machine/internal.hpp"

#include "mosa/writer.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace mosa::write_internal {

enum class Ran { Ok, Fail, Threw, Halted, Aborted };

struct Sink {
  SinkKind kind = SinkKind::Stream;
  std::size_t index = 0;
  Cell slot{};
};

// 呼ぶ前の流れが中で閉じられたら、close/1 と同じく user_output へ戻す（8.11.6.1）。
inline void restore_output(Impl& machine, std::size_t saved) noexcept {
  machine.current_out = machine.streams.is_open(saved) ? saved : 1;
}

// portray/1 の入れ子の実行はヒープの上限で C++ の例外を投げうる（レビュー H6）。
class OutputScope {
 public:
  OutputScope(Impl& machine, std::size_t index) : machine_(machine), saved_(machine.current_out) {
    machine.current_out = index;
  }
  OutputScope(const OutputScope&) = delete;
  OutputScope& operator=(const OutputScope&) = delete;
  ~OutputScope() { restore_output(machine_, saved_); }

 private:
  Impl& machine_;
  std::size_t saved_;
};

bool raise_inst(Impl& machine, const Goal& goal);
bool raise_type(Impl& machine, const Goal& goal, std::string_view type, Cell culprit);
bool resolve_stream(Impl& machine, const Goal& goal, Cell term, ResolvedStream& out);
bool reject_closed(Impl& machine, const Goal& goal, const ResolvedStream& resolved, Cell culprit);
bool reject_output(Impl& machine, const Goal& goal, const Stream& stream, Cell culprit);
bool compound_named(const Impl& machine, Cell cell, std::string_view& name, Cell& arg);
std::size_t push_memory(Impl& machine);
Ran run_goal(Impl& machine, const GoalRef& goal, const EnvRef& env, std::size_t scratch);
// 流れの番号へ書き、位置と字数を進める。標準の流れは OS にも出す（write_pred.cpp の emit_text）。
void emit_to_stream(Impl& machine, std::size_t index, std::string_view text);

// print/1 が writer の掛け金 apply_portray に渡す状態。emit_written（write_pred.cpp）が作り、apply_portray
// （write_portray.cpp）が書き換える。
struct PortrayHook {
  Impl* machine = nullptr;
  std::uint32_t name = 0;
  std::size_t scratch = 0;
  bool have_scratch = false;
  bool stop = false;
  bool halted = false;
  // portray の halt 完了前に ResourceLimit 等で巻き戻されたとき、不成立の halt_now を残さない（Wave 3 レビュー）。
  bool halt_committed = false;
  // portray が下書きの流れ（print の間の現在出力）を閉じた。print は書かずに誤りで止まる（レビュー M-31）。
  bool scratch_closed = false;

  PortrayHook() = default;
  PortrayHook(const PortrayHook&) = delete;
  PortrayHook& operator=(const PortrayHook&) = delete;

  ~PortrayHook() {
    if (machine == nullptr) return;
    if (have_scratch) machine->streams.erase_unaliased(scratch);
    if (halted && !halt_committed) machine->halt_now = false;
  }
};

// user から見える portray/1 に節があれば、その名を name に置いて真（write_portray.cpp）。
bool portray_ready(Impl& machine, std::uint32_t& name);
// writer の掛け金。raw は PortrayHook（write_portray.cpp）。
WriteCut apply_portray(void* raw, Cell term, std::string& out, WriteHeld& held);

}  // namespace mosa::write_internal
