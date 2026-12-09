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

}  // namespace

int main() {
  check_generated_lists_tail_loop();
  check_always_choice_prefers_heap_and_arity_guard();
  return mosa_test::failures() == 0 ? 0 : 1;
}
