// Review 0.5.9 Wave 4 (M-7, M-10):
// rt::install_unit の HaltSetAside 境界、DebugConsole 未接続時のネイティブ維持（ADR 0028）、
// DebugConsole 接続時の IR バイパス、および redo_native のゴール枠妥当性検査を検証する。
#include "debugger_support.hpp"

#include "machine/internal.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"
#include "mosa/runtime.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>

namespace mosa_gen::mdbg_5fnative {
mosa::rt::NativeUnit unit(std::string_view source);
}

namespace {

using namespace debugger_support;

std::filesystem::path tmp_file(std::string_view name) {
  const auto path = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / name;
  std::filesystem::create_directories(path.parent_path());
  return path;
}

std::string prolog_path(const std::filesystem::path& path) {
  std::string out = "'";
  for (const char ch : mosa::utf8_from_path(path)) {
    if (ch == '\'') out += "''";
    else if (ch == '\\') out += "\\\\";
    else out.push_back(ch);
  }
  out.push_back('\'');
  return out;
}

void write_file(const std::filesystem::path& path, std::string_view text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
}

std::string read_file_text(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream buf;
  buf << in.rdbuf();
  return buf.str();
}

struct CerrCapture {
  std::ostringstream buf;
  std::streambuf* saved = std::cerr.rdbuf(buf.rdbuf());
  CerrCapture() = default;
  ~CerrCapture() { restore(); }
  CerrCapture(const CerrCapture&) = delete;
  CerrCapture& operator=(const CerrCapture&) = delete;
  void restore() {
    if (saved == nullptr) return;
    std::cerr.rdbuf(saved);
    saved = nullptr;
  }
};

void attach_creep(mosa::Machine& machine, std::string& out) {
  auto& impl = mosa::engine_impl(machine);
  impl.message_lang = mosa::MessageLanguage::En;
  mosa::DebugConsole console;
  console.write = [&out](std::string_view text) { out += text; };
  console.read_line = [](std::string& line) {
    line = "c\n";
    return true;
  };
  impl.debug.console = std::move(console);
}

void make_dbg_native_pair(std::unique_ptr<mosa::Machine>& native, std::unique_ptr<mosa::Machine>& interp) {
  const std::string src =
      read_file_text(std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "cpp" / "data" / "dbg_native.pl");
  native = mosa::Machine::create();
  interp = mosa::Machine::create();
  mosa_test::check(native->load_program(":- use_module(library(lists)).\n").ok, "m10 native load lists");
  mosa_test::check(mosa::rt::install_unit(*native, mosa_gen::mdbg_5fnative::unit(src)), "m10 install dbg_native");
  mosa_test::check(interp->load_program(src).ok, "m10 interp load dbg_native");
  auto& n_impl = mosa::engine_impl(*native);
  const auto mod = n_impl.atoms.intern("dbg_native");
  struct PredSpec {
    std::string_view name;
    std::uint16_t arity;
  };
  for (const auto& [name, arity] : std::array<PredSpec, 5>{{
           {"calc", std::uint16_t{2}},
           {"cmp_all", std::uint16_t{2}},
           {"types_all", std::uint16_t{1}},
           {"lib_call", std::uint16_t{2}},
           {"two_step", std::uint16_t{2}},
       }}) {
    const auto* pred = mosa::find_pred(n_impl, mosa::PredKey{mod, n_impl.atoms.intern(name), arity});
    mosa_test::check(pred != nullptr && pred->native != nullptr, "m10 attached " + std::string{name});
  }
}

// M-10: mosac 生成単位で全 5 述語が native 接続された状態でも、trace/leap で IR 実行へ切り替わり全 4 ポートが出る。
void check_m10_inline_and_lib_ports() {
  std::unique_ptr<mosa::Machine> native, interp;
  make_dbg_native_pair(native, interp);
  std::string n_out, i_out;
  attach_creep(*native, n_out);
  attach_creep(*interp, i_out);
  const std::string trace_goal =
      "(trace, dbg_native:calc(3, R), R == 4, dbg_native:cmp_all(2, 3), dbg_native:types_all(ok),"
      " dbg_native:lib_call([a], L), L == [a, z]).";
  mosa_test::check(native->query(trace_goal).kind == mosa::StopKind::Success &&
                       interp->query(trace_goal).kind == mosa::StopKind::Success,
                   "m10 trace goal succeeds on both");
  mosa_test::check(n_out == i_out, "m10 trace output identical between native and interp");
  for (const std::string_view needle :
       {" is ", "4=4", "2=:=2", "2=\\=3", "2<3", "3>2", "2=<3", "3>=2", "var(", "nonvar(", "atom(", "integer(",
        "float(", "number(", "atomic(", "compound(", "append([a],[z],"}) {
    mosa_test::check(n_out.find(needle) != std::string::npos,
                     "m10 trace includes port for [" + std::string{needle} + "], got [" + n_out + "]");
  }
  n_out.clear();
  i_out.clear();
  bool leap_ok = false;
  const std::string leap_goal =
      "(nodebug, spy((is)/2), spy((=)/2), spy(integer/1), spy(lists:append/3), debug,"
      " dbg_native:calc(3, 4), dbg_native:types_all(ok), dbg_native:lib_call([a], [a, z])).";
  {
    CerrCapture cap;
    leap_ok = native->query(leap_goal).kind == mosa::StopKind::Success &&
              interp->query(leap_goal).kind == mosa::StopKind::Success;
  }
  mosa_test::check(leap_ok && n_out == i_out && n_out.find(" is ") != std::string::npos &&
                       n_out.find("4=4") != std::string::npos && n_out.find("integer(1)") != std::string::npos &&
                       n_out.find("append([a],[z],") != std::string::npos,
                   "m10 leap matches interpreter and stops at inline and lib spy targets, got [" + n_out + "]");
  mosa_test::check(native->query("(nodebug, dbg_native:calc(4, 5), dbg_native:lib_call([b], [b, z])).").kind ==
                       mosa::StopKind::Success,
                   "m10 succeeds after nodebug");
}

// M-10: debug_on == false で第 1 節がネイティブ選択点を積んだ後に trace/debug を有効化してバックトラックしても、
// redo_native が第 2 節を IR 実行へ切り替えてインライン組込と Lib:G の 4 ポートを出す。
void check_m10_mid_query_redo_native() {
  std::unique_ptr<mosa::Machine> native, interp;
  make_dbg_native_pair(native, interp);
  std::string n_out, i_out;
  attach_creep(*native, n_out);
  attach_creep(*interp, i_out);
  const std::string mid_trace =
      "(nodebug, dbg_native:two_step(X, R), (X == 1 -> (trace, fail) ; R == [3, z])).";
  mosa_test::check(native->query(mid_trace).kind == mosa::StopKind::Success &&
                       interp->query(mid_trace).kind == mosa::StopKind::Success,
                   "m10 mid-query trace succeeds on both");
  mosa_test::check(n_out == i_out && n_out.find(" is ") != std::string::npos &&
                       n_out.find("append([3],[z],") != std::string::npos,
                   "m10 mid-query trace falls back to IR on redo_native, got [" + n_out + "]");
  n_out.clear();
  i_out.clear();
  bool mid_leap_ok = false;
  const std::string mid_leap =
      "(nodebug, nospyall, spy((is)/2), spy(lists:append/3), nodebug,"
      " dbg_native:two_step(X, R), (X == 1 -> (debug, fail) ; R == [3, z])).";
  {
    CerrCapture cap;
    mid_leap_ok = native->query(mid_leap).kind == mosa::StopKind::Success &&
                  interp->query(mid_leap).kind == mosa::StopKind::Success;
  }
  mosa_test::check(mid_leap_ok && n_out == i_out && n_out.find(" is ") != std::string::npos &&
                       n_out.find("append([3],[z],") != std::string::npos,
                   "m10 mid-query leap falls back to IR on redo_native, got [" + n_out + "]");
}

constinit mosa::rt::UnitTag kRedoFallbackTag{}, kInstallStopTag{}, kNoConsoleTag{}, kGuardFrameTag{};
constexpr std::array<std::uint32_t, 1> kRedoAlt2{mosa::rt::state_of(2, 0)};
constexpr std::array<std::string_view, 3> kRedoAtoms{":", "user", "ok"};
constexpr std::array<mosa::rt::NativeCallee, 1> kRedoCalls{mosa::rt::NativeCallee{"user", "w4_mp_step", 0}};
std::size_t g_w4_mp_native_hits = 0;
std::size_t g_w4_install_hits = 0;
std::size_t g_w4_nocon_hits = 0;
std::size_t g_w4_guard_hits = 0;

mosa::rt::NativeEntry make_entry(std::string_view source, std::string_view name, std::uint16_t arity,
                                 mosa::rt::NativeProc proc) {
  auto tmp = mosa::Machine::create();
  mosa_test::check(tmp->load_program(source).ok, "m10 fallback fingerprint load");
  auto& impl = mosa::engine_impl(*tmp);
  const auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern(name), arity});
  mosa_test::check(pred != nullptr, "m10 fallback fingerprint pred");
  return mosa::rt::NativeEntry{"user", name, arity, mosa::clause_fingerprint(impl.atoms, *pred), proc};
}

void w4_mp_proc(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == mosa::rt::kCall) {
    frame = mosa::rt::push_alternative(m, r, frame, &w4_mp_proc, kRedoAlt2);
    return mosa::rt::call_goal(m, r, 0, {}, mosa::rt::frame_cont(r, frame), r.cut);
  }
  if (state == mosa::rt::state_of(2, 0)) {
    ++g_w4_mp_native_hits;
    const mosa::Cell arg0 = mosa::rt::qualify(m, mosa::rt::arg(r, frame, 0), mosa::rt::frame_module(r, frame));
    const std::array<mosa::Cell, 2> parts{mosa::rt::atom_cell(r.atoms[1]), mosa::rt::atom_cell(r.atoms[2])};
    const mosa::Cell expected = mosa::rt::put_struct(mosa::rt::alloc(m, 3), r.atoms[0], parts);
    if (!mosa::rt::unify(m, arg0, expected)) return mosa::rt::fail(m);
    return mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
  }
  mosa::rt::fail(m);
}

void w4_unmapped_proc(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == mosa::rt::kCall) {
    frame = mosa::rt::push_alternative(m, r, frame, &w4_unmapped_proc, kRedoAlt2);
    if (!mosa::rt::unify(m, mosa::rt::arg(r, frame, 0), mosa::rt::small_int(1))) return mosa::rt::fail(m);
    return mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
  }
  if (state == mosa::rt::state_of(2, 0)) {
    if (!mosa::rt::unify(m, mosa::rt::arg(r, frame, 0), mosa::rt::small_int(2))) return mosa::rt::fail(m);
    return mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
  }
  mosa::rt::fail(m);
}

// M-10: redo_native はデタッチ後の旧世代選択点（meta_predicate 変更後）および節位置非対応の手書き NativeProc で
// enter_clause へ誤遷移せず元の proc へ安全にフォールバックする。
void check_m10_redo_native_detached_and_unmapped() {
  const auto step_file = tmp_file("w4_m10_step.pl");
  const auto repl_file = tmp_file("w4_m10_repl.pl");
  write_file(repl_file, "w4_mp(replaced_without_meta).\n");
  // (consult(F), true) を一般ディレクティブとして run_parked で実行し、外の選択点を parked に退避して置換する。
  write_file(step_file, ":- consult(" + prolog_path(repl_file) + "), true.\n");
  constexpr std::string_view kSrc = ":- meta_predicate(w4_mp(0)).\nw4_mp(_) :- w4_mp_step.\nw4_mp(user:ok).\n"
                                    "w4_unmapped(1).\n";
  const std::array<mosa::rt::NativeEntry, 2> entries{make_entry(kSrc, "w4_mp", 1, &w4_mp_proc),
                                                     make_entry(kSrc, "w4_unmapped", 1, &w4_unmapped_proc)};
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  std::string ports;
  attach_creep(*machine, ports);
  mosa_test::check(mosa::rt::install_unit(
                       *machine, mosa::rt::NativeUnit{"w4_fb", kSrc, &kRedoFallbackTag, entries, kRedoAtoms, kRedoCalls}),
                   "m10 fallback install_unit");
  mosa_test::check(
      machine->load_program("w4_mp_step :- consult(" + prolog_path(step_file) + "), trace, fail.\n").ok,
      "m10 fallback load step");
  g_w4_mp_native_hits = 0;
  // 第 1 節で w4_mp/1 を meta なし定義へ置換（detach_native）した後のバックトラックが旧 meta を保つ。
  mosa_test::check(machine->query("nodebug, w4_mp(ok).").kind == mosa::StopKind::Success && g_w4_mp_native_hits == 1,
                   "m10 detached choice falls back to proc preserving old meta_predicate");
  const auto* after_mp = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("w4_mp"), 1});
  mosa_test::check(after_mp != nullptr && after_mp->native == nullptr && after_mp->meta.empty() &&
                       machine->query("nodebug, w4_mp(replaced_without_meta).").kind == mosa::StopKind::Success,
                   "m10 w4_mp was genuinely detached and replaced without meta_predicate");
  // 1 節しかない w4_unmapped/1 に状態 2<<16 を積む手書き proc でも !position で失敗せず proc へ戻る。
  mosa_test::check(
      machine->query("(nodebug, w4_unmapped(X), (X == 1 -> (trace, fail) ; X == 2)).").kind == mosa::StopKind::Success,
      "m10 unmapped native state falls back to proc instead of failing");
  std::error_code ec;
  std::filesystem::remove(step_file, ec);
  std::filesystem::remove(repl_file, ec);
}

void w4_inst_proc(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != mosa::rt::kCall) return mosa::rt::fail(m);
  ++g_w4_install_hits;
  if (!mosa::rt::unify(m, mosa::rt::arg(r, frame, 0), mosa::rt::small_int(42))) return mosa::rt::fail(m);
  mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
}

std::unique_ptr<mosa::Machine> make_stopped_machine_for_install(int mode, Scripted& script) {
  auto machine = mosa::Machine::create();
  mosa::engine_impl(*machine).message_lang = mosa::MessageLanguage::En;
  mosa_test::check(machine->load_program(":- dynamic(ran_cleanup/0).\n:- dynamic(dir_ran/0).\nt.\n").ok,
                   "m7 install stop base");
  constexpr std::string_view kOldSrc = "p(1).\np(2).\nq(1).\n";
  mosa::rt::embed(*machine, "w4_inst_emb.pl", kOldSrc);
  mosa_test::check(mosa::rt::install_unit(*machine, mosa::rt::NativeUnit{"w4_inst_emb.pl", kOldSrc, nullptr, {}, {}, {}}),
                   "m7 install initial embedded unit");
  if (mode == 0) {
    const auto st = machine->query("setup_call_cleanup(true, (p(X), halt(7)), assertz(ran_cleanup)).");
    mosa_test::check(st.kind == mosa::StopKind::Halt && st.halt_code == 7, "m7 install mode 0 halt");
  } else if (mode == 1) {
    script = Scripted{" Call: (1) t ? ", "a", {}, {}, false};
    give_script(*machine, script);
    const auto st = machine->query("setup_call_cleanup(true, (p(X), trace, t), assertz(ran_cleanup)).");
    mosa_test::check(st.kind == mosa::StopKind::Abort && script.used, "m7 install mode 1 abort");
  } else {
    const auto st = machine->query("setup_call_cleanup(true, p(X), assertz(ran_cleanup)).");
    mosa_test::check(st.kind == mosa::StopKind::Success && st.more, "m7 install mode 2 open");
    machine->halt(17);
  }
  return machine;
}

// M-7: halt / abort / Machine::halt() 直後の rt::install_unit が終了済み選択点を破棄して述語置換・指令実行・
// 構文エラー診断保持を行い、停止状態と新停止優先も consult / load_program と一致することを検証する。
void check_m7_install_unit_after_stops() {
  constexpr std::string_view kNewSrc = "p(42).\n:- assertz(dir_ran).\n";
  const std::array<mosa::rt::NativeEntry, 1> entries{make_entry(kNewSrc, "p", 1, &w4_inst_proc)};
  for (const int mode : {0, 1, 2}) {
    Scripted script{};
    auto machine = make_stopped_machine_for_install(mode, script);
    mosa_test::check(!mosa::rt::install_unit(*machine, mosa::rt::NativeUnit{"w4_bad_plain", "broken(\n", nullptr, {}, {}, {}}) &&
                         !machine->diagnostic().empty(),
                     "m7 install_unit keeps plain syntax diagnostic after stop");
    mosa::rt::embed(*machine, "w4_bad_emb.pl", "broken(\n");
    mosa_test::check(!mosa::rt::install_unit(*machine, mosa::rt::NativeUnit{"w4_bad_emb.pl", "broken(\n", nullptr, {}, {}, {}}) &&
                         machine->diagnostic().find("w4_bad_emb.pl") != std::string::npos,
                     "m7 install_unit keeps embedded syntax diagnostic after stop");
    // 同じ埋め込みキーを再登録するため prepared から一度外した再読込と同等に、別埋め込みキーと通常置換を確かめる。
    mosa::engine_impl(*machine).prepared.clear();
    mosa::rt::embed(*machine, "w4_inst_emb.pl", kNewSrc);
    mosa_test::check(
        mosa::rt::install_unit(*machine, mosa::rt::NativeUnit{"w4_inst_emb.pl", kNewSrc, &kInstallStopTag, entries, {}, {}}),
        "m7 install_unit replaces running pred and runs directive after stop");
    const auto next = machine->next();
    const bool stop_kept = mode == 1 ? next.kind == mosa::StopKind::Abort
                                     : (next.kind == mosa::StopKind::Halt && next.halt_code == (mode == 0 ? 7 : 17));
    mosa_test::check(stop_kept, "m7 install_unit preserves prior stop on next()");
    g_w4_install_hits = 0;
    const std::string verify_goal = mode == 1 ? "nodebug, p(42), dir_ran, \\+ current_predicate(q/1)."
                                              : "nodebug, p(42), dir_ran, \\+ current_predicate(q/1), \\+ ran_cleanup.";
    mosa_test::check(machine->query(verify_goal).kind == mosa::StopKind::Success && g_w4_install_hits == 1,
                     "m7 install_unit attaches native proc and skips halted cleanup");
  }
  Scripted override_script{};
  auto override_m = make_stopped_machine_for_install(0, override_script);
  mosa_test::check(!mosa::rt::install_unit(*override_m, mosa::rt::NativeUnit{"w4_halt5", ":- halt(5).\n", nullptr, {}, {}, {}}),
                   "m7 install_unit directive halt(5) stops load");
  const auto next5 = override_m->next();
  mosa_test::check(next5.kind == mosa::StopKind::Halt && next5.halt_code == 5,
                   "m7 install_unit directive halt(5) overrides prior halt(7)");
}

void w4_nocon_proc(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == mosa::rt::kCall) {
    ++g_w4_nocon_hits;
    frame = mosa::rt::push_alternative(m, r, frame, &w4_nocon_proc, kRedoAlt2);
    if (!mosa::rt::unify(m, mosa::rt::arg(r, frame, 0), mosa::rt::small_int(1))) return mosa::rt::fail(m);
    return mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
  }
  if (state == mosa::rt::state_of(2, 0)) {
    ++g_w4_nocon_hits;
    if (!mosa::rt::unify(m, mosa::rt::arg(r, frame, 0), mosa::rt::small_int(2))) return mosa::rt::fail(m);
    return mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
  }
  mosa::rt::fail(m);
}

// M-10 / ADR 0028: DebugConsole 未接続時は debug_on == true でも enter_user / call_goal / can_tail_loop / redo_native が
// ネイティブ実行を維持し、DebugConsole 接続後は即座に IR バイパスへ切り替わることを検証する。
void check_m10_no_console_keeps_native() {
  constexpr std::string_view kSrc = "w4_nc(1).\nw4_nc(2).\nw4_nc_loop(0).\n";
  auto loop_proc = +[](mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
    if (state != mosa::rt::kCall) return mosa::rt::fail(m);
    ++g_w4_nocon_hits;
    if (!mosa::rt::unify(m, mosa::rt::arg(r, frame, 0), mosa::rt::small_int(0))) return mosa::rt::fail(m);
    mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
  };
  constexpr std::array<mosa::rt::NativeCallee, 2> kCalls{mosa::rt::NativeCallee{"user", "w4_nc", 1},
                                                         mosa::rt::NativeCallee{"user", "w4_nc_loop", 1}};
  const std::array<mosa::rt::NativeEntry, 2> entries{make_entry(kSrc, "w4_nc", 1, &w4_nocon_proc),
                                                     make_entry(kSrc, "w4_nc_loop", 1, loop_proc)};
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  mosa_test::check(!impl.debug.console.has_value(), "m10 no-console default");
  mosa_test::check(
      mosa::rt::install_unit(*machine, mosa::rt::NativeUnit{"w4_nc_u", kSrc, &kNoConsoleTag, entries, {}, kCalls}),
      "m10 no-console install");
  g_w4_nocon_hits = 0;
  mosa_test::check(
      machine->query("(trace, w4_nc(2), w4_nc_loop(0), nodebug, w4_nc(X), (X == 1 -> (trace, fail) ; X == 2)).").kind ==
          mosa::StopKind::Success,
      "m10 no-console trace query succeeds");
  mosa_test::check(impl.debug_on && g_w4_nocon_hits == 5,
                   "m10 no-console keeps native on enter_user and redo_native under trace");
  const std::size_t saved_trigger = impl.gc_trigger;
  impl.gc_trigger = impl.gc_threshold;
  mosa::rt::Regs regs = mosa::rt::regs(impl, kNoConsoleTag);
  regs.tail_budget = mosa::rt::kTailLoopBudget;
  mosa_test::check(mosa::rt::can_tail_loop(impl, regs, loop_proc, 1),
                   "m10 no-console keeps can_tail_loop true when debug_on");
  impl.gc_trigger = saved_trigger;
  const std::array<mosa::Cell, 1> args{mosa::rt::small_int(0)};
  mosa::rt::call_goal(impl, regs, 1, args, mosa::kNoFrame, 0);
  mosa_test::check(impl.native_next == loop_proc && impl.native_reg_active,
                   "m10 no-console keeps direct register call_goal when debug_on");
  mosa::drop_run(impl);
  std::string ports;
  attach_creep(*machine, ports);
  g_w4_nocon_hits = 0;
  mosa_test::check(machine->query("(trace, w4_nc(2), w4_nc_loop(0)).").kind == mosa::StopKind::Success &&
                       g_w4_nocon_hits == 0 && ports.find("w4_nc(2)") != std::string::npos,
                   "m10 attaching DebugConsole switches debug_on execution to IR ports");
}

int g_w4_guard_mode = 0;

void w4_guard_proc(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == mosa::rt::kCall) {
    frame = mosa::rt::push_alternative(m, r, frame, &w4_guard_proc, kRedoAlt2);
    auto& top = m.stack.back();
    if (g_w4_guard_mode == 0) {
      // 2 引数述語に対しヒープ末尾の 1 引数ゴール枠（5 語 < need 6 語）を置き、境界検査を検証する。
      const std::array<mosa::Cell, 1> one_arg{mosa::rt::small_int(7)};
      top.redo_goal = mosa::write_goal_frame(m, m.atoms.intern("w4_guard"), m.user_module, r.cut,
                                             mosa::rt::frame_cont(r, frame), one_arg);
    } else if (g_w4_guard_mode == 1) {
      // 制御枠（word0 == 0, kNativeBit == 0）の後ろに余白を置き、語 0 == 0 検査を単独検証する。
      top.redo_goal = mosa::push_extra(m, mosa::Extra{});
      (void)mosa::rt::alloc(m, 4);
    } else if (g_w4_guard_mode == 2) {
      top.redo_goal = mosa::kNoFrame;
    } else if (g_w4_guard_mode == 3) {
      top.redo_goal = mosa::rt::kRegFrame;
    } else {
      // 1 引数ゴール枠の後ろに余白を置き、境界と語 0 を通過した後の goal_word_arity != pred.arity 検査を単独検証する。
      const std::array<mosa::Cell, 1> one_arg{mosa::rt::small_int(7)};
      top.redo_goal = mosa::write_goal_frame(m, m.atoms.intern("w4_guard"), m.user_module, r.cut,
                                             mosa::rt::frame_cont(r, frame), one_arg);
      (void)mosa::rt::alloc(m, 4);
    }
    top.heap_mark = m.heap.size();
    return mosa::rt::fail(m);
  }
  if (state == mosa::rt::state_of(2, 0)) {
    ++g_w4_guard_hits;
    return mosa::rt::proceed(m, mosa::kNoFrame);
  }
  mosa::rt::fail(m);
}

// M-10: redo_native と clause_alternative が境界不足枠・制御枠（word0 == 0）・番兵・アリティ不一致枠を弾き、
// enter_clause での枠外ヒープ参照を起こさず proc へ安全にフォールバックすることを検証する。
void check_m10_redo_native_invalid_goal_frames() {
  constexpr std::string_view kSrc = "w4_guard(1, a).\nw4_guard(2, b).\n";
  const std::array<mosa::rt::NativeEntry, 1> entries{make_entry(kSrc, "w4_guard", 2, &w4_guard_proc)};
  for (const int mode : {0, 1, 2, 3, 4}) {
    for (const bool test_detach : {false, true}) {
      auto machine = mosa::Machine::create();
      auto& impl = mosa::engine_impl(*machine);
      std::string ports;
      attach_creep(*machine, ports);
      mosa_test::check(
          mosa::rt::install_unit(*machine, mosa::rt::NativeUnit{"w4_gf", kSrc, &kGuardFrameTag, entries, {}, {}}),
          "m10 guard frame install");
      g_w4_guard_mode = mode;
      g_w4_guard_hits = 0;
      impl.debug_on = false;
      auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("w4_guard"), 2});
      mosa_test::check(pred != nullptr && pred->native == &w4_guard_proc, "m10 guard attached");
      const std::array<mosa::Cell, 2> args{mosa::rt::small_int(2), impl.heap.atom(impl.atoms.intern("b"))};
      const std::uint64_t goal =
          mosa::write_goal_frame(impl, impl.atoms.intern("w4_guard"), impl.user_module, 0, mosa::kNoFrame, args);
      mosa::call_native(impl, pred->native, pred->native_unit,
                        mosa::PredKey{pred->module, pred->name, pred->arity}, goal);
      mosa_test::check(impl.failed && !impl.stack.empty(), "m10 guard choice pushed");
      if (test_detach) {
        mosa::detach_native(impl, *pred);
        mosa_test::check(impl.scan_log.empty(), "m10 clause_alternative rejects invalid goal frame on detach");
      }
      impl.failed = false;
      impl.debug_on = true;
      mosa_test::check(mosa::redo_native(impl) && g_w4_guard_hits == 1 && impl.ip == mosa::kNoFrame,
                       "m10 redo_native rejects invalid goal frame and falls back to proc");
      mosa::drop_run(impl);
    }
  }
}

}  // namespace

void run_debugger_wave4_native_tests() {
  check_m10_inline_and_lib_ports();
  check_m10_mid_query_redo_native();
  check_m10_redo_native_detached_and_unmapped();
  check_m7_install_unit_after_stops();
  check_m10_no_console_keeps_native();
  check_m10_redo_native_invalid_goal_frames();
}
