// ADR 0031（Phase B）のコード生成実動作・prefers_heap・アリティ防衛検査の単体テスト。
// ビルド時に mosac が lib/lists.pl から生成した mosa_pl_lists の関数を直接動かし、
// 有界自己末尾ループの外側エントリ回数、always_pushes_choice によるヒープ枠選択、call_goal のアリティ防衛を検証する。

#include "harness.hpp"

#include "machine/internal.hpp"
#include "mosa/machine.hpp"
#include "mosa/runtime.hpp"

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
// あわせて鍵なし 2 節の lists:member/2 が always_pushes_choice により native_prefers_heap == true になることも確認する。
void check_generated_lists_tail_loop() {
  const std::string src = read_text(std::filesystem::path{MOSA_SOURCE_DIR} / "lib" / "lists.pl");
  check(!src.empty(), "read lib/lists.pl");
  auto machine = Machine::create();
  check(rt::install_unit(*machine, mosa_gen::mlists::unit(src)), "install generated mosa_pl_lists");
  auto& impl = mosa::engine_impl(*machine);
  const std::uint32_t lists_mod = impl.atoms.intern("lists");
  mosa::Predicate* app = mosa::find_pred(impl, mosa::PredKey{lists_mod, impl.atoms.intern("append"), 3});
  mosa::Predicate* mem = mosa::find_pred(impl, mosa::PredKey{lists_mod, impl.atoms.intern("member"), 2});
  check(app != nullptr && app->native != nullptr && !app->native_prefers_heap, "lists:append/3 attached without prefers_heap");
  check(mem != nullptr && mem->native != nullptr && mem->native_prefers_heap, "lists:member/2 attached with prefers_heap");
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

constexpr std::string_view kGuardSource = "ch(X, 1).\nch(X, 2).\ndet(a, 1).\ndet(b, 2).\n";
constinit rt::UnitTag kGuardTag{};
constexpr std::array<std::string_view, 2> kGuardAtoms{"a", "b"};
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
                                             entry_of(kGuardSource, "det", 2, &guard_proc)};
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

  // args.size() (1) != callee.arity (2) の不整合呼び出しはレジスタ経路を回避しヒープ枠へ落とす。
  const std::array<Cell, 1> args1{rt::atom_cell(regs.atoms[0])};
  const std::size_t before_bad = impl.heap.size();
  rt::call_goal(impl, regs, 1, args1, mosa::kNoFrame, 0);
  check(impl.heap.size() - before_bad == rt::kFrameHead + 1 && !impl.native_reg_active && impl.ip != rt::kRegFrame,
        "mismatched args.size() != callee.arity avoids register path");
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

constexpr std::string_view kIcfSource = "icf_p(1).\nicf_p(2).\nicf_q(1).\nicf_q(2).\n";
constinit rt::UnitTag kIcfTag{};
constexpr std::array<std::uint32_t, 1> kIcfAlt{rt::state_of(2, 0)};

void shared_icf_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    frame = rt::push_alternative(m, r, frame, &shared_icf_proc, kIcfAlt);
    if (!rt::unify(m, rt::arg(r, frame, 0), rt::small_int(1))) return rt::fail(m);
    return rt::proceed(m, rt::frame_cont(r, frame));
  }
  if (state == rt::state_of(2, 0)) {
    if (!rt::unify(m, rt::arg(r, frame, 0), rt::small_int(2))) return rt::fail(m);
    return rt::proceed(m, rt::frame_cont(r, frame));
  }
  rt::fail(m);
}

// テスト 4: 同一単位の 2 述語がリンカ ICF 等で同じ NativeProc 番地を共有しても、選択点に刻印された定義先 PredKey で
// 識別され、他述語の detach_native が別述語の選択点を誤って記録・上書きしないことを検証。
void check_icf_same_proc_detach_isolation() {
  const std::vector<rt::NativeEntry> entries{entry_of(kIcfSource, "icf_p", 1, &shared_icf_proc),
                                             entry_of(kIcfSource, "icf_q", 1, &shared_icf_proc)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"icf", kIcfSource, &kIcfTag, entries, {}, {}}), "install icf");
  auto& impl = mosa::engine_impl(*machine);
  const std::uint32_t p_atom = impl.atoms.intern("icf_p");
  const std::uint32_t q_atom = impl.atoms.intern("icf_q");
  mosa::Predicate* pred_p = mosa::find_pred(impl, mosa::PredKey{impl.user_module, p_atom, 1});
  mosa::Predicate* pred_q = mosa::find_pred(impl, mosa::PredKey{impl.user_module, q_atom, 1});
  check(pred_p != nullptr && pred_q != nullptr && pred_p->native == pred_q->native, "icf_p and icf_q share NativeProc");

  check(machine->query("icf_p(X).").kind == mosa::StopKind::Success, "icf_p first solution leaves choice point");
  // stack[0] は start_goal の Pick::Cleanup、stack[1] が icf_p/1 の Pick::Native 選択点。
  check(impl.stack.size() == 2 && impl.stack[1].pick == mosa::Pick::Native &&
            impl.stack[1].pred_module == impl.user_module && impl.stack[1].pred_name == p_atom &&
            impl.stack[1].pred_arity == 1 && impl.stack[1].cursor == mosa::kNoClause,
        "choice point stamped with resolved PredKey icf_p/1");

  mosa::detach_native(impl, *pred_q);
  check(impl.scan_log.empty() && impl.stack[1].cursor == mosa::kNoClause && impl.stack[1].pred_name == p_atom,
        "detaching icf_q/1 does not touch icf_p/1 choice point despite identical proc");

  mosa::detach_native(impl, *pred_p);
  check(impl.scan_log.size() == 1 && impl.stack[1].cursor != mosa::kNoClause && impl.stack[1].pred_name == p_atom,
        "detaching icf_p/1 records scan on its own choice point");
  mosa::drop_run(impl);
}

constexpr std::string_view kReOldSrc = "re_p(swap, R) :- !, re_hook, re_p(base, R).\nre_p(base, old_unit).\nre_hook.\n";
constexpr std::string_view kReNewSrc = "re_p(base, new_proc_val).\n";
constexpr std::string_view kReIcfSrc = "re_p(swap, R) :- !, re_hook, re_p(base, R).\nre_p(base, new_icf_unit).\n";
constinit rt::UnitTag kReOldTag{}, kReNewTag{}, kReIcfTag{};
constexpr std::array<std::string_view, 3> kReOldAtoms{"old_unit", "swap", "base"};
constexpr std::array<std::string_view, 3> kReIcfAtoms{"new_icf_unit", "swap", "base"};
constexpr std::array<std::string_view, 1> kReNewAtoms{"new_proc_val"};
constexpr std::array<rt::NativeCallee, 2> kReCalls{rt::NativeCallee{"user", "re_p", 2},
                                                   rt::NativeCallee{"user", "re_hook", 0}};
Machine* g_re_machine = nullptr;
bool g_re_use_icf = false;

void reattach_loop_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state);

void reattach_new_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  if (!rt::unify(m, rt::arg(r, frame, 1), rt::atom_cell(r.atoms[0]))) return rt::fail(m);
  rt::proceed(m, rt::frame_cont(r, frame));
}

void reattach_hook_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  if (g_re_use_icf) {
    const std::vector<rt::NativeEntry> entries{entry_of(kReIcfSrc, "re_p", 2, &reattach_loop_proc)};
    check(rt::install_unit(*g_re_machine, rt::NativeUnit{"re_icf", kReIcfSrc, &kReIcfTag, entries, kReIcfAtoms, kReCalls}),
          "reattach same proc on distinct unit");
  } else {
    const std::vector<rt::NativeEntry> entries{entry_of(kReNewSrc, "re_p", 2, &reattach_new_proc)};
    check(rt::install_unit(*g_re_machine, rt::NativeUnit{"re_new", kReNewSrc, &kReNewTag, entries, kReNewAtoms, {}}),
          "reattach distinct proc on distinct unit");
  }
  rt::proceed(m, rt::frame_cont(r, frame));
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

void run_reattach_case(bool use_icf, std::string_view expected_atom, std::string_view label) {
  auto machine = Machine::create();
  g_re_machine = machine.get();
  g_re_use_icf = use_icf;
  const std::vector<rt::NativeEntry> entries{entry_of(kReOldSrc, "re_p", 2, &reattach_loop_proc),
                                             entry_of(kReOldSrc, "re_hook", 0, &reattach_hook_proc)};
  check(rt::install_unit(*machine, rt::NativeUnit{"re_old", kReOldSrc, &kReOldTag, entries, kReOldAtoms, kReCalls}),
        "install initial tail-loop unit");
  auto& impl = mosa::engine_impl(*machine);
  impl.gc_stress = 0;
  impl.gc_trigger = impl.gc_threshold;
  check(machine->query("re_p(swap, " + std::string{expected_atom} + ").").kind == mosa::StopKind::Success, label);
  g_re_machine = nullptr;
}

// テスト 5: 節の途中ゴールで同名述語が別単位の関数（または ICF で同一番地だが別単位）へ再アタッチされたとき、
// 再開状態末尾の can_tail_loop が false を返して旧ループを脱出し新定義を実行することを検証。
void check_reattach_stops_stale_tail_loop() {
  run_reattach_case(false, "new_proc_val", "reattach to distinct proc breaks old tail loop");
  run_reattach_case(true, "new_icf_unit", "reattach to same proc on distinct unit breaks old tail loop");
}

constexpr std::string_view kRbLibSrc =
    ":- module(rb_ghost_mod, [rb_ghost/1]).\nrb_ghost(alive).\nuser:rb_user_ghost(alive).\n";
constexpr std::string_view kRbCallerSrc = "rb_call_ghost(X) :- rb_user_ghost(X).\n";
constinit rt::UnitTag kRbLibTag{}, kRbCallerTag{};
constexpr std::array<std::string_view, 1> kRbLibAtoms{"alive"};
constexpr std::array<rt::NativeCallee, 2> kRbCallerCalls{rt::NativeCallee{"user", "rb_user_ghost", 1},
                                                         rt::NativeCallee{"rb_ghost_mod", "rb_ghost", 1}};

void rb_ghost_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  if (!rt::unify(m, rt::arg(r, frame, 0), rt::atom_cell(r.atoms[0]))) return rt::fail(m);
  rt::proceed(m, rt::frame_cont(r, frame));
}

void rb_caller_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  const std::array<Cell, 1> args{rt::arg(r, frame, 0)};
  rt::call_goal(m, r, 0, args, rt::frame_cont(r, frame), r.cut);
}

// テスト 6: 同梱ライブラリの attach_bundled_library 後にインポート誤りや後続構文エラーで読み込みが失敗し
// rollback_preds で新規作成述語が消去されたとき、他単位の NativeCall にダングリング proc/unit が残留せず
// インタプリタと同じ existence_error になることを検証。
void check_failed_bundled_load_detaches_erased_preds() {
  auto scratch = Machine::create();
  check(scratch->load_program(kRbLibSrc).ok, "scratch load rb_ghost_lib");
  auto& s_impl = mosa::engine_impl(*scratch);
  const auto mod_id = s_impl.atoms.intern("rb_ghost_mod");
  const auto* ghost_pred = mosa::find_pred(s_impl, mosa::PredKey{mod_id, s_impl.atoms.intern("rb_ghost"), 1});
  const auto* user_ghost = mosa::find_pred(s_impl, mosa::PredKey{s_impl.user_module, s_impl.atoms.intern("rb_user_ghost"), 1});
  check(ghost_pred != nullptr && user_ghost != nullptr, "rb_ghost/1 and user:rb_user_ghost/1 found in scratch");
  static const std::array<rt::NativeEntry, 2> lib_entries{
      rt::NativeEntry{"rb_ghost_mod", "rb_ghost", 1, mosa::clause_fingerprint(s_impl.atoms, *ghost_pred), &rb_ghost_proc},
      rt::NativeEntry{"user", "rb_user_ghost", 1, mosa::clause_fingerprint(s_impl.atoms, *user_ghost), &rb_ghost_proc}};
  rt::bundle_library("rb_ghost_lib", rt::NativeUnit{"library(rb_ghost_lib)", kRbLibSrc, &kRbLibTag, lib_entries, kRbLibAtoms, {}});

  const std::vector<rt::NativeEntry> caller_entries{entry_of(kRbCallerSrc, "rb_call_ghost", 1, &rb_caller_proc)};
  constexpr std::array<std::pair<std::string_view, bool>, 2> kBadLoads{{
      {":- use_module(library(rb_ghost_lib), [no_such/1]).\n", true},
      {":- use_module(library(rb_ghost_lib), []).\nbroken(.\n", false},
  }};
  for (const auto& [bad_load, import_fails] : kBadLoads) {
    auto native = Machine::create();
    check(rt::install_unit(*native, rt::NativeUnit{"rb_caller", kRbCallerSrc, &kRbCallerTag, caller_entries, {}, kRbCallerCalls}),
          "install rb_caller");
    auto interp = Machine::create();
    check(interp->load_program(kRbCallerSrc).ok, "interp load rb_caller");

    check(!native->load_program(bad_load).ok && !interp->load_program(bad_load).ok, "bundled load fails as expected");
    auto& impl = mosa::engine_impl(*native);
    if (import_fails) {
      check(impl.native_units.size() == 1, "import-list failure allocates no bundled UnitState slot");
    }
    check(mosa::find_module(impl, impl.atoms.intern("rb_ghost_mod")) == nullptr, "rolled-back module removed");
    check(impl.native_units[0].calls[0].proc == nullptr && impl.native_units[0].calls[0].unit == nullptr &&
              impl.native_units[0].calls[1].proc == nullptr && impl.native_units[0].calls[1].unit == nullptr,
          "rolled-back bundled predicates detached from all caller NativeCalls");

    const auto n_stop = native->query("catch(rb_call_ghost(X), error(Formal, _), true).");
    const auto i_stop = interp->query("catch(rb_call_ghost(X), error(Formal, _), true).");
    check(n_stop.kind == mosa::StopKind::Success && i_stop.kind == mosa::StopKind::Success &&
              mosa::format_answer(*native, n_stop) == mosa::format_answer(*interp, i_stop),
          "calling rolled-back bundled predicate matches interpreter existence_error");
    check(native->load_program(":- use_module(library(rb_ghost_lib)).\n").ok &&
              native->query("rb_call_ghost(alive).").kind == mosa::StopKind::Success,
          "subsequent valid use_module reattaches bundled library cleanly");
  }
}

constexpr std::string_view kInstSafeSrc =
    "inst_leaf(ok) :- true.\ninst_p(a, X) :- inst_leaf(X).\ninst_p(X, Y) :- X = b, inst_leaf(Y).\n";
constinit rt::UnitTag kInstSafeTag{};
constexpr std::array<std::string_view, 3> kInstSafeAtoms{"ok", "a", "b"};
constexpr std::array<std::string_view, 1> kInstBadAtoms{"corrupted"};
constexpr std::array<rt::NativeCallee, 2> kInstSafeCalls{rt::NativeCallee{"user", "inst_leaf", 1},
                                                         rt::NativeCallee{"user", "true", 0}};
std::size_t g_inst_leaf_resumes = 0;

void inst_leaf_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    // 節入口のカット境界は r.cut（callee_cut）。継続枠へ保存して true/0 経由で再開枠の frame_cut を検証する。
    const std::array<Cell, 2> vars{rt::arg(r, frame, 0), rt::small_int(static_cast<std::int64_t>(r.cut))};
    const auto next = rt::resume_frame(m, r, &inst_leaf_proc, rt::state_of(1, 1), r.cut, rt::frame_cont(r, frame), vars);
    return rt::call_goal(m, r, 1, {}, next, r.cut);
  }
  if (state == rt::state_of(1, 1)) {
    ++g_inst_leaf_resumes;
    const auto saved_cut = static_cast<std::uint64_t>(rt::small_value(rt::var(r, frame, 1)));
    if (rt::frame_cut(r, frame) != saved_cut) return rt::fail(m);
    if (!rt::unify(m, rt::var(r, frame, 0), rt::atom_cell(r.atoms[0]))) return rt::fail(m);
    return rt::proceed(m, rt::heap_cont(r, frame));
  }
  rt::fail(m);
}

void inst_p_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  static constexpr std::array<std::uint32_t, 1> kAlt{rt::state_of(2, 0)};
  if (state == rt::kCall) {
    frame = rt::push_alternative(m, r, frame, &inst_p_proc, kAlt);
    if (!rt::unify(m, rt::arg(r, frame, 0), rt::atom_cell(r.atoms[1]))) return rt::fail(m);
    return rt::call_goal(m, r, 0, std::array<Cell, 1>{rt::arg(r, frame, 1)}, rt::frame_cont(r, frame), r.cut);
  }
  if (state == rt::state_of(2, 0)) {
    if (!rt::unify(m, rt::arg(r, frame, 0), rt::atom_cell(r.atoms[2]))) return rt::fail(m);
    return rt::call_goal(m, r, 0, std::array<Cell, 1>{rt::arg(r, frame, 1)}, rt::frame_cont(r, frame), r.cut);
  }
  rt::fail(m);
}

// テスト 7: install_unit の load_unit が失敗（開いた選択点下の predicate_running や構文エラー）したとき、
// 既存 UnitTag の UnitState を上書き破壊せず、tag == nullptr でも空スロットをリークしないこと、
// ならびに kRegFrame 経路とデバッガ有効時のヒープゴール枠経路の双方で Ctrl::Native 再開枠の rt::frame_cut が
// callee の r.cut と一致することを検証。
void check_failed_install_unit_and_resume_frame_cut() {
  const std::vector<rt::NativeEntry> entries{entry_of(kInstSafeSrc, "inst_leaf", 1, &inst_leaf_proc),
                                             entry_of(kInstSafeSrc, "inst_p", 2, &inst_p_proc)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"inst_ok", kInstSafeSrc, &kInstSafeTag, entries, kInstSafeAtoms, kInstSafeCalls}),
        "install initial inst_ok unit");
  auto& impl = mosa::engine_impl(*machine);
  g_inst_leaf_resumes = 0;

  // inst_leaf/1 は !prefers_heap なので inst_p_proc から kRegFrame で呼ばれ、再開枠で frame_cut == callee_cut を検証する。
  const auto first = machine->query("inst_p(K, V).");
  check(first.kind == mosa::StopKind::Success && first.more && mosa::format_answer(*machine, first) == "K = a, V = ok",
        "first solution succeeds and verifies resume frame_cut on kRegFrame path");

  // 開いた選択点の下で同一 UnitTag の再 install_unit（predicate_running で失敗）と構文エラー install_unit を呼ぶ。
  check(!rt::install_unit(*machine, rt::NativeUnit{"inst_run", "inst_p(c, no).\n", &kInstSafeTag, {}, kInstBadAtoms, {}}),
        "re-install under open choice point fails");
  check(!rt::install_unit(*machine, rt::NativeUnit{"inst_syn", "broken(.\n", &kInstSafeTag, {}, kInstBadAtoms, {}}),
        "re-install with syntax error fails");
  check(impl.native_units[0].calls.size() == 2 && impl.native_units[0].calls[0].proc == &inst_leaf_proc &&
            impl.native_units[0].atoms.size() == 3,
        "failed install_unit does not overwrite existing UnitState");

  const std::size_t units_before = impl.native_units.size();
  const std::size_t ptrs_before = impl.native_unit_ptrs.size();
  check(!rt::install_unit(*machine, rt::NativeUnit{"anon_bad", "broken(.\n", nullptr, {}, {}, {}}),
        "null-tag install_unit with syntax error fails");
  check(impl.native_units.size() == units_before && impl.native_unit_ptrs.size() == ptrs_before,
        "failed null-tag install_unit leaks no unit slot");

  const auto second = machine->next();
  check(second.kind == mosa::StopKind::Success && !second.more && mosa::format_answer(*machine, second) == "K = b, V = ok",
        "open choice point continues cleanly with intact UnitState and resume frame_cut");

  // デバッガ有効時（Leap・スパイなし）はヒープゴール枠経路を通る。同じ inst_p(K, V) が同じ 2 解を返すこと。
  impl.debug.console.emplace();
  impl.debug_on = true;
  impl.debug.mode = mosa::DebugMode::Leap;
  const auto heap1 = machine->query("inst_p(K, V).");
  const std::string heap1_s = mosa::format_answer(*machine, heap1);
  const auto heap2 = machine->next();
  const std::string heap2_s = mosa::format_answer(*machine, heap2);
  impl.debug_on = false;
  impl.debug.console.reset();
  check(heap1.kind == mosa::StopKind::Success && heap1.more && heap1_s == "K = a, V = ok" &&
            heap2.kind == mosa::StopKind::Success && !heap2.more && heap2_s == "K = b, V = ok" &&
            g_inst_leaf_resumes == 4,
        "heap goal frame path returns same two solutions and verifies resume frame_cut");
}

constexpr std::string_view kIcfOverASrc =
    ":- module(icf_over_a, []).\nov_icf(resume, wrap(from_a)) :- garbage_collect.\nov_icf(branch, wrap(from_a)).\n";
constexpr std::string_view kIcfOverBSrc =
    ":- module(icf_over_b, []).\nov_icf(resume, wrap(from_b)) :- garbage_collect.\nov_icf(branch, wrap(from_b)).\n";
constinit rt::UnitTag kIcfOverATag{}, kIcfOverBTag{};
constexpr std::array<std::string_view, 4> kIcfOverAAtoms{"from_a", "wrap", "resume", "branch"};
constexpr std::array<std::string_view, 4> kIcfOverBAtoms{"from_b", "wrap", "resume", "branch"};
constexpr std::array<rt::NativeCallee, 1> kIcfOverACalls{rt::NativeCallee{"icf_over_a", "garbage_collect", 0}};
constexpr std::array<rt::NativeCallee, 1> kIcfOverBCalls{rt::NativeCallee{"icf_over_b", "garbage_collect", 0}};

std::size_t g_ov_icf_resumes = 0;

// 異モジュールの slot >= 1023 単位間で機械語が一致しリンカ ICF で同一番地に畳み込まれた状態を模擬する共有関数。
void shared_overflow_icf_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    // スライドコンパクションで継続枠が実際に手前へ移動するよう、先に未参照の死んだ語を確保する。
    static_cast<void>(rt::alloc(m, 32));
    const Cell mode = rt::deref(rt::arg(r, frame, 0));
    const Cell out = rt::arg(r, frame, 1);
    const Cell payload = rt::atom_cell(r.atoms[0]);
    if (mode.raw() == rt::atom_cell(r.atoms[2]).raw()) {
      const auto next = rt::resume_frame(m, r, &shared_overflow_icf_proc, rt::state_of(1, 1), r.cut,
                                         rt::frame_cont(r, frame), std::array<Cell, 2>{out, payload});
      return rt::call_goal(m, r, 0, {}, next, r.cut);
    }
    if (mode.raw() == rt::atom_cell(r.atoms[3]).raw()) {
      const auto br = rt::resume_frame(m, r, &shared_overflow_icf_proc, rt::state_of(2, 1), r.cut,
                                       rt::frame_cont(r, frame), std::array<Cell, 2>{out, payload});
      rt::push_branch(m, br, r.cut);
      return rt::fail(m);
    }
    return rt::fail(m);
  }
  if (state == rt::state_of(1, 1) || state == rt::state_of(2, 1)) {
    ++g_ov_icf_resumes;
    // 再開時の r.unit（r.atoms[0]）が呼び出し時に保存した payload と一致し、wrap(<unit_atom>) を正しく構築できること。
    if (rt::var(r, frame, 1).raw() != rt::atom_cell(r.atoms[0]).raw()) return rt::fail(m);
    const Cell wrapped = rt::put_struct(rt::alloc(m, 2), r.atoms[1], std::array<Cell, 1>{rt::atom_cell(r.atoms[0])});
    if (!rt::unify(m, rt::var(r, frame, 0), wrapped)) return rt::fail(m);
    return rt::proceed(m, rt::heap_cont(r, frame));
  }
  rt::fail(m);
}

rt::NativeEntry module_entry_of(std::string_view source, std::string_view mod, std::string_view name,
                                std::uint16_t arity, rt::NativeProc proc) {
  auto scratch = Machine::create();
  check(scratch->load_program(source).ok, "module fingerprint load");
  auto& impl = mosa::engine_impl(*scratch);
  const auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.atoms.intern(mod), impl.atoms.intern(name), arity});
  check(pred != nullptr, "module fingerprint pred");
  return rt::NativeEntry{mod, name, arity, mosa::clause_fingerprint(impl.atoms, *pred), proc};
}

// テスト 8: slot >= 1023 の複数翻訳単位がリンカ ICF で同一の NativeProc 番地を共有しても、Ctrl::Native 末尾の
// 拡張単位スロット語（GC Raw 語）によりスライド GC 後・push_branch 再試行時も混線なく各単位へ解決されることを検証。
void check_overflow_unit_icf_and_gc_compaction() {
  auto machine = Machine::create();
  std::array<rt::UnitTag, 1030> pad_tags{};
  for (rt::UnitTag& tag : pad_tags) {
    check(rt::install_unit(*machine, rt::NativeUnit{"pad", "", &tag, {}, {}, {}}), "install pad unit");
  }
  const std::vector<rt::NativeEntry> entries_a{
      module_entry_of(kIcfOverASrc, "icf_over_a", "ov_icf", 2, &shared_overflow_icf_proc)};
  const std::vector<rt::NativeEntry> entries_b{
      module_entry_of(kIcfOverBSrc, "icf_over_b", "ov_icf", 2, &shared_overflow_icf_proc)};
  check(rt::install_unit(*machine, rt::NativeUnit{"icf_a", kIcfOverASrc, &kIcfOverATag, entries_a, kIcfOverAAtoms, kIcfOverACalls}),
        "install 1031st unit A");
  check(rt::install_unit(*machine, rt::NativeUnit{"icf_b", kIcfOverBSrc, &kIcfOverBTag, entries_b, kIcfOverBAtoms, kIcfOverBCalls}),
        "install 1032nd unit B sharing proc");

  g_ov_icf_resumes = 0;
  const auto a_res = machine->query("icf_over_a:ov_icf(resume, X).");
  check(a_res.kind == mosa::StopKind::Success && mosa::format_answer(*machine, a_res) == "X = wrap(from_a)",
        "unit A (>1023) resolves its own UnitState across GC despite ICF");
  const auto a_br = machine->query("icf_over_a:ov_icf(branch, X).");
  check(a_br.kind == mosa::StopKind::Success && mosa::format_answer(*machine, a_br) == "X = wrap(from_a)",
        "unit A (>1023) push_branch resolves its own UnitState despite ICF");
  const auto b_res = machine->query("icf_over_b:ov_icf(resume, X).");
  check(b_res.kind == mosa::StopKind::Success && mosa::format_answer(*machine, b_res) == "X = wrap(from_b)",
        "unit B (>1023) resolves its own UnitState across GC despite ICF");
  const auto b_br = machine->query("icf_over_b:ov_icf(branch, X).");
  check(b_br.kind == mosa::StopKind::Success && mosa::format_answer(*machine, b_br) == "X = wrap(from_b)",
        "unit B (>1023) push_branch resolves its own UnitState despite ICF");
  check(g_ov_icf_resumes == 4, "all 4 overflow ICF continuations ran natively");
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

// テスト 9 (PB-I01): 自己末尾ループがデバッガ有効時に can_tail_loop から脱出した後、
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
  check(g_dbg_tail_entries == 3, "tl_len exited tail loop on every recursive call under trace");
  check(count_substring(ports, "tl_len(") >= 6 && ports.find("tl_len([b]") != std::string::npos &&
            ports.find("tl_len([]") != std::string::npos,
        "traced tl_len emits Call/Exit boxes for every recursive step: " + ports);
}

constexpr std::string_view kReinstU1Src =
    "ri_keep(X) :- ri_leaf(X).\nri_keep(X) :- ri_leaf2(X).\nri_leaf(u1_first).\nri_leaf2(u1_second).\n";
constexpr std::string_view kReinstU2Src = "ri_fresh(u2_only).\n";
constinit rt::UnitTag kReinstTag{};
constexpr std::array<std::string_view, 4> kReinstU1Atoms{"pad0", "pad1", "u1_first", "u1_second"};
constexpr std::array<std::string_view, 1> kReinstU2Atoms{"u2_only"};
constexpr std::array<rt::NativeCallee, 2> kReinstU1Calls{rt::NativeCallee{"user", "ri_leaf", 1},
                                                         rt::NativeCallee{"user", "ri_leaf2", 1}};

template <std::size_t AtomIndex>
void ri_atom_leaf(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  if (!rt::unify(m, rt::arg(r, frame, 0), rt::atom_cell(r.atoms[AtomIndex]))) return rt::fail(m);
  rt::proceed(m, rt::frame_cont(r, frame));
}

void ri_keep_1(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  static constexpr std::array<std::uint32_t, 1> kAlt{rt::state_of(2, 0)};
  if (state == rt::kCall) {
    frame = rt::push_alternative(m, r, frame, &ri_keep_1, kAlt);
    return rt::call_goal(m, r, 0, std::array<Cell, 1>{rt::arg(r, frame, 0)}, rt::frame_cont(r, frame), r.cut);
  }
  if (state == rt::state_of(2, 0)) {
    return rt::call_goal(m, r, 1, std::array<Cell, 1>{rt::arg(r, frame, 0)}, rt::frame_cont(r, frame), r.cut);
  }
  rt::fail(m);
}

// テスト 10 (PB-I02): 開いた Pick::Native 選択点が生存中の同一 UnitTag* へ別単位を再登録しても、
// 旧 UnitState が上書きされず選択点再開と未上書き述語が安全に動き、rt::regs は最新単位を返すことを検証。
void check_reinstall_same_unit_tag_preserves_live_state() {
  const std::vector<rt::NativeEntry> u1_entries{
      entry_of(kReinstU1Src, "ri_keep", 1, &ri_keep_1),
      entry_of(kReinstU1Src, "ri_leaf", 1, &ri_atom_leaf<2>),
      entry_of(kReinstU1Src, "ri_leaf2", 1, &ri_atom_leaf<3>)};
  const std::vector<rt::NativeEntry> u2_entries{entry_of(kReinstU2Src, "ri_fresh", 1, &ri_atom_leaf<0>)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"ri_u1", kReinstU1Src, &kReinstTag, u1_entries, kReinstU1Atoms, kReinstU1Calls}),
        "install U1 with shared UnitTag");
  const auto first = machine->query("ri_keep(X).");
  check(first.kind == mosa::StopKind::Success && first.more && mosa::format_answer(*machine, first) == "X = u1_first",
        "U1 first solution leaves open Pick::Native choice point");
  check(rt::install_unit(*machine, rt::NativeUnit{"ri_u2", kReinstU2Src, &kReinstTag, u2_entries, kReinstU2Atoms, {}}),
        "re-install U2 under same UnitTag succeeds");
  auto& impl = mosa::engine_impl(*machine);
  check(rt::regs(impl, kReinstTag).atoms[0] == impl.atoms.intern("u2_only"), "rt::regs resolves latest U2 registration");
  const auto second = machine->next();
  check(second.kind == mosa::StopKind::Success && !second.more && mosa::format_answer(*machine, second) == "X = u1_second",
        "open U1 choice point safely resumes via preserved UnitState");
  const auto again = machine->query("ri_keep(X).");
  const std::string again_s = mosa::format_answer(*machine, again);
  const auto again2 = machine->next();
  const std::string again2_s = mosa::format_answer(*machine, again2);
  const auto fresh = machine->query("ri_fresh(Y).");
  const std::string fresh_s = mosa::format_answer(*machine, fresh);
  check(again.kind == mosa::StopKind::Success && again_s == "X = u1_first" &&
            again2.kind == mosa::StopKind::Success && again2_s == "X = u1_second" &&
            fresh.kind == mosa::StopKind::Success && fresh_s == "Y = u2_only",
        "both preserved U1 predicates and latest U2 predicate work after re-install");
}

}  // namespace

int main() {
  check_generated_lists_tail_loop();
  check_always_choice_prefers_heap_and_arity_guard();
  check_load_preserves_reg_frame_and_resets();
  check_icf_same_proc_detach_isolation();
  check_reattach_stops_stale_tail_loop();
  check_failed_bundled_load_detaches_erased_preds();
  check_failed_install_unit_and_resume_frame_cut();
  check_overflow_unit_icf_and_gc_compaction();
  check_tail_loop_yields_to_debugger_boxes();
  check_reinstall_same_unit_tag_preserves_live_state();
  return mosa_test::failures() == 0 ? 0 : 1;
}
