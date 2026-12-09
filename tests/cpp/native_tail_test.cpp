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
std::size_t g_gen_append_entries = 0;

void counted_generated_append_3(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  ++g_gen_append_entries;
  g_gen_append_orig(m, r, frame, state);
}

void hook_proc(mosa::Impl& impl, mosa::Predicate& pred, rt::NativeProc orig, rt::NativeProc replacement) {
  pred.native = replacement;
  for (rt::UnitState& unit : impl.native_units) {
    for (rt::NativeCall& call : unit.calls) {
      if (call.proc == orig) call.proc = replacement;
    }
  }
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

  // tail_budget リセットと tag == nullptr 単位のスロット非衝突、slot < 1023 の native_proc_units 非登録を確認。
  impl.native_regs.tail_budget = 42;
  static_cast<void>(mosa::prepare_native_regs(impl, regs.unit, 0));
  check(impl.native_regs.tail_budget == 0, "prepare_native_regs resets tail_budget");
  impl.native_regs.tail_budget = 17;
  mosa::clear_native_call(impl);
  check(impl.native_regs.tail_budget == 0, "clear_native_call resets tail_budget");
  check(impl.native_proc_units.empty(), "units below slot 1023 skip native_proc_units map");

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

}  // namespace

int main() {
  check_generated_lists_tail_loop();
  check_always_choice_prefers_heap_and_arity_guard();
  check_load_preserves_reg_frame_and_resets();
  check_icf_same_proc_detach_isolation();
  return mosa_test::failures() == 0 ? 0 : 1;
}
