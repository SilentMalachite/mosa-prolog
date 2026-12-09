// ADR 0031（Decisions 1–4）の単体テスト。
// Decision 1: deque 移行と O(1) UnitState* 解決・overflow フォールバック、Decision 2 & 3: 16 引数レジスタ渡し・
// Spill 境界・GC ルート・巻き戻し解除、Decision 4: kTailLoopBudget = 64 有界自己末尾再帰ループ・中断・上限停止を確かめる。

#include "harness.hpp"

#include "machine/internal.hpp"
#include "mosa/path_text.hpp"
#include "mosa/runtime.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

using mosa::Cell;
using mosa::Machine;
using mosa::rt::NativeEntry;
using mosa_test::check;
namespace rt = mosa::rt;

std::uint64_t fingerprint_of(std::string_view source, std::string_view name, std::uint16_t arity) {
  auto scratch = Machine::create();
  if (!scratch->load_program(source).ok) return 0;
  auto& impl = mosa::engine_impl(*scratch);
  const auto* predicate = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern(name), arity});
  return predicate == nullptr ? 0 : mosa::clause_fingerprint(impl.atoms, *predicate);
}

NativeEntry entry_of(std::string_view source, std::string_view name, std::uint16_t arity, rt::NativeProc proc) {
  return NativeEntry{"user", name, arity, fingerprint_of(source, name, arity), proc};
}

std::string answers(Machine& machine, std::string_view goal) {
  std::string out;
  auto stop = machine.query(goal);
  for (int count = 0; count < 10; ++count) {
    if (stop.kind != mosa::StopKind::Success) return out + "false";
    out += mosa::format_answer(machine, stop);
    if (!stop.more) return out + ".";
    out += " ; ";
    stop = machine.next();
  }
  return out + "...";
}

// ---------------------------------------------------------------------------
// テスト 1: check_o1_unit_resolution_across_deque_growth
// ---------------------------------------------------------------------------

constexpr std::string_view kU0Source =
    "u0_leaf(u0_call).\n"
    "u0_entry(call, X) :- u0_leaf(X).\n"
    "u0_entry(resume, X) :- u0_leaf(_), X = u0_resume.\n"
    "u0_entry(alt, u0_alt1).\n"
    "u0_entry(alt, u0_alt2).\n"
    "u0_entry(branch, X) :- (fail ; X = u0_branch).\n";

constinit rt::UnitTag kU0Tag{};
constexpr std::array<std::string_view, 9> kU0Atoms{"u0_call", "u0_resume", "u0_alt1", "u0_alt2", "u0_branch",
                                                   "call",    "resume",    "alt",     "branch"};
constexpr std::array<rt::NativeCallee, 1> kU0Calls{rt::NativeCallee{"user", "u0_leaf", 1}};

struct U0Trace {
  const rt::UnitState* expected_unit = nullptr;
  const std::uint32_t* expected_atoms = nullptr;
  std::size_t entry_call_ok = 0;
  std::size_t leaf_call_ok = 0;
  std::size_t resume_ok = 0;
  std::size_t alt_ok = 0;
  std::size_t branch_ok = 0;
  std::size_t unit_mismatch = 0;
};

U0Trace g_u0_trace{};

void verify_u0_regs(const rt::Regs& r, std::size_t& ok_counter) {
  if (r.unit == g_u0_trace.expected_unit && r.atoms == g_u0_trace.expected_atoms) ++ok_counter;
  else ++g_u0_trace.unit_mismatch;
}

void u0_leaf_1(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  verify_u0_regs(r, g_u0_trace.leaf_call_ok);
  if (state != rt::kCall) return rt::fail(m);
  if (!rt::unify(m, rt::atom_cell(r.atoms[0]), rt::arg(r, frame, 0))) return rt::fail(m);
  rt::proceed(m, rt::frame_cont(r, frame));
}

void u0_entry_2(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state);

void u0_entry_call(Machine::Impl& m, rt::Regs& r, std::uint64_t frame) {
  verify_u0_regs(r, g_u0_trace.entry_call_ok);
  const Cell mode = rt::deref(rt::arg(r, frame, 0));
  const Cell out = rt::arg(r, frame, 1);
  if (mode.raw() == rt::atom_cell(r.atoms[5]).raw()) {
    const std::array<Cell, 1> args{out};
    return rt::call_goal(m, r, 0, args, rt::frame_cont(r, frame), r.cut);
  }
  if (mode.raw() == rt::atom_cell(r.atoms[6]).raw()) {
    const Cell anon = rt::put_ref(rt::alloc(m, 1));
    const std::array<Cell, 1> vars{out};
    const auto next = rt::resume_frame(m, r, &u0_entry_2, rt::state_of(2, 1), r.cut, rt::frame_cont(r, frame), vars);
    const std::array<Cell, 1> args{anon};
    return rt::call_goal(m, r, 0, args, next, r.cut);
  }
  if (mode.raw() == rt::atom_cell(r.atoms[7]).raw()) {
    static constexpr std::array<std::uint32_t, 1> kAltStates{rt::state_of(4, 0)};
    frame = rt::push_alternative(m, r, frame, &u0_entry_2, kAltStates);
    if (!rt::unify(m, rt::atom_cell(r.atoms[2]), out)) return rt::fail(m);
    return rt::proceed(m, rt::frame_cont(r, frame));
  }
  if (mode.raw() == rt::atom_cell(r.atoms[8]).raw()) {
    const std::array<Cell, 1> vars{out};
    const auto br = rt::resume_frame(m, r, &u0_entry_2, rt::state_of(5, 1), r.cut, rt::frame_cont(r, frame), vars);
    rt::push_branch(m, br, r.cut);
    return rt::fail(m);
  }
  rt::fail(m);
}

void u0_entry_2(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  switch (state) {
    case rt::kCall: return u0_entry_call(m, r, frame);
    case rt::state_of(2, 1):
      verify_u0_regs(r, g_u0_trace.resume_ok);
      if (!rt::unify(m, rt::atom_cell(r.atoms[1]), rt::var(r, frame, 0))) return rt::fail(m);
      return rt::proceed(m, rt::frame_cont(r, frame));
    case rt::state_of(4, 0):
      verify_u0_regs(r, g_u0_trace.alt_ok);
      if (!rt::unify(m, rt::atom_cell(r.atoms[3]), rt::arg(r, frame, 1))) return rt::fail(m);
      return rt::proceed(m, rt::frame_cont(r, frame));
    case rt::state_of(5, 1):
      verify_u0_regs(r, g_u0_trace.branch_ok);
      if (!rt::unify(m, rt::atom_cell(r.atoms[4]), rt::var(r, frame, 0))) return rt::fail(m);
      return rt::proceed(m, rt::frame_cont(r, frame));
    default: return rt::fail(m);
  }
}

void check_o1_unit_resolution_across_deque_growth() {
  const std::vector<NativeEntry> entries{entry_of(kU0Source, "u0_leaf", 1, &u0_leaf_1),
                                         entry_of(kU0Source, "u0_entry", 2, &u0_entry_2)};
  auto machine = Machine::create();
  const rt::NativeUnit u0{"u0", kU0Source, &kU0Tag, entries, kU0Atoms, kU0Calls};
  check(rt::install_unit(*machine, u0), "install U0");
  auto& impl = mosa::engine_impl(*machine);
  const auto* pred_entry = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("u0_entry"), 2});
  const auto* pred_leaf = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("u0_leaf"), 1});
  check(pred_entry != nullptr && pred_leaf != nullptr, "U0 predicates found");
  const rt::UnitState* saved_unit = pred_entry->native_unit;
  const rt::UnitState* saved_leaf_unit = pred_leaf->native_unit;
  const rt::UnitState* saved_call_unit = impl.native_units[0].calls[0].unit;
  const std::uint32_t* saved_atoms = saved_unit == nullptr ? nullptr : saved_unit->atoms.data();
  check(saved_unit != nullptr && saved_unit == &impl.native_units[0], "U0 UnitState stored at slot 0");
  check(saved_leaf_unit == saved_unit && saved_call_unit == saved_unit, "Predicate and NativeCall hold U0 UnitState*");

  // libc++ の deque ブロック幅（約 36 要素）および複数ブロックを越えて伸長させるため 64 個の後続単位を追加する。
  std::array<rt::UnitTag, 64> growth_tags{};
  for (std::size_t i = 0; i < growth_tags.size(); ++i) {
    const rt::NativeUnit extra{"extra", "", &growth_tags[i], {}, {}, {}};
    check(rt::install_unit(*machine, extra), "install extra unit during deque growth");
  }
  check(impl.native_units.size() == 65, "65 units registered in deque");
  check(pred_entry->native_unit == saved_unit && pred_leaf->native_unit == saved_unit,
        "Predicate::native_unit address unchanged after deque growth");
  check(impl.native_units[0].calls[0].unit == saved_unit, "NativeCall::unit address unchanged after deque growth");
  check(&impl.native_units[0] == saved_unit && saved_unit->atoms.data() == saved_atoms,
        "U0 UnitState and atoms pointer unchanged after deque growth");

  g_u0_trace = U0Trace{saved_unit, saved_atoms, 0, 0, 0, 0, 0, 0};
  check(answers(*machine, "u0_entry(call, X).") == "X = u0_call.", "U0 call path");
  check(answers(*machine, "u0_entry(resume, X).") == "X = u0_resume.", "U0 resume_frame path");
  check(answers(*machine, "u0_entry(alt, X).") == "X = u0_alt1 ; X = u0_alt2.", "U0 push_alternative path");
  check(answers(*machine, "u0_entry(branch, X).") == "X = u0_branch.", "U0 push_branch path");
  check(g_u0_trace.entry_call_ok == 4 && g_u0_trace.leaf_call_ok == 2 && g_u0_trace.resume_ok == 1 &&
            g_u0_trace.alt_ok == 1 && g_u0_trace.branch_ok == 1 && g_u0_trace.unit_mismatch == 0,
        "all 4 O(1) resolution paths resolved U0 without mismatch");
}

// ---------------------------------------------------------------------------
// テスト 2: check_unit_slot_overflow_fallback
// ---------------------------------------------------------------------------

constexpr std::string_view kOverSource =
    "over_p(resume, X) :- true, X = over_resume.\n"
    "over_p(branch, X) :- (fail ; X = over_branch).\n"
    "over_p(soft, X) :- (true *-> X = over_soft_ok ; X = over_soft_else).\n"
    "over_detach(File, X) :- consult(File), X = over_detached_resume.\n";

constinit rt::UnitTag kOverTag{};
constexpr std::array<std::string_view, 8> kOverAtoms{"over_resume", "over_branch", "over_soft_ok",
                                                   "over_soft_else", "over_detached_resume",
                                                   "resume",      "branch",      "soft"};
constexpr std::array<rt::NativeCallee, 2> kOverCalls{rt::NativeCallee{"user", "true", 0},
                                                     rt::NativeCallee{"user", "consult", 1}};

struct OverTrace {
  const rt::UnitState* expected_unit = nullptr;
  const std::uint32_t* expected_atoms = nullptr;
  std::size_t resume_ok = 0;
  std::size_t branch_ok = 0;
  std::size_t soft_ok = 0;
  std::size_t detached_resume_ok = 0;
  std::size_t mismatch = 0;
};

OverTrace g_over_trace{};

void verify_over_regs(const rt::Regs& r, std::size_t& ok_counter) {
  if (r.unit == g_over_trace.expected_unit && r.atoms == g_over_trace.expected_atoms) ++ok_counter;
  else ++g_over_trace.mismatch;
}

void over_p_2(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state);

void over_p_call(Machine::Impl& m, rt::Regs& r, std::uint64_t frame) {
  const Cell mode = rt::deref(rt::arg(r, frame, 0));
  const Cell out = rt::arg(r, frame, 1);
  if (mode.raw() == rt::atom_cell(r.atoms[5]).raw()) {
    const std::array<Cell, 1> vars{out};
    const auto next = rt::resume_frame(m, r, &over_p_2, rt::state_of(1, 1), r.cut, rt::frame_cont(r, frame), vars);
    return rt::call_goal(m, r, 0, {}, next, r.cut);
  }
  if (mode.raw() == rt::atom_cell(r.atoms[6]).raw()) {
    const std::array<Cell, 1> vars{out};
    const auto br = rt::resume_frame(m, r, &over_p_2, rt::state_of(2, 1), r.cut, rt::frame_cont(r, frame), vars);
    rt::push_branch(m, br, r.cut);
    return rt::fail(m);
  }
  if (mode.raw() == rt::atom_cell(r.atoms[7]).raw()) {
    const std::array<Cell, 1> vars{out};
    const auto br = rt::resume_frame(m, r, &over_p_2, rt::state_of(3, 1), r.cut, rt::frame_cont(r, frame), vars);
    static_cast<void>(rt::push_soft(m, br, r.cut));
    return rt::fail(m);
  }
  rt::fail(m);
}

void over_p_2(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  switch (state) {
    case rt::kCall: return over_p_call(m, r, frame);
    case rt::state_of(1, 1):
      verify_over_regs(r, g_over_trace.resume_ok);
      if (!rt::unify(m, rt::atom_cell(r.atoms[0]), rt::var(r, frame, 0))) return rt::fail(m);
      return rt::proceed(m, rt::frame_cont(r, frame));
    case rt::state_of(2, 1):
      verify_over_regs(r, g_over_trace.branch_ok);
      if (!rt::unify(m, rt::atom_cell(r.atoms[1]), rt::var(r, frame, 0))) return rt::fail(m);
      return rt::proceed(m, rt::frame_cont(r, frame));
    case rt::state_of(3, 1):
      verify_over_regs(r, g_over_trace.soft_ok);
      if (!rt::unify(m, rt::atom_cell(r.atoms[3]), rt::var(r, frame, 0))) return rt::fail(m);
      return rt::proceed(m, rt::frame_cont(r, frame));
    default: return rt::fail(m);
  }
}

void over_detach_2(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    const std::array<Cell, 1> vars{rt::arg(r, frame, 1)};
    const auto next = rt::resume_frame(m, r, &over_detach_2, rt::state_of(1, 1), r.cut, rt::frame_cont(r, frame), vars);
    const std::array<Cell, 1> args{rt::arg(r, frame, 0)};
    return rt::call_goal(m, r, 1, args, next, r.cut);
  }
  if (state == rt::state_of(1, 1)) {
    verify_over_regs(r, g_over_trace.detached_resume_ok);
    if (!rt::unify(m, rt::atom_cell(r.atoms[4]), rt::var(r, frame, 0))) return rt::fail(m);
    return rt::proceed(m, rt::frame_cont(r, frame));
  }
  rt::fail(m);
}

std::string prolog_path(const std::filesystem::path& path) {
  std::string out = "'";
  for (char unit : mosa::utf8_from_path(path)) {
    if (unit == '\'') out += "''";
    else if (unit == '\\') out += "\\\\";
    else out.push_back(unit);
  }
  out.push_back('\'');
  return out;
}

void check_unit_slot_overflow_fallback() {
  auto machine = Machine::create();
  std::array<rt::UnitTag, 1030> dummy_tags{};
  for (rt::UnitTag& tag : dummy_tags) {
    const rt::NativeUnit empty{"empty", "", &tag, {}, {}, {}};
    check(rt::install_unit(*machine, empty), "install empty unit before overflow");
  }
  const std::vector<NativeEntry> entries{entry_of(kOverSource, "over_p", 2, &over_p_2),
                                         entry_of(kOverSource, "over_detach", 2, &over_detach_2)};
  const rt::NativeUnit over_unit{"over", kOverSource, &kOverTag, entries, kOverAtoms, kOverCalls};
  check(rt::install_unit(*machine, over_unit), "install 1031st unit");
  auto& impl = mosa::engine_impl(*machine);
  check(impl.native_units.size() == 1031, "1031 units registered");
  const auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("over_p"), 2});
  check(pred != nullptr && pred->native_unit != nullptr && pred->native_unit->slot >= rt::kNativeUnitUnknown,
        "1031st unit slot >= kNativeUnitUnknown");

  g_over_trace = OverTrace{pred->native_unit, pred->native_unit->atoms.data(), 0, 0, 0, 0, 0};
  check(answers(*machine, "over_p(resume, X).") == "X = over_resume.", "overflow resume_frame fallback");
  check(answers(*machine, "over_p(branch, X).") == "X = over_branch.", "overflow push_branch fallback");
  check(answers(*machine, "over_p(soft, X).") == "X = over_soft_else.", "overflow push_soft fallback");

  // Ruling 1: slot >= 1023 の単位が detach_native された後も、開いている Ctrl::Native 継続枠は拡張単位スロット語から解決できる。
  const auto dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "native_reg";
  std::filesystem::create_directories(dir);
  const auto file = dir / "replace_over.pl";
  {
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    output << "over_detach(_, replaced).\n";
    check(static_cast<bool>(output), "write replace_over.pl");
  }
  const std::string goal = "over_detach(" + prolog_path(file) + ", X).";
  check(answers(*machine, goal) == "X = over_detached_resume.", "overflow resume after detach_native (Ruling 1)");
  const auto* detached = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("over_detach"), 2});
  check(detached != nullptr && detached->native == nullptr && detached->native_unit == nullptr,
        "over_detach detached after consult");
  check(g_over_trace.resume_ok == 1 && g_over_trace.branch_ok == 1 && g_over_trace.soft_ok == 1 &&
            g_over_trace.detached_resume_ok == 1 && g_over_trace.mismatch == 0,
        "all overflow fallback paths resolved without mismatch");
}

// テスト 3: check_zero_heap_frame_on_deterministic_calls
constexpr std::string_view kZeroSource =
    "z_leaf0.\nz_leaf1(ok).\nz_leaf16(a0,a1,a2,a3,a4,a5,a6,a7,a8,a9,a10,a11,a12,a13,a14,a15).\n"
    "z_leaf17(a0,a1,a2,a3,a4,a5,a6,a7,a8,a9,a10,a11,a12,a13,a14,a15,a16).\n"
    "z_chain0 :- z_chain1(ok).\nz_chain1(ok) :- z_leaf16(a0,a1,a2,a3,a4,a5,a6,a7,a8,a9,a10,a11,a12,a13,a14,a15).\nz_unattached(ok).\n";
constinit rt::UnitTag kZeroTag{};
constexpr std::array<std::string_view, 18> kZeroAtoms{
    "ok", "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7", "a8", "a9", "a10", "a11", "a12", "a13", "a14", "a15", "a16"};
constexpr std::array<rt::NativeCallee, 8> kZeroCalls{
    rt::NativeCallee{"user", "z_leaf0", 0},      rt::NativeCallee{"user", "z_leaf1", 1},
    rt::NativeCallee{"user", "z_leaf16", 16},    rt::NativeCallee{"user", "z_leaf17", 17},
    rt::NativeCallee{"user", "z_chain0", 0},     rt::NativeCallee{"user", "z_chain1", 1},
    rt::NativeCallee{"user", "z_unattached", 1}, rt::NativeCallee{"user", "=", 2}};
struct ZeroTrace { std::uint64_t entry_frame = 0; std::array<std::size_t, 3> chain_heap{}; bool args_ok = true; } g_zero{};

template <std::size_t N, std::size_t Offset>
void z_leaf_n(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  if constexpr (N == 16) g_zero.chain_heap[2] = m.heap.size();
  g_zero.entry_frame = frame;
  g_zero.args_ok = true;
  if constexpr (N > 0) {
    for (std::size_t i = 0; i < N; ++i) {
      g_zero.args_ok = g_zero.args_ok && (rt::arg(r, frame, i).raw() == rt::atom_cell(r.atoms[i + Offset]).raw());
    }
  }
  rt::proceed(m, rt::frame_cont(r, frame));
}
void z_chain0_0(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  g_zero.chain_heap[0] = m.heap.size();
  rt::call_goal(m, r, 5, std::array<Cell, 1>{rt::atom_cell(r.atoms[0])}, rt::frame_cont(r, frame), r.cut);
}
void z_chain1_1(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  g_zero.chain_heap[1] = m.heap.size();
  if (rt::arg(r, frame, 0).raw() != rt::atom_cell(r.atoms[0]).raw()) return rt::fail(m);
  std::array<Cell, 16> args{};
  for (std::size_t i = 0; i < 16; ++i) args[i] = rt::atom_cell(r.atoms[i + 1]);
  rt::call_goal(m, r, 2, args, rt::frame_cont(r, frame), r.cut);
}
void run_zero_call(mosa::Impl& impl, const rt::Regs& regs, std::uint32_t num, std::span<const Cell> args,
                   std::size_t expected_words, bool expect_reg, std::string_view label) {
  g_zero = ZeroTrace{};
  const std::size_t before = impl.heap.size();
  rt::call_goal(impl, regs, num, args, mosa::kNoFrame, 0);
  check(impl.heap.size() - before == expected_words && impl.native_reg_active == expect_reg &&
            (impl.ip == rt::kRegFrame) == expect_reg && mosa::run_loop(impl).kind == mosa::StopKind::Success, label);
  mosa::drop_run(impl);
}
void check_zero_heap_frame_on_deterministic_calls() {
  const std::vector<NativeEntry> entries{
      entry_of(kZeroSource, "z_leaf0", 0, &z_leaf_n<0, 0>),   entry_of(kZeroSource, "z_leaf1", 1, &z_leaf_n<1, 0>),
      entry_of(kZeroSource, "z_leaf16", 16, &z_leaf_n<16, 1>), entry_of(kZeroSource, "z_leaf17", 17, &z_leaf_n<17, 1>),
      entry_of(kZeroSource, "z_chain0", 0, &z_chain0_0),       entry_of(kZeroSource, "z_chain1", 1, &z_chain1_1)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"zero", kZeroSource, &kZeroTag, entries, kZeroAtoms, kZeroCalls}), "install zero");
  auto& impl = mosa::engine_impl(*machine);
  const rt::Regs regs = rt::regs(impl, kZeroTag);
  const Cell ok = rt::atom_cell(regs.atoms[0]);
  std::array<Cell, 17> a17{};
  for (std::size_t i = 0; i < 17; ++i) a17[i] = rt::atom_cell(regs.atoms[i + 1]);
  run_zero_call(impl, regs, 0, {}, 0, true, "arity 0 zero heap");
  check(g_zero.entry_frame == rt::kRegFrame, "arity 0 kRegFrame");
  run_zero_call(impl, regs, 1, std::span{&ok, 1}, 0, true, "arity 1 zero heap");
  check(g_zero.entry_frame == rt::kRegFrame && g_zero.args_ok, "arity 1 kRegFrame");
  run_zero_call(impl, regs, 2, std::span{a17}.first(16), 0, true, "arity 16 zero heap");
  check(g_zero.entry_frame == rt::kRegFrame && g_zero.args_ok, "arity 16 kRegFrame");
  run_zero_call(impl, regs, 4, {}, 0, true, "chain 0->1->16 zero heap");
  check(g_zero.chain_heap[0] == g_zero.chain_heap[1] && g_zero.chain_heap[1] == g_zero.chain_heap[2] && g_zero.args_ok, "chain unchanged");
  run_zero_call(impl, regs, 3, a17, rt::kFrameHead + 17, false, "arity 17 heap fallback");
  check(g_zero.entry_frame != rt::kRegFrame && g_zero.args_ok, "arity 17 heap frame");
  run_zero_call(impl, regs, 6, std::span{&ok, 1}, rt::kFrameHead + 1, false, "unattached heap fallback");
  run_zero_call(impl, regs, 7, std::array<Cell, 2>{ok, ok}, rt::kFrameHead + 2, false, "builtin heap fallback");
  impl.debug.console.emplace();
  impl.debug_on = true;
  impl.debug.mode = mosa::DebugMode::Leap;
  run_zero_call(impl, regs, 1, std::span{&ok, 1}, rt::kFrameHead + 1, false, "debugger active heap fallback");
  check(g_zero.entry_frame != rt::kRegFrame && g_zero.args_ok, "debugger active heap frame");
  impl.debug_on = false;
  impl.debug.console.reset();
}

// テスト 4: check_spill_on_choice_and_interpret_no_double_alloc
constexpr std::string_view kSpillSource =
    "sp_caller(Mode, In, Out) :- sp_target(Mode, In, Out).\nsp_target(a, tag, first).\nsp_target(a, X, second(X)).\n";
constinit rt::UnitTag kSpillTag{};
constexpr std::array<std::string_view, 2> kSpillAtoms{"first", "second"};
constexpr std::array<rt::NativeCallee, 1> kSpillCalls{rt::NativeCallee{"user", "sp_target", 3}};
struct SpillTrace {
  bool entered_reg = false, interp_same = false, redo_same = false, redo_ok = false;
  std::size_t before_push = 0, after_push = 0, heap_mark = 0, before_interp = 0, after_interp = 0, resumed = 0;
  std::uint64_t pushed = 0, redo_goal = 0;
} g_spill{};

void sp_caller_3(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    const auto next = rt::resume_frame(m, r, &sp_caller_3, rt::state_of(1, 1), r.cut, rt::frame_cont(r, frame),
                                       std::array<Cell, 1>{rt::arg(r, frame, 2)});
    return rt::call_goal(m, r, 0, std::array<Cell, 3>{rt::arg(r, frame, 0), rt::arg(r, frame, 1), rt::arg(r, frame, 2)}, next, r.cut);
  }
  if (state == rt::state_of(1, 1)) { ++g_spill.resumed; return rt::proceed(m, rt::frame_cont(r, frame)); }
  rt::fail(m);
}
void sp_target_3(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    static constexpr std::array<std::uint32_t, 1> kRest{rt::state_of(2, 0)};
    g_spill.entered_reg = (frame == rt::kRegFrame);
    g_spill.before_push = m.heap.size();
    frame = rt::push_alternative(m, r, frame, &sp_target_3, kRest);
    g_spill.after_push = m.heap.size();
    g_spill.pushed = frame;
    g_spill.heap_mark = m.stack.back().heap_mark;
    g_spill.redo_goal = m.stack.back().redo_goal;
    return sp_target_3(m, r, frame, rt::state_of(1, 0));
  }
  if (state == rt::state_of(1, 0)) {
    g_spill.interp_same = (frame != rt::kRegFrame && frame == g_spill.pushed);
    g_spill.before_interp = m.heap.size();
    rt::interpret_clause(m, r, 1, frame, 1);
    g_spill.after_interp = m.heap.size();
    return;
  }
  if (state == rt::state_of(2, 0)) {
    g_spill.redo_same = (frame != rt::kRegFrame && frame == g_spill.pushed);
    const auto cont = rt::frame_cont(r, frame);
    g_spill.redo_ok = (rt::frame_module(r, frame) == m.user_module && cont != rt::kRegFrame && cont != mosa::kNoFrame);
    const Cell built = rt::put_struct(rt::alloc(m, 2), r.atoms[1], std::array<Cell, 1>{rt::arg(r, frame, 1)});
    if (!rt::unify(m, built, rt::arg(r, frame, 2))) return rt::fail(m);
    return rt::proceed(m, cont);
  }
  rt::fail(m);
}
void check_spill_on_choice_and_interpret_no_double_alloc() {
  const std::vector<NativeEntry> entries{entry_of(kSpillSource, "sp_caller", 3, &sp_caller_3),
                                         entry_of(kSpillSource, "sp_target", 3, &sp_target_3)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"spill", kSpillSource, &kSpillTag, entries, kSpillAtoms, kSpillCalls}), "install spill");
  g_spill = SpillTrace{};
  auto s1 = machine->query("sp_caller(a, tag, Out).");
  check(s1.kind == mosa::StopKind::Success && s1.more && mosa::format_answer(*machine, s1) == "Out = first", "spill 1");
  check(g_spill.entered_reg && g_spill.after_push - g_spill.before_push == rt::kFrameHead + 3 &&
            g_spill.redo_goal == g_spill.pushed && g_spill.pushed + rt::kFrameHead + 3 <= g_spill.heap_mark,
        "push_alternative spills once below entry.heap_mark");
  check(g_spill.interp_same && g_spill.after_interp == g_spill.before_interp, "interpret_clause no double alloc");
  auto s2 = machine->next();
  check(s2.kind == mosa::StopKind::Success && !s2.more && mosa::format_answer(*machine, s2) == "Out = second(tag)", "spill 2");
  check(g_spill.redo_same && g_spill.redo_ok && g_spill.resumed == 2, "redo reads spilled frame, module, cont");

  const auto dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "native_reg";
  std::filesystem::create_directories(dir);
  const auto rep = dir / "spill_replace.pl", dfile = dir / "spill_dir.pl";
  {
    std::ofstream out1(rep, std::ios::binary | std::ios::trunc), out2(dfile, std::ios::binary | std::ios::trunc);
    out1 << "sp_target(a, _, replaced).\n";
    out2 << ":- consult(" << prolog_path(rep) << "), true.\n";
    check(static_cast<bool>(out1) && static_cast<bool>(out2), "write spill fixtures");
  }
  auto d1 = machine->query("sp_caller(a, tag, Out).");
  check(d1.kind == mosa::StopKind::Success && d1.more && mosa::format_answer(*machine, d1) == "Out = first", "spill detach 1");
  check(machine->consult(mosa::utf8_from_path(dfile)), "reconsult detaches sp_target");
  auto d2 = machine->next();
  check(d2.kind == mosa::StopKind::Success && !d2.more && mosa::format_answer(*machine, d2) == "Out = second(tag)", "spill detach 2");
}

// テスト 5 & 6: check_gc_roots_and_stale_slots / check_settle_cleanups_spills_reg_frame
constexpr std::string_view kGcScSource =
    "gs_16(_,_,_,_,_,_,_,_,_,_,_,_,_,_,_,_).\n"
    "gs_clean_run :- gs_16(0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15).\ngs_q(X, X).\ngs_caller(_).\n";
constinit rt::UnitTag kGcScTag{};
constexpr std::array<std::string_view, 2> kGcScAtoms{"pair", "hello"};
constexpr std::array<rt::NativeCallee, 4> kGcScCalls{
    rt::NativeCallee{"user", "gs_16", 16}, rt::NativeCallee{"user", "gs_clean_run", 0},
    rt::NativeCallee{"user", "gs_q", 2},   rt::NativeCallee{"user", "setup_call_cleanup", 3}};
struct GcScTrace { std::uint64_t a0_raw = 0, a1_raw = 0; std::int64_t cont_val = 0; std::size_t hits_16 = 0; bool ran_q = false, ran_cont = false; } g_gs{};

void gs_16_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  ++g_gs.hits_16;
  rt::proceed(m, rt::frame_cont(r, frame));
}
void gs_clean_run_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  std::array<Cell, 16> nums{};
  for (std::size_t i = 0; i < 16; ++i) nums[i] = rt::small_int(static_cast<std::int64_t>(i));
  rt::call_goal(m, r, 0, nums, rt::frame_cont(r, frame), r.cut);
}
void gs_q_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    g_gs.ran_q = true;
    g_gs.a0_raw = rt::arg(r, frame, 0).raw();
    g_gs.a1_raw = rt::arg(r, frame, 1).raw();
    if (!rt::unify(m, rt::arg(r, frame, 0), rt::arg(r, frame, 1))) return rt::fail(m);
    return rt::proceed(m, rt::frame_cont(r, frame));
  }
  if (state == rt::state_of(1, 1)) {
    g_gs.ran_cont = true;
    g_gs.cont_val = rt::small_value(rt::var(r, frame, 0));
    return rt::proceed(m, rt::frame_cont(r, frame));
  }
  rt::fail(m);
}
void gs_caller_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    const auto next = rt::resume_frame(m, r, &gs_caller_proc, rt::state_of(1, 1), r.cut, rt::frame_cont(r, frame),
                                       std::array<Cell, 1>{rt::arg(r, frame, 0)});
    const Cell setup = rt::atom_cell(m.atoms.intern("true"));
    const Cell alt = rt::put_struct(rt::alloc(m, 3), m.atoms.intern(";"), std::array<Cell, 2>{setup, setup});
    return rt::call_goal(m, r, 3, std::array<Cell, 3>{setup, alt, rt::atom_cell(m.atoms.intern("gs_clean_run"))}, next, r.cut);
  }
  if (state == rt::state_of(1, 1)) {
    const auto cut = rt::frame_cut(r, frame);
    rt::cut_to(m, cut);
    const Cell term = rt::put_struct(rt::alloc(m, 2), r.atoms[0], std::array<Cell, 1>{rt::atom_cell(r.atoms[1])});
    return rt::call_goal(m, r, 2, std::array<Cell, 2>{term, rt::var(r, frame, 0)}, rt::frame_cont(r, frame), cut);
  }
  rt::fail(m);
}
std::unique_ptr<Machine> make_gs_machine() {
  const std::vector<NativeEntry> entries{
      entry_of(kGcScSource, "gs_16", 16, &gs_16_proc), entry_of(kGcScSource, "gs_clean_run", 0, &gs_clean_run_proc),
      entry_of(kGcScSource, "gs_q", 2, &gs_q_proc),     entry_of(kGcScSource, "gs_caller", 1, &gs_caller_proc)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"gs", kGcScSource, &kGcScTag, entries, kGcScAtoms, kGcScCalls}), "install gs");
  return machine;
}
void check_gc_roots_and_stale_slots() {
  auto machine = make_gs_machine();
  auto& impl = mosa::engine_impl(*machine);
  const rt::Regs regs = rt::regs(impl, kGcScTag);
  std::array<Cell, 16> a16{};
  for (std::size_t i = 0; i < 16; ++i) {
    a16[i] = rt::put_struct(rt::alloc(impl, 3), regs.atoms[0], std::array<Cell, 2>{rt::small_int(static_cast<std::int64_t>(i)), rt::small_int(0)});
  }
  // MOSA_GC_STRESS 下では gs_16 完了時の安全点が先に a16 を回収するため、ウォームアップ中だけ一時停止する。
  const auto saved_stress = impl.gc_stress;
  const auto saved_trigger = impl.gc_trigger;
  impl.gc_stress = 0;
  impl.gc_trigger = impl.gc_threshold;
  rt::call_goal(impl, regs, 0, a16, mosa::kNoFrame, 0);
  check(mosa::run_loop(impl).kind == mosa::StopKind::Success, "gs_16 warmup runs");
  impl.gc_stress = saved_stress;
  impl.gc_trigger = saved_trigger;

  const auto live0 = rt::put_struct(rt::alloc(impl, 3), regs.atoms[0], std::array<Cell, 2>{rt::small_int(10), rt::small_int(20)});
  const auto live1 = rt::put_struct(rt::alloc(impl, 3), regs.atoms[0], std::array<Cell, 2>{rt::small_int(10), rt::small_int(20)});
  const auto cont = rt::resume_frame(impl, regs, &gs_q_proc, rt::state_of(1, 1), 0, mosa::kNoFrame, std::array<Cell, 1>{rt::small_int(777)});
  rt::call_goal(impl, regs, 2, std::array<Cell, 2>{live0, live1}, cont, 0);
  check(impl.native_reg_active && impl.ip == rt::kRegFrame && impl.native_arity == 2, "gs_q staged in registers");
  const std::size_t before_gc = impl.heap.size();
  mosa::collect_garbage(impl);
  // live0 (3 語) + live1 (3 語) + cont (kNativeVars + 1 語) が生存し、stale な native_args[2..15] (14×3 語) は回収される。
  const std::size_t stale_words = 14 * 3;
  const std::size_t expected_live = 3 + 3 + rt::kNativeVars + 1;
  check(impl.heap.size() < before_gc && before_gc - impl.heap.size() >= stale_words &&
            impl.heap.size() <= expected_live + 4,
        "GC collects stale native_args[2..15]");
  check(impl.native_args[0].raw() != live0.raw() && impl.native_args[1].raw() != live1.raw() && impl.native_cont != cont,
        "GC compacts active native_args[0..1] and native_cont");
  g_gs = GcScTrace{};
  const Cell moved0 = impl.native_args[0], moved1 = impl.native_args[1];
  check(mosa::run_loop(impl).kind == mosa::StopKind::Success && g_gs.ran_q && g_gs.ran_cont &&
            g_gs.a0_raw == moved0.raw() && g_gs.a1_raw == moved1.raw() && g_gs.cont_val == 777,
        "gs_q and continuation read compacted values");

  const std::array<Cell, 2> dummy{rt::small_int(1), rt::small_int(2)};
  rt::call_goal(impl, regs, 2, dummy, mosa::kNoFrame, 0);
  mosa::drop_run(impl);
  check(!impl.native_reg_active && impl.ip != rt::kRegFrame && impl.native_next == nullptr, "drop_run clears reg_active");
  rt::call_goal(impl, regs, 2, dummy, mosa::kNoFrame, 0);
  check(!mosa::backtrack(impl) && !impl.native_reg_active && impl.ip != rt::kRegFrame && impl.native_next == nullptr, "backtrack clears reg_active");
  rt::call_goal(impl, regs, 2, dummy, mosa::kNoFrame, 0);
  mosa::propagate_throw(impl, rt::atom_cell(regs.atoms[0]));
  check(!impl.native_reg_active && impl.ip != rt::kRegFrame && impl.native_next == nullptr, "propagate_throw clears reg_active");
}
void check_settle_cleanups_spills_reg_frame() {
  auto machine = make_gs_machine();
  g_gs = GcScTrace{};
  check(answers(*machine, "gs_caller(Out).") == "Out = pair(hello)." && g_gs.hits_16 == 1,
        "natural cut_to + call_goal runs 16-arg cleanup and succeeds");
  auto& impl = mosa::engine_impl(*machine);
  const rt::Regs regs = rt::regs(impl, kGcScTag);
  const Cell out = impl.heap.fresh_ref();
  const Cell expected = rt::put_struct(rt::alloc(impl, 2), regs.atoms[0], std::array<Cell, 1>{rt::atom_cell(regs.atoms[1])});
  rt::call_goal(impl, regs, 2, std::array<Cell, 2>{expected, out}, mosa::kNoFrame, 0);
  check(impl.native_reg_active && impl.ip == rt::kRegFrame, "gs_q staged in register frame");
  impl.pending_cleanups.push_back(mosa::PendingCleanup{impl.heap.atom(impl.atoms.intern("gs_clean_run")), impl.user_module});
  check(mosa::run_loop(impl).kind == mosa::StopKind::Success && g_gs.hits_16 == 2 && impl.heap.deref(out).raw() == expected.raw(),
        "settle_cleanups spills reg frame and preserves args after 16-arg cleanup");
}

// テスト 7: check_tail_loop_abort_and_heap_limit (ADR 0031 Decision 4)
constexpr std::string_view kTailSource =
    "inf :- inf.\ngrow(X) :- grow(f(X)).\ncountdown(0) :- !.\ncountdown(N) :- N > 0, N1 is N - 1, countdown(N1).\n";
constinit rt::UnitTag kTailTag{};
constexpr std::array<std::string_view, 1> kTailAtoms{"f"};
constexpr std::array<rt::NativeCallee, 3> kTailCalls{
    rt::NativeCallee{"user", "inf", 0}, rt::NativeCallee{"user", "grow", 1}, rt::NativeCallee{"user", "countdown", 1}};
struct TailTrace { std::size_t inf_entries = 0, inf_steps = 0, abort_at = 0, halt_at = 0, countdown_entries = 0; } g_tl{};

void inf_0(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state);
void grow_1(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state);
void countdown_1(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state);

void inf_0_step(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  ++g_tl.inf_steps;
  if (g_tl.abort_at != 0 && g_tl.inf_steps == g_tl.abort_at) m.abort_now = true;
  if (g_tl.halt_at != 0 && g_tl.inf_steps == g_tl.halt_at) m.halt_now = true;
  const std::uint64_t cont0 = rt::frame_cont(r, frame);
  if (rt::can_tail_loop(m, r, &inf_0, 0)) { rt::set_reg_cont(r, cont0); return; }
  rt::call_goal(m, r, 0, {}, cont0, r.cut);
}
void inf_0(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  ++g_tl.inf_entries;
  r.tail_budget = rt::kTailLoopBudget;
  while (true) {
    inf_0_step(m, r, frame, state);
    if (!r.tail_loop) return;
    r.tail_loop = false;
    frame = rt::kRegFrame;
    state = rt::kCall;
  }
}
void grow_1_step(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  const Cell term = rt::put_struct(rt::alloc(m, 2), r.atoms[0], std::array<Cell, 1>{rt::arg(r, frame, 0)});
  const std::array<Cell, 1> g0{term};
  const std::uint64_t cont0 = rt::frame_cont(r, frame);
  if (rt::can_tail_loop(m, r, &grow_1, 1)) { rt::set_reg_arg(r, 0, g0[0]); rt::set_reg_cont(r, cont0); return; }
  rt::call_goal(m, r, 1, g0, cont0, r.cut);
}
void grow_1(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  r.tail_budget = rt::kTailLoopBudget;
  while (true) {
    grow_1_step(m, r, frame, state);
    if (!r.tail_loop) return;
    r.tail_loop = false;
    frame = rt::kRegFrame;
    state = rt::kCall;
  }
}
void countdown_1_step(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  const Cell n_cell = rt::deref(rt::arg(r, frame, 0));
  if (n_cell.tag() != mosa::Tag::Int) return rt::fail(m);
  const std::int64_t n = rt::small_value(n_cell);
  if (n == 0) return rt::proceed(m, rt::frame_cont(r, frame));
  if (n < 0) return rt::fail(m);
  const std::array<Cell, 1> g0{rt::small_int(n - 1)};
  const std::uint64_t cont0 = rt::frame_cont(r, frame);
  if (rt::can_tail_loop(m, r, &countdown_1, 2)) { rt::set_reg_arg(r, 0, g0[0]); rt::set_reg_cont(r, cont0); return; }
  rt::call_goal(m, r, 2, g0, cont0, r.cut);
}
void countdown_1(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  ++g_tl.countdown_entries;
  r.tail_budget = rt::kTailLoopBudget;
  while (true) {
    countdown_1_step(m, r, frame, state);
    if (!r.tail_loop) return;
    r.tail_loop = false;
    frame = rt::kRegFrame;
    state = rt::kCall;
  }
}
std::vector<NativeEntry> make_tail_entries() {
  return {entry_of(kTailSource, "inf", 0, &inf_0), entry_of(kTailSource, "grow", 1, &grow_1),
          entry_of(kTailSource, "countdown", 1, &countdown_1)};
}
void check_tail_abort_and_countdown(Machine& machine) {
  auto& impl = mosa::engine_impl(machine);
  const rt::Regs regs = rt::regs(impl, kTailTag);
  g_tl = TailTrace{};
  rt::call_goal(impl, regs, 0, {}, mosa::kNoFrame, 0);
  impl.abort_now = true;
  check(mosa::run_loop(impl).kind == mosa::StopKind::Abort && g_tl.inf_steps == 0 &&
            !impl.native_reg_active && impl.ip != rt::kRegFrame && impl.native_next == nullptr,
        "abort_now before step stops and clears reg_active");
  mosa::drop_run(impl);
  rt::call_goal(impl, regs, 0, {}, mosa::kNoFrame, 0);
  impl.halt_now = true;
  check(mosa::run_loop(impl).kind == mosa::StopKind::Halt && g_tl.inf_steps == 0 &&
            !impl.native_reg_active && impl.ip != rt::kRegFrame && impl.native_next == nullptr,
        "halt_now before step stops and clears reg_active");
  impl.halt_now = false;
  mosa::drop_run(impl);
  const auto saved_stress = impl.gc_stress;
  const auto saved_trigger = impl.gc_trigger;
  impl.gc_stress = 0;
  impl.gc_trigger = impl.gc_threshold;
  g_tl = TailTrace{};
  g_tl.abort_at = 5;
  {
    const mosa::RootScope root(impl, [](mosa::GcVisitor&) {});
    rt::call_goal(impl, regs, 0, {}, mosa::kNoFrame, 0);
    check(mosa::run_loop(impl).kind == mosa::StopKind::Abort && g_tl.inf_entries == 1 && g_tl.inf_steps == 5 &&
              !impl.native_reg_active && impl.ip != rt::kRegFrame && impl.native_next == nullptr,
          "mid-loop abort_now under RootScope stops within kTailLoopBudget and clears reg_active");
  }
  mosa::drop_run(impl);
  g_tl = TailTrace{};
  check(answers(machine, "countdown(1000).") == "true." && g_tl.countdown_entries == 16,
        "countdown(1000) without GC stress takes ceil(1001/65) == 16 outer entries");
  impl.gc_trigger = 0;
  g_tl = TailTrace{};
  check(answers(machine, "countdown(1000).") == "true." && g_tl.countdown_entries == 1001,
        "countdown(1000) with gc_trigger == 0 returns to trampoline 1001 times");
  impl.gc_stress = saved_stress;
  impl.gc_trigger = saved_trigger;
}
void check_tail_loop_abort_and_heap_limit() {
  const auto entries = make_tail_entries();
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"tail", kTailSource, &kTailTag, entries, kTailAtoms, kTailCalls}),
        "install tail");
  check_tail_abort_and_countdown(*machine);
  auto small = Machine::create(4096);
  check(rt::install_unit(*small, rt::NativeUnit{"tail", kTailSource, &kTailTag, entries, kTailAtoms, kTailCalls}),
        "install tail small");
  bool hit_limit = false;
  try {
    static_cast<void>(small->query("grow(a)."));
  } catch (const mosa::ResourceLimit& err) {
    hit_limit = (std::string_view{err.what()} == "heap_limit");
  }
  mosa::drop_run(mosa::engine_impl(*small));
  check(hit_limit && answers(*small, "X = ok.") == "X = ok.", "grow hits heap_limit and recovers after drop_run");
}

}  // namespace

int main() {
  check_o1_unit_resolution_across_deque_growth();
  check_unit_slot_overflow_fallback();
  check_zero_heap_frame_on_deterministic_calls();
  check_spill_on_choice_and_interpret_no_double_alloc();
  check_gc_roots_and_stale_slots();
  check_settle_cleanups_spills_reg_frame();
  check_tail_loop_abort_and_heap_limit();
  return mosa_test::failures() == 0 ? 0 : 1;
}
