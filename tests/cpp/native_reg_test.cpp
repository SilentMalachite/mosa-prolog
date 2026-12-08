// ADR 0031 Decision 1 の単体テスト。
// std::deque<rt::UnitState> への移行と、O(1) UnitState* 解決（call・resume_frame 再開・push_alternative 再試行・
// push_branch/push_soft 分岐再試行、および 1,023 単位超えの native_proc_units フォールバックと detach_native 後維持）を確かめる。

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
    rt::push_alternative(m, r, frame, &u0_entry_2, kAltStates);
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
    (void)rt::push_soft(m, br, r.cut);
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

  // Ruling 1: slot >= 1023 の単位が detach_native された後も、開いている Ctrl::Native 継続枠は native_proc_units から解決できる。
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

}  // namespace

int main() {
  check_o1_unit_resolution_across_deque_growth();
  check_unit_slot_overflow_fallback();
  return mosa_test::failures() == 0 ? 0 : 1;
}
