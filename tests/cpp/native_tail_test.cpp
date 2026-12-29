// ADR 0031（Phase B）のコード生成実動作・prefers_heap・アリティ防衛検査の単体テスト。
// ビルド時に mosac が lib/lists.pl から生成した mosa_pl_lists の関数を直接動かし、
// 有界自己末尾ループの外側エントリ回数、always_pushes_choice によるヒープ枠選択、call_goal のアリティ防衛を検証する。

#include "harness.hpp"

#include "machine/internal.hpp"
#include "mosa/machine.hpp"
#include "mosa/runtime.hpp"
#include "mosa/writer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mosa_gen::mlists {
mosa::rt::NativeUnit unit(std::string_view source);
}

namespace {

using mosa::Cell;
using mosa::Machine;
namespace rt = mosa::rt;
using mosa_test::check;

std::string read_text(const std::filesystem::path& path) {
  std::ifstream in{path, std::ios::binary};
  return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

std::string make_int_list(std::size_t count) {
  std::string out = "[";
  for (std::size_t i = 0; i < count; ++i) {
    if (i != 0) out += ',';
    out += '1';
  }
  return out + ']';
}

rt::NativeProc g_gen_append_orig = nullptr;
mosa::Predicate* g_gen_append_pred = nullptr;
std::size_t g_gen_append_entries = 0;

void hook_proc(mosa::Impl& impl, mosa::Predicate& pred, rt::NativeProc orig, rt::NativeProc replacement) {
  pred.native = replacement;
  for (rt::UnitState& unit : impl.native_units) {
    for (rt::NativeCall& call : unit.calls) {
      if (call.proc == orig) call.proc = replacement;
    }
  }
}

void counted_generated_append_3(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  ++g_gen_append_entries;
  // 生成関数内部の can_tail_loop(m, r, &pappend_3, ...) が本来の関数番地を見られるよう実行中は元に戻し、
  // トランポリン境界へ戻った直後に再フックする。
  hook_proc(m, *g_gen_append_pred, &counted_generated_append_3, g_gen_append_orig);
  g_gen_append_orig(m, r, frame, state);
  hook_proc(m, *g_gen_append_pred, g_gen_append_orig, &counted_generated_append_3);
  if (m.native_next == g_gen_append_orig) m.native_next = &counted_generated_append_3;
}

// テスト 1: 本物の mosac 生成コード（lib/lists.pl の lists:append/3）が kTailLoopBudget=64 で実際にループすることを直接検証。
// あわせて ADR 0032 で第 2 引数振り分けとなった lists:member/2 が !native_prefers_heap になり、
// 全引数が変数の lists:nth0/3 が always_pushes_choice により native_prefers_heap == true になることも確認する。
void check_generated_lists_tail_loop() {
  const std::string src = read_text(std::filesystem::path{MOSA_SOURCE_DIR} / "lib" / "lists.pl");
  check(!src.empty(), "read lib/lists.pl");
  auto machine = Machine::create();
  check(rt::install_unit(*machine, mosa_gen::mlists::unit(src)), "install generated mosa_pl_lists");
  auto& impl = mosa::engine_impl(*machine);
  const std::uint32_t lists_mod = impl.atoms.intern("lists");
  mosa::Predicate* app = mosa::find_pred(impl, mosa::PredKey{lists_mod, impl.atoms.intern("append"), 3});
  mosa::Predicate* mem = mosa::find_pred(impl, mosa::PredKey{lists_mod, impl.atoms.intern("member"), 2});
  mosa::Predicate* nth0 = mosa::find_pred(impl, mosa::PredKey{lists_mod, impl.atoms.intern("nth0"), 3});
  check(app != nullptr && app->native != nullptr && !app->native_prefers_heap, "lists:append/3 attached without prefers_heap");
  check(mem != nullptr && mem->native != nullptr && !mem->native_prefers_heap,
        "lists:member/2 attached without prefers_heap via arg-1 dispatch");
  check(nth0 != nullptr && nth0->native != nullptr && nth0->native_prefers_heap, "lists:nth0/3 attached with prefers_heap");
  g_gen_append_orig = app->native;
  g_gen_append_pred = app;
  hook_proc(impl, *app, g_gen_append_orig, &counted_generated_append_3);

  const std::string query = "lists:append(" + make_int_list(200) + ", [end], R), length(R, 201).";
  const auto saved_stress = impl.gc_stress;
  const auto saved_trigger = impl.gc_trigger;
  impl.gc_stress = 0;
  impl.gc_trigger = impl.gc_threshold;
  g_gen_append_entries = 0;
  check(machine->query(query).kind == mosa::StopKind::Success, "generated lists:append/3 succeeds without GC stress");
  // 201 呼び出し（長さ 200→0）が 1 起動あたり最大 65 ステップ（初回 + 64 周）で回るため ceil(201/65) == 4 回。
  check(g_gen_append_entries == 4, "generated lists:append/3 outer entries == 4 (ceil(201/65))");

  impl.gc_trigger = 0;
  g_gen_append_entries = 0;
  check(machine->query(query).kind == mosa::StopKind::Success, "generated lists:append/3 succeeds with gc_trigger == 0");
  check(g_gen_append_entries == 201, "generated lists:append/3 outer entries == 201 when gc_trigger == 0");
  impl.gc_stress = saved_stress;
  impl.gc_trigger = saved_trigger;
}

constexpr std::string_view kGuardSource =
    "ch(X, Y).\nch(Y, X).\ndet(a, 1).\ndet(b, 2).\ndet(a, 1, wrap(ok)).\n";
constinit rt::UnitTag kGuardTag{};
constexpr std::array<std::string_view, 5> kGuardAtoms{"a", "b", "wrap", "alive", "ok"};
constexpr std::array<rt::NativeCallee, 2> kGuardCalls{
    rt::NativeCallee{"user", "ch", 2},
    rt::NativeCallee{"user", "det", 2},
};
std::uint64_t g_last_frame = 0;

void guard_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  g_last_frame = frame;
  rt::proceed(m, rt::frame_cont(r, frame));
}

void det_guard_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  g_last_frame = frame;
  const Cell first = rt::deref(rt::arg(r, frame, 0));
  if (first.raw() == rt::atom_cell(r.atoms[0]).raw()) {
    if (!rt::unify(m, rt::arg(r, frame, 1), rt::small_int(1))) return rt::fail(m);
    return rt::proceed(m, rt::frame_cont(r, frame));
  }
  if (first.raw() == rt::atom_cell(r.atoms[1]).raw()) {
    if (!rt::unify(m, rt::arg(r, frame, 1), rt::small_int(2))) return rt::fail(m);
    return rt::proceed(m, rt::frame_cont(r, frame));
  }
  rt::fail(m);
}

rt::NativeEntry entry_of(std::string_view source, std::string_view name, std::uint16_t arity, rt::NativeProc proc) {
  auto machine = Machine::create();
  check(machine->load_program(source).ok, "fingerprint load");
  auto& impl = mosa::engine_impl(*machine);
  const auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern(name), arity});
  check(pred != nullptr, "fingerprint pred");
  return rt::NativeEntry{"user", name, arity, mosa::clause_fingerprint(impl.atoms, *pred), proc};
}

// テスト 2: always_pushes_choice な述語が call_goal で最初からヒープ枠を選ぶことと、
// args.size() != callee.arity の不整合手書き呼び出しでもレジスタ経路を回避して安全に動くことを検証。
void check_always_choice_prefers_heap_and_arity_guard() {
  const std::vector<rt::NativeEntry> entries{entry_of(kGuardSource, "ch", 2, &guard_proc),
                                             entry_of(kGuardSource, "det", 2, &det_guard_proc)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"guard", kGuardSource, &kGuardTag, entries, kGuardAtoms, kGuardCalls}),
        "install guard");
  auto& impl = mosa::engine_impl(*machine);
  const auto* ch = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("ch"), 2});
  const auto* det = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("det"), 2});
  check(ch != nullptr && ch->native_prefers_heap, "keyless 2-clause predicate sets native_prefers_heap");
  check(det != nullptr && !det->native_prefers_heap, "keyed deterministic predicate keeps native_prefers_heap == false");

  const rt::Regs regs = rt::regs(impl, kGuardTag);
  const std::array<Cell, 2> args2{rt::atom_cell(regs.atoms[0]), rt::small_int(1)};

  const std::size_t before_ch = impl.heap.size();
  g_last_frame = rt::kRegFrame;
  rt::call_goal(impl, regs, 0, args2, mosa::kNoFrame, 0);
  check(impl.heap.size() - before_ch == rt::kFrameHead + 2 && !impl.native_reg_active && impl.ip != rt::kRegFrame &&
            mosa::run_loop(impl).kind == mosa::StopKind::Success && g_last_frame != rt::kRegFrame,
        "prefers_heap callee allocates heap goal frame directly");
  mosa::drop_run(impl);

  const std::size_t before_det = impl.heap.size();
  g_last_frame = 0;
  rt::call_goal(impl, regs, 1, args2, mosa::kNoFrame, 0);
  check(impl.heap.size() == before_det && impl.native_reg_active && impl.ip == rt::kRegFrame &&
            mosa::run_loop(impl).kind == mosa::StopKind::Success && g_last_frame == rt::kRegFrame,
        "deterministic callee uses kRegFrame with zero heap alloc");
  mosa::drop_run(impl);
}

// args.size() (1) < callee.arity (2) の不整合呼び出しがヒープ 5 語だけを確保し、直後の隣枠の GC マークも壊さず det/1 として評価されることを検証。
void check_call_goal_under_arity_and_gc() {
  const std::vector<rt::NativeEntry> entries{entry_of(kGuardSource, "ch", 2, &guard_proc),
                                             entry_of(kGuardSource, "det", 2, &det_guard_proc)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"guard_under", kGuardSource, &kGuardTag, entries, kGuardAtoms, kGuardCalls}),
        "install guard_under");
  auto& impl = mosa::engine_impl(*machine);
  const rt::Regs regs = rt::regs(impl, kGuardTag);

  static_cast<void>(rt::alloc(impl, 16));
  const Cell live_wrap = rt::put_struct(rt::alloc(impl, 2), regs.atoms[2], std::array<Cell, 1>{rt::atom_cell(regs.atoms[3])});
  const std::array<Cell, 1> args1{rt::atom_cell(regs.atoms[0])};
  const std::size_t before_bad = impl.heap.size();
  rt::call_goal(impl, regs, 1, args1, mosa::kNoFrame, 0);
  check(impl.heap.size() - before_bad == rt::kFrameHead + 1 && !impl.native_reg_active && impl.ip != rt::kRegFrame &&
            impl.native_next == nullptr,
        "mismatched args.size() < callee.arity allocates exact frame and suppresses direct native_next");
  const auto neighbor =
      rt::resume_frame(impl, regs, &guard_proc, rt::state_of(1, 1), 0, mosa::kNoFrame, std::array<Cell, 1>{live_wrap});
  rt::push_branch(impl, neighbor, 0);
  mosa::collect_garbage(impl);
  const auto moved_neighbor = impl.stack.back().redo_goal;
  const Cell survived = rt::deref(rt::var(rt::regs(impl, kGuardTag), moved_neighbor, 0));
  check(mosa::write_term(machine->heap(), machine->operators(), survived, mosa::WriteOptions{}, {}) == "wrap(alive)",
        "adjacent Ctrl::Native frame variable survives GC compaction after under-arity call_goal");
  impl.stack.pop_back();
  g_last_frame = 999;
  const auto under = mosa::run_loop(impl);
  const std::string under_err =
      under.kind == mosa::StopKind::Exception
          ? mosa::write_term(machine->heap(), machine->operators(), under.exception, mosa::WriteOptions{}, {})
          : "";
  check(g_last_frame == 999 && under.kind == mosa::StopKind::Exception &&
            under_err.find("existence_error(procedure,det/1)") != std::string::npos,
        "under-arity call_goal raises existence_error(procedure, det/1): " + under_err);
  mosa::drop_run(impl);
}

void check_call_goal_over_arity_and_limit() {
  const std::vector<rt::NativeEntry> entries{entry_of(kGuardSource, "det", 2, &det_guard_proc)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"guard_over", kGuardSource, &kGuardTag, entries, kGuardAtoms, kGuardCalls}),
        "install guard_over");
  auto& impl = mosa::engine_impl(*machine);
  const rt::Regs regs = rt::regs(impl, kGuardTag);

  // args.size() (3) > callee.arity (2): 第 3 引数の複合項が GC でマークされ、インタプリタ節 det/3 で成功すること。
  static_cast<void>(rt::alloc(impl, 16));
  const Cell wrap_ok = rt::put_struct(rt::alloc(impl, 2), regs.atoms[2], std::array<Cell, 1>{rt::atom_cell(regs.atoms[4])});
  const std::array<Cell, 3> args3{rt::atom_cell(regs.atoms[0]), rt::small_int(1), wrap_ok};
  rt::call_goal(impl, regs, 1, args3, mosa::kNoFrame, 0);
  mosa::collect_garbage(impl);
  g_last_frame = 999;
  const auto over = mosa::run_loop(impl);
  check(g_last_frame == 999 && over.kind == mosa::StopKind::Success,
        "over-arity call_goal preserves trailing arguments across GC and dispatches to det/3");
  mosa::drop_run(impl);

  const std::vector<Cell> huge(mosa::kMaxFunctorArity + 1, rt::small_int(0));
  bool hit_limit = false;
  try {
    rt::call_goal(impl, regs, 1, huge, mosa::kNoFrame, 0);
  } catch (const mosa::ResourceLimit& err) {
    hit_limit = (std::string_view{err.what()} == "heap_limit");
  }
  check(hit_limit, "call_goal above kMaxFunctorArity throws ResourceLimit(heap_limit)");
  mosa::drop_run(impl);
}

void bind42_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  if (!rt::unify(m, rt::arg(r, frame, 1), rt::small_int(42))) return rt::fail(m);
  rt::proceed(m, rt::frame_cont(r, frame));
}

// テスト 3: レジスタ呼び出し予約直後の load_program（指令あり・指令なし再定義）で Spill 枠が truncate されず、
// 再定義後の旧 native_next も残留しないこと、および tail_budget リセットと tag == nullptr 単位の非衝突を検証。
void check_load_preserves_reg_frame_and_resets() {
  const std::vector<rt::NativeEntry> entries{entry_of(kGuardSource, "det", 2, &bind42_proc)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"load_t", kGuardSource, &kGuardTag, entries, kGuardAtoms, kGuardCalls}),
        "install load_t");
  auto& impl = mosa::engine_impl(*machine);
  const rt::Regs regs = rt::regs(impl, kGuardTag);

  // 指令付き読み込み: heap_base より下に Spill され、truncate(heap_base) 後も ip が有効で bind42_proc が走る。
  const Cell out1 = impl.heap.fresh_ref();
  rt::call_goal(impl, regs, 1, std::array<Cell, 2>{rt::atom_cell(regs.atoms[0]), out1}, mosa::kNoFrame, 0);
  check(impl.native_reg_active && impl.ip == rt::kRegFrame, "staged before directive load");
  check(machine->load_program(":- true.\n").ok, "directive load_program succeeds");
  check(!impl.native_reg_active && impl.ip != rt::kRegFrame && impl.ip < impl.heap.size() && impl.native_next == nullptr,
        "directive load spills below heap_base and clears native_next");
  check(mosa::run_loop(impl).kind == mosa::StopKind::Success && impl.heap.deref(out1).raw() == rt::small_int(42).raw(),
        "spilled reg frame survives directive load_program");
  mosa::drop_run(impl);

  // 指令なし再定義: native_next がクリアされるため旧 bind42_proc ではなく新しい節 det(a, 99) が走る。
  const Cell out2 = impl.heap.fresh_ref();
  rt::call_goal(impl, regs, 1, std::array<Cell, 2>{rt::atom_cell(regs.atoms[0]), out2}, mosa::kNoFrame, 0);
  check(machine->load_program("det(a, 99).\n").ok, "redefine load_program succeeds");
  check(!impl.native_reg_active && impl.native_next == nullptr, "plain load clears staged native_next");
  check(mosa::run_loop(impl).kind == mosa::StopKind::Success && impl.heap.deref(out2).raw() == rt::small_int(99).raw(),
        "redefined predicate runs new clause instead of stale native_next");
  mosa::drop_run(impl);

  // tail_budget リセットと tag == nullptr 単位のスロット非衝突、slot < 1023 の resume_frame 5 語維持（追加語 0）を確認。
  impl.native_regs.tail_budget = 42;
  static_cast<void>(mosa::prepare_native_regs(impl, regs.unit, 0));
  check(impl.native_regs.tail_budget == 0, "prepare_native_regs resets tail_budget");
  impl.native_regs.tail_budget = 17;
  mosa::clear_native_call(impl);
  check(impl.native_regs.tail_budget == 0, "clear_native_call resets tail_budget");
  const std::size_t before_resume = impl.heap.size();
  static_cast<void>(rt::resume_frame(impl, regs, &bind42_proc, rt::state_of(1, 1), 0, mosa::kNoFrame, {}));
  check(impl.heap.size() - before_resume == rt::kNativeVars, "units below slot 1023 allocate exact 5-word Ctrl::Native frame");
  mosa::drop_run(impl);

  const std::size_t units_before = impl.native_units.size();
  check(rt::install_unit(*machine, rt::NativeUnit{"anon1", "anon1.\n", nullptr, {}, {}, {}}), "install null-tag unit 1");
  check(rt::install_unit(*machine, rt::NativeUnit{"anon2", "anon2.\n", nullptr, {}, {}, {}}), "install null-tag unit 2");
  check(impl.native_units.size() == units_before + 2, "distinct null-tag units do not overwrite each other");
}

constexpr std::string_view kReOldSrc =
    "re_p(swap, R) :- !, re_hook, re_p(base, R).\nre_p(base, old_unit).\nre_hook.\nre_clobber :- re_leaf(ok).\nre_leaf(_).\n";
constexpr std::string_view kReNewSrc = "re_p(base, new_proc_val).\n";
constexpr std::string_view kReIcfSrc = "re_p(swap, R) :- !, re_hook, re_p(base, R).\nre_p(base, new_icf_unit).\n";
constexpr std::string_view kReDirSrc = "re_p(base, dir_proc_val).\n:- garbage_collect, catch(re_clobber, _, true).\n";
constinit rt::UnitTag kReOldTag{}, kReNewTag{}, kReIcfTag{}, kReDirTag{};
constexpr std::array<std::string_view, 4> kReOldAtoms{"old_unit", "swap", "base", "ok"};
constexpr std::array<std::string_view, 3> kReIcfAtoms{"new_icf_unit", "swap", "base"};
constexpr std::array<std::string_view, 1> kReNewAtoms{"new_proc_val"};
constexpr std::array<std::string_view, 1> kReDirAtoms{"dir_proc_val"};
constexpr std::array<rt::NativeCallee, 3> kReCalls{rt::NativeCallee{"user", "re_p", 2},
                                                   rt::NativeCallee{"user", "re_hook", 0},
                                                   rt::NativeCallee{"user", "re_leaf", 1}};
enum class ReMode { DistinctProc, SameProcIcf, DirectiveGc };
Machine* g_re_machine = nullptr;
ReMode g_re_mode = ReMode::DistinctProc;

void reattach_loop_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state);

void reattach_leaf_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  rt::proceed(m, rt::frame_cont(r, frame));
}

void reattach_clobber_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  const std::array<Cell, 1> args{rt::atom_cell(r.atoms[3])};
  rt::call_goal(m, r, 2, args, rt::frame_cont(r, frame), r.cut);
}

void reattach_new_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  if (!rt::unify(m, rt::arg(r, frame, 1), rt::atom_cell(r.atoms[0]))) return rt::fail(m);
  rt::proceed(m, rt::frame_cont(r, frame));
}

void reattach_hook_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  // runtime.hpp の手書きテスト専用再入契約に従い、再入前に継続を退避して RootScope で保護し、以後は r と frame を読まない。
  std::uint64_t cont = rt::frame_cont(r, frame);
  const mosa::RootScope roots(m, [&cont](mosa::GcVisitor& visitor) { visitor.frame(cont); });
  if (g_re_mode == ReMode::SameProcIcf) {
    const std::vector<rt::NativeEntry> entries{entry_of(kReIcfSrc, "re_p", 2, &reattach_loop_proc)};
    check(rt::install_unit(*g_re_machine, rt::NativeUnit{"re_icf", kReIcfSrc, &kReIcfTag, entries, kReIcfAtoms, kReCalls}),
          "reattach same proc on distinct unit");
  } else if (g_re_mode == ReMode::DirectiveGc) {
    const std::vector<rt::NativeEntry> entries{entry_of(kReDirSrc, "re_p", 2, &reattach_new_proc)};
    check(rt::install_unit(*g_re_machine, rt::NativeUnit{"re_dir", kReDirSrc, &kReDirTag, entries, kReDirAtoms, {}}),
          "reattach distinct proc with directive GC and native call");
  } else {
    const std::vector<rt::NativeEntry> entries{entry_of(kReNewSrc, "re_p", 2, &reattach_new_proc)};
    check(rt::install_unit(*g_re_machine, rt::NativeUnit{"re_new", kReNewSrc, &kReNewTag, entries, kReNewAtoms, {}}),
          "reattach distinct proc on distinct unit");
  }
  rt::proceed(m, cont);
}

void reattach_loop_step(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    const Cell first = rt::deref(rt::arg(r, frame, 0));
    if (first.raw() == rt::atom_cell(r.atoms[1]).raw()) {
      const auto next = rt::resume_frame(m, r, &reattach_loop_proc, rt::state_of(1, 1), r.cut, rt::frame_cont(r, frame),
                                         std::array<Cell, 1>{rt::arg(r, frame, 1)});
      return rt::call_goal(m, r, 1, {}, next, r.cut);
    }
    if (first.raw() == rt::atom_cell(r.atoms[2]).raw()) {
      if (!rt::unify(m, rt::arg(r, frame, 1), rt::atom_cell(r.atoms[0]))) return rt::fail(m);
      return rt::proceed(m, rt::frame_cont(r, frame));
    }
    return rt::fail(m);
  }
  if (state == rt::state_of(1, 1)) {
    const std::array<Cell, 2> args{rt::atom_cell(r.atoms[2]), rt::var(r, frame, 0)};
    const std::uint64_t cont = rt::heap_cont(r, frame);
    if (rt::can_tail_loop(m, r, &reattach_loop_proc, 0)) {
      rt::set_reg_arg(r, 0, args[0]);
      rt::set_reg_arg(r, 1, args[1]);
      rt::set_reg_cont(r, cont);
      return;
    }
    return rt::call_goal(m, r, 0, args, cont, rt::frame_cut(r, frame));
  }
  rt::fail(m);
}

void reattach_loop_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  r.tail_budget = rt::kTailLoopBudget;
  while (true) {
    reattach_loop_step(m, r, frame, state);
    if (!r.tail_loop) return;
    r.tail_loop = false;
    frame = rt::kRegFrame;
    state = rt::kCall;
  }
}

void run_reattach_case(ReMode mode, std::string_view expected_atom, std::string_view label) {
  auto machine = Machine::create();
  g_re_machine = machine.get();
  g_re_mode = mode;
  const std::vector<rt::NativeEntry> entries{entry_of(kReOldSrc, "re_p", 2, &reattach_loop_proc),
                                             entry_of(kReOldSrc, "re_hook", 0, &reattach_hook_proc),
                                             entry_of(kReOldSrc, "re_clobber", 0, &reattach_clobber_proc),
                                             entry_of(kReOldSrc, "re_leaf", 1, &reattach_leaf_proc)};
  check(rt::install_unit(*machine, rt::NativeUnit{"re_old", kReOldSrc, &kReOldTag, entries, kReOldAtoms, kReCalls}),
        "install initial tail-loop unit");
  auto& impl = mosa::engine_impl(*machine);
  impl.gc_stress = 0;
  impl.gc_trigger = impl.gc_threshold;
  const auto stop = machine->query("re_p(swap, X).");
  check(stop.kind == mosa::StopKind::Success && mosa::format_answer(*machine, stop) == "X = " + std::string{expected_atom},
        label);
  g_re_machine = nullptr;
}

// テスト 4: 節の途中ゴールで同名述語が別単位の関数（または ICF で同一番地だが別単位）へ再アタッチされたとき、
// 再開状態末尾の can_tail_loop が false を返して旧ループを脱出し新定義を実行することを検証。
void check_reattach_stops_stale_tail_loop() {
  run_reattach_case(ReMode::DistinctProc, "new_proc_val", "reattach to distinct proc breaks old tail loop");
  run_reattach_case(ReMode::SameProcIcf, "new_icf_unit", "reattach to same proc on distinct unit breaks old tail loop");
  run_reattach_case(ReMode::DirectiveGc, "dir_proc_val",
                    "reattach hook preserves continuation across directive GC and nested native call");
}

std::size_t count_substring(std::string_view text, std::string_view needle) {
  std::size_t count = 0;
  for (std::size_t pos = 0; (pos = text.find(needle, pos)) != std::string_view::npos; pos += needle.size()) ++count;
  return count;
}

constexpr std::string_view kDbgTailSrc = "tl_len([], A, A).\ntl_len([_|T], A, N) :- tl_len(T, [x|A], N).\n";
constinit rt::UnitTag kDbgTailTag{};
constexpr std::array<std::string_view, 2> kDbgTailAtoms{"[]", "x"};
constexpr std::array<rt::NativeCallee, 1> kDbgTailCalls{rt::NativeCallee{"user", "tl_len", 3}};
std::size_t g_dbg_tail_entries = 0;

void tl_len_3(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  ++g_dbg_tail_entries;
  r.tail_budget = rt::kTailLoopBudget;
  for (;;) {
    const Cell first = rt::deref(rt::arg(r, frame, 0));
    if (first.raw() == rt::atom_cell(r.atoms[0]).raw()) {
      if (!rt::unify(m, rt::arg(r, frame, 1), rt::arg(r, frame, 2))) return rt::fail(m);
      return rt::proceed(m, rt::frame_cont(r, frame));
    }
    if (first.tag() != mosa::Tag::Lis) return rt::fail(m);
    const Cell next_acc = rt::put_list(rt::alloc(m, 2), rt::atom_cell(r.atoms[1]), rt::arg(r, frame, 1));
    const std::array<Cell, 3> args{rt::tail(first), next_acc, rt::arg(r, frame, 2)};
    const std::uint64_t cont = rt::frame_cont(r, frame);
    if (rt::can_tail_loop(m, r, &tl_len_3, 0)) {
      rt::set_reg_arg(r, 0, args[0]);
      rt::set_reg_arg(r, 1, args[1]);
      rt::set_reg_arg(r, 2, args[2]);
      rt::set_reg_cont(r, cont);
      r.tail_loop = false;
      frame = rt::kRegFrame;
      continue;
    }
    return rt::call_goal(m, r, 0, args, cont, r.cut);
  }
}

// テスト 5 (PB-I01): 自己末尾ループがデバッガ有効時に can_tail_loop から脱出した後、
// rt::call_goal が native_next 短絡をせずに再帰各段の 4 ポート箱を開くことを検証。
void check_tail_loop_yields_to_debugger_boxes() {
  const std::vector<rt::NativeEntry> entries{entry_of(kDbgTailSrc, "tl_len", 3, &tl_len_3)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"dbg_tail", kDbgTailSrc, &kDbgTailTag, entries, kDbgTailAtoms, kDbgTailCalls}),
        "install dbg_tail unit");
  auto& impl = mosa::engine_impl(*machine);
  impl.message_lang = mosa::MessageLanguage::En;
  std::string ports;
  mosa::DebugConsole console;
  console.write = [&ports](std::string_view text) { ports += text; };
  console.read_line = [](std::string& line) {
    line = "c\n";
    return true;
  };
  impl.debug.console = std::move(console);

  const auto saved_stress = impl.gc_stress;
  const auto saved_trigger = impl.gc_trigger;
  impl.gc_stress = 0;
  impl.gc_trigger = impl.gc_threshold;
  g_dbg_tail_entries = 0;
  const auto ok_loop = machine->query("(tl_len([a, b], [], N), N == [x, x]).");
  check(ok_loop.kind == mosa::StopKind::Success && mosa::format_answer(*machine, ok_loop) == "N = [x,x]",
        "untraced tl_len with true continuation succeeds");
  check(g_dbg_tail_entries == 1, "untraced tl_len stays in self-tail loop (entries == 1)");
  g_dbg_tail_entries = 0;
  const auto fail_loop = machine->query("(tl_len([a, b], [], N), N == [x]).");
  check(fail_loop.kind == mosa::StopKind::Failure && g_dbg_tail_entries == 1,
        "untraced tl_len keeps false continuation across self-tail loop");
  impl.gc_stress = saved_stress;
  impl.gc_trigger = saved_trigger;

  ports.clear();
  g_dbg_tail_entries = 0;
  const auto stop = machine->query("(trace, tl_len([a, b], [], N), N == [x, x]).");
  check(stop.kind == mosa::StopKind::Success && mosa::format_answer(*machine, stop) == "N = [x,x]",
        "traced tl_len succeeds with expected answer");
  check(g_dbg_tail_entries == 0, "traced tl_len bypasses native to IR (M-10)");
  check(count_substring(ports, "tl_len(") >= 6 && ports.find("tl_len([b]") != std::string::npos &&
            ports.find("tl_len([]") != std::string::npos,
        "traced tl_len emits Call/Exit boxes for every recursive step: " + ports);
  // 実行途中で debug_on が立った場合の脱出ガード（can_tail_loop == false、native_next == nullptr）も直接確かめる。
  rt::Regs regs = rt::regs(impl, kDbgTailTag);
  regs.tail_budget = rt::kTailLoopBudget;
  impl.debug_on = true;
  check(!rt::can_tail_loop(impl, regs, &tl_len_3, 0), "can_tail_loop returns false when debug_on");
  const std::array<Cell, 3> call_args{impl.heap.atom(impl.atoms.intern("[]")),
                                      impl.heap.atom(impl.atoms.intern("[]")), impl.heap.fresh_ref()};
  rt::call_goal(impl, regs, 0, call_args, mosa::kNoFrame, 0);
  check(impl.native_next == nullptr && !impl.native_reg_active, "call_goal disables direct native_next when debug_on");
  impl.debug_on = false;
  mosa::drop_run(impl);
}

}  // namespace

int main() {
  check_generated_lists_tail_loop();
  check_always_choice_prefers_heap_and_arity_guard();
  check_call_goal_under_arity_and_gc();
  check_call_goal_over_arity_and_limit();
  check_load_preserves_reg_frame_and_resets();
  check_reattach_stops_stale_tail_loop();
  check_tail_loop_yields_to_debugger_boxes();
  return mosa_test::failures() == 0 ? 0 : 1;
}
