// ADR 0012。決定的に抜けた catch/3 と *-> の Entry を選択点スタックから外す。上限 2^16 語の機械で、
// 1,000,000 段のループが heap_limit に当たらず、選択点スタックと catch_log が頭打ちになること。
// 上に選択点が残る catch は外さず、戻ればまた例外を捕まえること。
#include "harness.hpp"

#include "machine/internal.hpp"
#include "mosa/machine.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace {

constexpr std::size_t k_small = std::size_t{1} << 16;

constexpr std::string_view k_program =
    "lw(0) :- !. lw(N) :- catch(true, _, true), N1 is N - 1, lw(N1).\n"
    "ls(0) :- !. ls(N) :- (true *-> true ; true), N1 is N - 1, ls(N1).\n"
    "ln(0) :- !. ln(N) :- catch((true *-> true ; true), _, true), N1 is N - 1, ln(N1).\n"
    "lc(0) :- !. lc(N) :- catch(catch(true, _, true), _, true), N1 is N - 1, lc(N1).\n"
    // ADR 0014。ゴール位置に変数があるので、Goal と Recovery は Call の節点として call/1 で動く。
    "lv(0, _) :- !. lv(N, X) :- catch((X, true), _, true), N1 is N - 1, lv(N1, X).\n"
    "lr(0, _) :- !. lr(N, X) :- catch(throw(e), _, (X, true)), N1 is N - 1, lr(N1, X).\n"
    "p(1). p(2).\n"
    // レビュー L-32。portray の中の catch は p/1 の選択点を上に残して抜けるので、無効にした印を catch_log に残す。
    "portray(l32) :- catch(p(_), _, true), write(px).\n"
    "lp(N) :- N > 0, print(l32), N1 is N - 1, lp(N1).\nlp(0).";

mosa::Stop ask(mosa::Machine& machine, std::string_view goal, bool& limited) {
  limited = false;
  try {
    return machine.query(goal);
  } catch (const mosa::ResourceLimit&) {
    limited = true;
    return mosa::Stop{};
  }
}

std::size_t count_pick(const mosa::Machine::Impl& impl, mosa::Pick pick) {
  std::size_t count = 0;
  for (const mosa::Entry& entry : impl.stack) {
    if (entry.pick == pick) ++count;
  }
  return count;
}

void check_loop(std::string_view goal) {
  auto machine = mosa::Machine::create(k_small);
  mosa_test::check(machine->load_program(k_program).ok, std::string{goal} + ": load");
  auto& impl = mosa::engine_impl(*machine);
  bool limited = false;
  const auto stop = ask(*machine, goal, limited);
  mosa_test::check(!limited, std::string{goal} + ": does not hit heap_limit");
  mosa_test::check(stop.kind == mosa::StopKind::Success, std::string{goal} + ": succeeds");
  mosa_test::check(impl.stack.size() < 16, std::string{goal} + ": choice stack stays flat");
  mosa_test::check(impl.catch_log.size() < 16, std::string{goal} + ": catch_log stays flat");
}

// 上に選択点が残る catch は外さない。次の解へ戻ると、また ball を捕まえる。
void check_kept_catch() {
  auto machine = mosa::Machine::create(k_small);
  mosa_test::check(machine->load_program(k_program).ok, "kept: load");
  const auto& impl = mosa::engine_impl(*machine);
  auto stop = machine->query("catch((p(X), (X == 2 -> throw(b) ; true)), b, Y = caught).");
  mosa_test::check(stop.kind == mosa::StopKind::Success, "kept: first answer");
  mosa_test::check(count_pick(impl, mosa::Pick::Catch) == 1, "kept: catch entry remains above p/1");
  stop = machine->next();
  mosa_test::check(stop.kind == mosa::StopKind::Success, "kept: second answer caught by the re-armed catch");
}

// 決定的に抜けた catch と *-> は、その場で Entry を残さない。
void check_popped_now() {
  auto machine = mosa::Machine::create(k_small);
  mosa_test::check(machine->load_program(k_program).ok, "popped: load");
  const auto& impl = mosa::engine_impl(*machine);
  auto stop = machine->query("catch(true, _, true), (true *-> true ; true), p(_).");
  mosa_test::check(stop.kind == mosa::StopKind::Success, "popped: first answer");
  mosa_test::check(count_pick(impl, mosa::Pick::Catch) == 0, "popped: no catch entry");
  mosa_test::check(count_pick(impl, mosa::Pick::ElseGoal) == 0, "popped: no else entry");
}

}  // namespace

// レビュー L-32。run_goal は入れ子の実行の後でスタックを戻すとき、catch_log も戻したスタックまで削る。前は入れ子の
// 枠の印が残り、後の切りや抜けまで portray を呼ぶたびに増えた。lp/1 は切りも後戻りもしないので、増えれば残る。
void check_portray_catch_log() {
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->load_program(k_program).ok, "portray: load");
  auto& impl = mosa::engine_impl(*machine);
  bool limited = false;
  const auto stop = ask(*machine, "with_output_to(atom(_), lp(1000)).", limited);
  mosa_test::check(!limited && stop.kind == mosa::StopKind::Success, "portray: succeeds");
  std::size_t above = 0;
  for (const auto& record : impl.catch_log) {
    if (record.index >= impl.stack.size()) ++above;
  }
  mosa_test::check(impl.catch_log.size() < 16, "portray: catch_log stays flat, got " +
                                                    std::to_string(impl.catch_log.size()));
  mosa_test::check(above == 0, "portray: no record above the stack");
}

namespace {

constinit mosa::rt::UnitTag kUnwindNativeTag{};

void reserve_then_throw_proc(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != mosa::rt::kCall) return mosa::rt::fail(m);
  // kRegFrame 予約と pending_cleanups への積み込みを同時に行った直後に上限超過を送出する。
  mosa::rt::call_goal(m, r, 0, {}, mosa::rt::frame_cont(r, frame), r.cut);
  mosa::rt::cut_to(m, 1);
  (void)mosa::rt::alloc(m, k_small);
}

bool run_nested_with_output_to(mosa::Machine::Impl& impl, mosa::Cell out_var, mosa::Cell inner) {
  const mosa::Cell sink = impl.heap.structure(impl.atoms.intern("atom"), std::array<mosa::Cell, 1>{out_var});
  const auto at = mosa::write_goal_frame(impl, impl.atoms.intern("with_output_to"), impl.user_module, impl.stack.size(),
                                         mosa::kNoFrame, std::array<mosa::Cell, 2>{sink, inner});
  const mosa::Goal goal = mosa::read_goal(impl, at);
  try {
    (void)mosa::run_builtin(impl, goal);
  } catch (const mosa::ResourceLimit&) {
    return true;
  }
  return false;
}

}  // namespace

// run_goal（with_output_to / portray）の run_loop 経路で ResourceLimit が送出されたとき、Barrier 以上の枠・
// 外側の disarm 済み Catch・ヒープ・トレイル・extras・例外フラグ群がすべて復元されること。
void check_run_goal_unwinds_run_loop_limit() {
  auto machine = mosa::Machine::create(k_small);
  constexpr std::string_view kProg =
      "grow(L) :- (true -> grow([1,2,3,4,5,6,7,8|L]), true ; fail).\n"
      "loop_exhaust(V) :- V = bound_inside, catch(throw(inner_ball), _, true), grow([]).\n";
  mosa_test::check(machine->load_program(kProg).ok, "unwind(run_loop): load");
  auto& impl = mosa::engine_impl(*machine);

  mosa::Cell outer_var = impl.heap.fresh_ref();
  const mosa::RootScope roots(impl, [&outer_var](mosa::GcVisitor& visitor) { visitor.cell(outer_var); });
  mosa::Entry outer;
  outer.pick = mosa::Pick::Catch;
  outer.armed = true;
  outer.heap_mark = impl.heap.size();
  outer.trail_mark = impl.trail.slots.size();
  mosa::push_frame(impl, std::move(outer));

  const mosa::Cell out_var = impl.heap.fresh_ref();
  const mosa::Cell inner =
      impl.heap.structure(impl.atoms.intern("loop_exhaust"), std::array<mosa::Cell, 1>{outer_var});
  const mosa::Cell sink = impl.heap.structure(impl.atoms.intern("atom"), std::array<mosa::Cell, 1>{out_var});
  const auto at = mosa::write_goal_frame(impl, impl.atoms.intern("with_output_to"), impl.user_module, impl.stack.size(),
                                         mosa::kNoFrame, std::array<mosa::Cell, 2>{sink, inner});
  const mosa::Goal goal = mosa::read_goal(impl, at);

  const std::size_t stack_before = impl.stack.size();
  const std::size_t heap_before = impl.heap.size();
  const std::size_t trail_before = impl.trail.slots.size();
  const std::size_t extras_before = impl.extras.size();
  const mosa::Cell outer_ball = impl.heap.atom(impl.atoms.intern("outer_ball"));
  impl.failed = true;
  impl.exception = true;
  impl.eval_abort = true;
  impl.ball = outer_ball;
  bool caught = false;
  try {
    (void)mosa::run_builtin(impl, goal);
  } catch (const mosa::ResourceLimit&) {
    caught = true;
  }

  mosa_test::check(caught, "unwind(run_loop): ResourceLimit thrown");
  mosa_test::check(impl.stack.size() == stack_before, "unwind(run_loop): nested Barrier and choice frames popped");
  mosa_test::check(impl.stack[0].armed, "unwind(run_loop): disarmed outer Catch re-armed");
  mosa_test::check(impl.heap.size() == heap_before, "unwind(run_loop): heap truncated to mark");
  mosa_test::check(impl.trail.slots.size() == trail_before && impl.heap.unbound(impl.heap.deref(outer_var)),
                   "unwind(run_loop): trail unwound and outer variable unbound");
  mosa_test::check(impl.extras.size() == extras_before, "unwind(run_loop): extras restored");
  mosa_test::check(impl.failed && impl.exception && impl.eval_abort && impl.ball.raw() == outer_ball.raw(),
                   "unwind(run_loop): failed, exception, eval_abort, and ball restored");
}

// run_goal の run_loop 成功後に走る close_cleanups 経路で ResourceLimit が送出された場合も巻き戻すこと。
void check_run_goal_unwinds_close_cleanups_limit() {
  auto machine = mosa::Machine::create(k_small);
  constexpr std::string_view kProg =
      "grow(L) :- (true -> grow([1,2,3,4,5,6,7,8|L]) ; fail).\n"
      "cleanup_exhaust(V) :- V = bound_inside, setup_call_cleanup(true, (X = 1 ; X = 2), grow([])), nonvar(X).\n";
  mosa_test::check(machine->load_program(kProg).ok, "unwind(close_cleanups): load");
  auto& impl = mosa::engine_impl(*machine);

  mosa::Cell outer_var = impl.heap.fresh_ref();
  const mosa::RootScope roots(impl, [&outer_var](mosa::GcVisitor& visitor) { visitor.cell(outer_var); });
  mosa::Entry outer;
  outer.pick = mosa::Pick::Catch;
  outer.armed = true;
  outer.heap_mark = impl.heap.size();
  outer.trail_mark = impl.trail.slots.size();
  mosa::push_frame(impl, std::move(outer));

  const mosa::Cell out_var = impl.heap.fresh_ref();
  const mosa::Cell inner =
      impl.heap.structure(impl.atoms.intern("cleanup_exhaust"), std::array<mosa::Cell, 1>{outer_var});
  const mosa::Cell sink = impl.heap.structure(impl.atoms.intern("atom"), std::array<mosa::Cell, 1>{out_var});
  const auto at = mosa::write_goal_frame(impl, impl.atoms.intern("with_output_to"), impl.user_module, impl.stack.size(),
                                         mosa::kNoFrame, std::array<mosa::Cell, 2>{sink, inner});
  const mosa::Goal goal = mosa::read_goal(impl, at);
  const std::size_t stack_before = impl.stack.size();
  const std::size_t heap_before = impl.heap.size();
  const std::size_t trail_before = impl.trail.slots.size();
  const std::size_t extras_before = impl.extras.size();
  bool caught = false;
  try {
    (void)mosa::run_builtin(impl, goal);
  } catch (const mosa::ResourceLimit&) {
    caught = true;
  }
  mosa_test::check(caught, "unwind(close_cleanups): ResourceLimit thrown from close_cleanups");
  mosa_test::check(impl.stack.size() == stack_before, "unwind(close_cleanups): stack restored");
  mosa_test::check(impl.stack[0].armed, "unwind(close_cleanups): outer Catch re-armed");
  mosa_test::check(impl.heap.size() == heap_before, "unwind(close_cleanups): heap restored");
  mosa_test::check(impl.trail.slots.size() == trail_before && impl.heap.unbound(impl.heap.deref(outer_var)),
                   "unwind(close_cleanups): trail and outer variable restored");
  mosa_test::check(impl.extras.size() == extras_before, "unwind(close_cleanups): extras restored");
}

// pending_cleanups 蓄積中かつ kRegFrame 予約直後に ResourceLimit が送出された場合も両方とも解除すること。
void check_run_goal_unwinds_pending_and_native_limit() {
  constexpr std::string_view kNatSrc =
      "nat_res_throw.\n"
      "nat_res_entry :- setup_call_cleanup(true, ((true ; true), nat_res_throw), true).\n";
  auto nat_machine = mosa::Machine::create(k_small);
  mosa_test::check(nat_machine->load_program(kNatSrc).ok, "unwind(native): pre-load");
  auto& nat_impl = mosa::engine_impl(*nat_machine);
  const auto* pred = mosa::find_pred(nat_impl, mosa::PredKey{nat_impl.user_module, nat_impl.atoms.intern("nat_res_throw"), 0});
  const std::array<mosa::rt::NativeEntry, 1> entries{
      mosa::rt::NativeEntry{"user", "nat_res_throw", 0, mosa::clause_fingerprint(nat_impl.atoms, *pred), &reserve_then_throw_proc}};
  const std::array<mosa::rt::NativeCallee, 1> calls{mosa::rt::NativeCallee{"user", "nat_res_throw", 0}};
  mosa_test::check(mosa::rt::install_unit(*nat_machine, mosa::rt::NativeUnit{"nat_res", "", &kUnwindNativeTag, entries, {}, calls}),
                   "unwind(native): install");
  const mosa::Cell nat_out = nat_impl.heap.fresh_ref();
  const bool nat_caught =
      run_nested_with_output_to(nat_impl, nat_out, nat_impl.heap.atom(nat_impl.atoms.intern("nat_res_entry")));
  mosa_test::check(nat_caught, "unwind(native): ResourceLimit thrown after cut_to and kRegFrame reservation");
  mosa_test::check(nat_impl.pending_cleanups.empty(), "unwind(native): pending_cleanups trimmed to floor");
  mosa_test::check(!nat_impl.native_reg_active && nat_impl.native_next == nullptr && nat_impl.ip != mosa::rt::kRegFrame,
                   "unwind(native): native call reservation and kRegFrame ip cleared");
}

void check_run_goal_unwinds_on_resource_limit() {
  check_run_goal_unwinds_run_loop_limit();
  check_run_goal_unwinds_close_cleanups_limit();
  check_run_goal_unwinds_pending_and_native_limit();
}

int main() {
  check_loop("lw(1000000).");
  check_loop("ls(1000000).");
  check_loop("ln(1000000).");
  check_loop("lc(1000000).");
  check_loop("lv(1000000, true).");
  check_loop("lr(1000000, true).");
  check_kept_catch();
  check_popped_now();
  check_portray_catch_log();
  check_run_goal_unwinds_on_resource_limit();
  return mosa_test::failures();
}
