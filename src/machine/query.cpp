// 問い合わせの入口。字面を読むもの（Machine::query、query_written）と、写しを戻すもの（query_exported）がある。
// engine.cpp から分けた（AGENTS.md の 800 行の上限、レビュー L23）。

#include "internal.hpp"

#include "mosa/reader.hpp"

#include <array>
#include <span>
#include <string_view>
#include <utility>

namespace mosa {
namespace {

// C++ の例外（ヒープの上限、OS のメモリ不足）で抜ける問い合わせは、選択点・トレイル・束縛を残さない。残すと次の
// load_program の指示（run_parked）が古いスタックを退避し、GC が空けたヒープの番地を根として辿る。
template <class Run>
Stop drop_on_throw(Impl& machine, Run run) {
  try {
    return run();
  } catch (...) {
    drop_run(machine);
    // ResourceLimit 等で中断した問い合わせ途中の halt_now を次回へ持ち越さない（Wave 3 レビュー）。
    machine.halt_now = false;
    throw;
  }
}

Stop start_goal(Impl& machine, Cell goal) {
  // 失敗したクエリの束縛を、選択点が無くても戻すための水位。解の候補には数えない。
  Entry cleanup;
  cleanup.pick = Pick::Cleanup;
  cleanup.heap_mark = machine.heap.size();
  cleanup.trail_mark = machine.trail.slots.size();
  cleanup.extras_mark = machine.extras.size();
  machine.stack.push_back(std::move(cleanup));
  count_vectors(machine);
  // 呼べない部分を含むゴールは、どの部分も動かす前に、ゴール全体の type_error(callable, Goal) で止める。call/1 と
  // 同じ検査と誤りにするため、そのときだけ call(Goal) として動かす。前は前半を動かしてから、その葉だけを名指した
  // （レビュー M-16、7.6.2、7.8.3.3）。訳し直すのはそのときだけで、呼べるゴールは 1 度の訳をそのまま使う。前はどの
  // 問い合わせも 2 度訳した（レビュー R-L07）。
  Compiled compiled = compile_goal(machine.heap, goal);
  if (!body_callable(*compiled.term)) {
    const std::array<Cell, 1> parts{goal};
    goal = machine.heap.structure(machine.atoms.intern("call"), parts);
    compiled = compile_goal(machine.heap, goal);
  }
  launch(machine, compiled.term, kNoFrame, 0, compiled.env, machine.user_module);
  return run_loop(machine);
}

Stop start_query(Impl& machine, std::string_view goal_text, std::size_t conversion_end) {
  Reader reader(goal_text, machine.heap, machine.operators, current_double_quotes(machine), &machine.char_conv);
  reader.set_conversion_end(conversion_end);
  reader.set_fullwidth(machine.japanese_punct);
  const ReadOutcome outcome = reader.single();
  if (!outcome.term) return Stop{StopKind::Failure, 0, {}, {}, false};
  for (const VarName& name : outcome.term->names) {
    machine.bindings.push_back(Binding{name.name, name.cell});
  }
  return start_goal(machine, outcome.term->term);
}

// 埋め込み側の halt も halt/1 と同じく、停止後の next で選択点へ戻らないようにする。
Stop take_halt(Impl& machine) {
  machine.halt_pending = false;
  machine.halt_now = true;
  return Stop{StopKind::Halt, machine.halt_code, {}, {}, false};
}

// start は前の問い合わせを片付けた後で呼ぶ。片付けはヒープを切り詰めるので、ゴールの項はその後で作る。
template <class Start>
Stop open_query(Impl& machine, Start start) {
  if (machine.halt_pending) return take_halt(machine);
  // halt で止まった問い合わせの後始末は、次の問い合わせが閉じるときも動かさない（ADR 0016、敵対的レビュー A5）。
  // abort で止まった問い合わせの後始末は、止まる前に run_loop が動かし終えている（ADR 0028）。abort_now は下の drop_run が消す。
  const bool halted = machine.halt_now || machine.abort_now;
  machine.halt_now = false;
  // 差し替えはどれも抜けるとき戻す（レビュー H6）。それでも閉じた流れを指して来たら、標準の流れから始める。
  // 開いた流れは set_output/1 が問い合わせをまたいで持ち越したものなので戻さない。load_program と next は見ない。
  const auto usable = [&machine](std::size_t index) { return machine.streams.is_open(index); };
  if (!usable(machine.current_in)) machine.current_in = 0;
  if (!usable(machine.current_out)) machine.current_out = 1;
  // 前の問い合わせが選択点を残していれば、捨てる前に setup_call_cleanup/3 の後始末を動かす。その例外は返す先が無い。
  if (!halted && has_cleanup_entries(machine, 0)) {
    const Stop closed = close_query(machine);
    // 前の問い合わせの後始末のポートで a を打てば、この問い合わせも始めない。
    if (closed.kind == StopKind::Halt || closed.kind == StopKind::Abort) {
      drop_run(machine);
      return closed;
    }
  }
  drop_run(machine);
  // 空きを生まない GC の連続は 1 つの問い合わせの中だけで数える（ADR 0010 の改訂 B）。
  reset_gc_judgement(machine);
  machine.diagnostic.clear();
  // 前の問い合わせで書いた診断を覚えたままにすると、この問い合わせの同じ字面の失敗をトップレベルが黙らせる。
  machine.reported_diagnostic.clear();
  return drop_on_throw(machine, start);
}

}  // namespace

Stop query_text(Machine& machine, std::string_view goal_text, std::size_t conversion_end) {
  Impl& impl = engine_impl(machine);
  return open_query(impl, [&impl, goal_text, conversion_end] { return start_query(impl, goal_text, conversion_end); });
}

Stop Machine::query(std::string_view goal_text) {
  return query_text(*this, goal_text, goal_text.size());
}

// 書き手は char_conversion を知らずに書く。読み直しで変換すると、写される字を含むゴールが別の項になる（レビュー L17
// の Codex レビュー 8 回目。a を b、b を c に写すと X = a が X = c になっていた）。
Stop query_written(Machine& machine, std::string_view goal_text) {
  return query_text(machine, goal_text, 0);
}

// 字面を経ないので、演算子の表、旗、char_conversion が後で変わってもゴールは写したときの項のまま（レビュー L23）。
Stop query_exported(Machine& machine, const ExportedTerm& goal) {
  Impl& impl = engine_impl(machine);
  return open_query(impl, [&impl, &goal] { return start_goal(impl, import_term(impl, goal)); });
}

// 束縛は取り込んだ直後、走り出す前に根（machine.bindings）へ入れる。GC が途中で動いても、名前の変数は新しい番地に
// 付いていく。片付け（drop_run）は束縛を消すので、open_query の中で足す。
Stop query_exported(Machine& machine, const ExportedTerm& goal, std::span<const ExportedName> names) {
  Impl& impl = engine_impl(machine);
  return open_query(impl, [&impl, &goal, names] {
    const Cell term = import_term(impl, goal, names, impl.bindings);
    return start_goal(impl, term);
  });
}

Stop Machine::next() {
  Impl& machine = *impl_;
  if (machine.halt_pending || machine.halt_now) return take_halt(machine);
  // バックトラックに進むと、abort で残った番兵が失敗のポートを書き、コマンドを読んでしまう。
  if (machine.abort_now) return Stop{StopKind::Abort, 0, {}, {}, false};
  return drop_on_throw(machine, [&machine] {
    if (!backtrack(machine)) return Stop{StopKind::Failure, 0, {}, {}, false};
    return run_loop(machine);
  });
}

}  // namespace mosa
