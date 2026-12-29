// ADR 0031（Phase B）の翻訳単位登録・ICF 分離・オーバーフロースロット・再アタッチ安全性テスト。
// 同一 NativeProc 番地（リンカ ICF）の述語・単位分離、同梱ライブラリ失敗時のロールバック、
// install_unit 失敗時の既存 UnitState 保護、slot >= 1023 の GC コンパクション耐性、同一 UnitTag 再登録を検証する。

#include "harness.hpp"

#include "machine/internal.hpp"
#include "mosa/machine.hpp"
#include "mosa/runtime.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using mosa::Cell;
using mosa::Machine;
namespace rt = mosa::rt;
using mosa_test::check;

rt::NativeEntry entry_of(std::string_view source, std::string_view name, std::uint16_t arity, rt::NativeProc proc) {
  auto machine = Machine::create();
  check(machine->load_program(source).ok, "fingerprint load");
  auto& impl = mosa::engine_impl(*machine);
  const auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern(name), arity});
  check(pred != nullptr, "fingerprint pred");
  return rt::NativeEntry{"user", name, arity, mosa::clause_fingerprint(impl.atoms, *pred), proc};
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

// テスト 1: 同一単位の 2 述語がリンカ ICF 等で同じ NativeProc 番地を共有しても、選択点に刻印された定義先 PredKey で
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

constexpr std::string_view kRbLibSrc =
    ":- module(rb_ghost_mod, [rb_ghost/1]).\nrb_helper(X) :- user:rb_caller_ok(X).\n"
    "rb_ghost(X) :- rb_helper(X).\nuser:rb_user_ghost(X) :- rb_ghost_mod:rb_helper(X).\n";
constexpr std::string_view kRbCallerSrc = "rb_caller_ok(alive).\nrb_call_ghost(X) :- rb_user_ghost(X).\n";
constinit rt::UnitTag kRbLibTag{}, kRbCallerTag{};
constexpr std::array<std::string_view, 1> kRbCallerAtoms{"alive"};
constexpr std::array<rt::NativeCallee, 2> kRbLibCalls{rt::NativeCallee{"rb_ghost_mod", "rb_helper", 1},
                                                      rt::NativeCallee{"user", "rb_caller_ok", 1}};
constexpr std::array<rt::NativeCallee, 2> kRbCallerCalls{rt::NativeCallee{"user", "rb_user_ghost", 1},
                                                         rt::NativeCallee{"rb_ghost_mod", "rb_ghost", 1}};
std::size_t g_rb_helper_calls = 0;

void rb_caller_ok_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  if (!rt::unify(m, rt::arg(r, frame, 0), rt::atom_cell(r.atoms[0]))) return rt::fail(m);
  rt::proceed(m, rt::frame_cont(r, frame));
}

void rb_helper_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  ++g_rb_helper_calls;
  const std::array<Cell, 1> args{rt::arg(r, frame, 0)};
  rt::call_goal(m, r, 1, args, rt::frame_cont(r, frame), r.cut);
}

void rb_ghost_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  const std::array<Cell, 1> args{rt::arg(r, frame, 0)};
  rt::call_goal(m, r, 0, args, rt::frame_cont(r, frame), r.cut);
}

void rb_caller_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  const std::array<Cell, 1> args{rt::arg(r, frame, 0)};
  rt::call_goal(m, r, 0, args, rt::frame_cont(r, frame), r.cut);
}

void register_rb_ghost_bundle() {
  auto scratch = Machine::create();
  check(scratch->load_program(kRbCallerSrc).ok && scratch->load_program(kRbLibSrc).ok, "scratch load rb_ghost_lib");
  auto& s_impl = mosa::engine_impl(*scratch);
  const auto mod_id = s_impl.atoms.intern("rb_ghost_mod");
  const auto* helper_pred = mosa::find_pred(s_impl, mosa::PredKey{mod_id, s_impl.atoms.intern("rb_helper"), 1});
  const auto* ghost_pred = mosa::find_pred(s_impl, mosa::PredKey{mod_id, s_impl.atoms.intern("rb_ghost"), 1});
  const auto* user_ghost = mosa::find_pred(s_impl, mosa::PredKey{s_impl.user_module, s_impl.atoms.intern("rb_user_ghost"), 1});
  check(helper_pred != nullptr && ghost_pred != nullptr && user_ghost != nullptr, "rb_ghost_lib preds found in scratch");
  static const std::array<rt::NativeEntry, 3> lib_entries{
      rt::NativeEntry{"rb_ghost_mod", "rb_helper", 1, mosa::clause_fingerprint(s_impl.atoms, *helper_pred), &rb_helper_proc},
      rt::NativeEntry{"rb_ghost_mod", "rb_ghost", 1, mosa::clause_fingerprint(s_impl.atoms, *ghost_pred), &rb_ghost_proc},
      rt::NativeEntry{"user", "rb_user_ghost", 1, mosa::clause_fingerprint(s_impl.atoms, *user_ghost), &rb_ghost_proc}};
  rt::bundle_library("rb_ghost_lib",
                     rt::NativeUnit{"library(rb_ghost_lib)", kRbLibSrc, &kRbLibTag, lib_entries, {}, kRbLibCalls});
}

// テスト 2: 同梱ライブラリの attach_bundled_library 後にインポート誤りや後続構文エラーで読み込みが失敗し
// rollback_preds で新規作成述語が消去されたとき、呼び出し元と同梱 UnitState 双方の NativeCall にダングリング proc/unit が
// 残留せず、再試行時には再利用された同梱 UnitState の受信・送信 calls が再結合されることを検証（AB6-m02）。
void check_failed_bundled_load_detaches_erased_preds() {
  register_rb_ghost_bundle();
  const std::vector<rt::NativeEntry> caller_entries{entry_of(kRbCallerSrc, "rb_caller_ok", 1, &rb_caller_ok_proc),
                                                    entry_of(kRbCallerSrc, "rb_call_ghost", 1, &rb_caller_proc)};
  constexpr std::array<std::pair<std::string_view, bool>, 2> kBadLoads{{
      {":- use_module(library(rb_ghost_lib), [no_such/1]).\n", true},
      {":- use_module(library(rb_ghost_lib), []).\nbroken(.\n", false},
  }};
  for (const auto& [bad_load, import_fails] : kBadLoads) {
    auto native = Machine::create();
    check(rt::install_unit(*native,
                           rt::NativeUnit{"rb_caller", kRbCallerSrc, &kRbCallerTag, caller_entries, kRbCallerAtoms, kRbCallerCalls}),
          "install rb_caller");
    auto interp = Machine::create();
    check(interp->load_program(kRbCallerSrc).ok, "interp load rb_caller");
    check(!native->load_program(bad_load).ok && !interp->load_program(bad_load).ok, "bundled load fails as expected");
    auto& impl = mosa::engine_impl(*native);
    if (import_fails) {
      check(impl.native_units.size() == 1, "import-list failure allocates no bundled UnitState slot");
    } else {
      const auto slots = impl.native_units.size();
      check(!native->load_program(bad_load).ok && impl.native_units.size() == slots,
            "retrying a failed parent load does not accumulate bundled UnitState slots");
      check(impl.native_units[1].calls[0].proc == nullptr && impl.native_units[1].calls[0].unit == nullptr,
            "rolled-back bundled UnitState clears its own internal outgoing NativeCall");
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
    g_rb_helper_calls = 0;
    check(native->load_program(":- use_module(library(rb_ghost_lib)).\n").ok &&
              native->query("rb_call_ghost(alive).").kind == mosa::StopKind::Success && g_rb_helper_calls == 1,
          "subsequent valid use_module reattaches bundled library and runs internal NativeCall natively");
    check(impl.native_units.size() == 2 && impl.native_units[0].calls[0].unit == &impl.native_units[1] &&
              impl.native_units[1].calls[0].proc == &rb_helper_proc && impl.native_units[1].calls[0].unit == &impl.native_units[1] &&
              impl.native_units[1].calls[1].proc == &rb_caller_ok_proc && impl.native_units[1].calls[1].unit == &impl.native_units[0],
          "successful retry rebinds both incoming and outgoing NativeCalls on reused bundled UnitState");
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

// テスト 3: install_unit の load_unit が失敗（開いた選択点下の predicate_running や構文エラー）したとき、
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

  // enter_user 経由のヒープゴール枠経路（選択点あり・なし双方）でも Ctrl::Native 再開枠の frame_cut が通ること。
  const auto heap1 = machine->query("(K = a ; K = b), inst_leaf(V).");
  const std::string heap1_s = mosa::format_answer(*machine, heap1);
  const auto heap2 = machine->next();
  const std::string heap2_s = mosa::format_answer(*machine, heap2);
  check(heap1.kind == mosa::StopKind::Success && heap1.more && heap1_s == "K = a, V = ok" &&
            heap2.kind == mosa::StopKind::Success && !heap2.more && heap2_s == "K = b, V = ok" &&
            g_inst_leaf_resumes == 4,
        "heap goal frame path returns same two solutions and verifies resume frame_cut");

  // デバッガ有効時（Leap・スパイなし）は IR バイパスとなり、同じ 2 解を返しつつネイティブ再入しない（M-10）。
  impl.debug.console.emplace();
  impl.debug_on = true;
  impl.debug.mode = mosa::DebugMode::Leap;
  const auto dbg1 = machine->query("inst_p(K, V).");
  const std::string dbg1_s = mosa::format_answer(*machine, dbg1);
  const auto dbg2 = machine->next();
  const std::string dbg2_s = mosa::format_answer(*machine, dbg2);
  impl.debug_on = false;
  impl.debug.console.reset();
  check(dbg1.kind == mosa::StopKind::Success && dbg1.more && dbg1_s == "K = a, V = ok" &&
            dbg2.kind == mosa::StopKind::Success && !dbg2.more && dbg2_s == "K = b, V = ok" &&
            g_inst_leaf_resumes == 4,
        "debugger active bypasses native to IR while returning same two solutions");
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

// テスト 4: slot >= 1023 の複数翻訳単位がリンカ ICF で同一の NativeProc 番地を共有しても、Ctrl::Native 末尾の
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

// テスト 5 (PB-I02): 開いた Pick::Native 選択点が生存中の同一 UnitTag* へ別単位を再登録しても、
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

constexpr std::string_view kOvScanSrc =
    "ov_scan(u1_first).\nov_scan(u1_second).\nov_trigger(_).\nov_driver(driver_ok) :- ov_trigger(0).\n";
constinit rt::UnitTag kOvScanU1Tag{}, kOvScanU2Tag{};
constexpr std::array<std::string_view, 3> kOvScanU1Atoms{"u1_first", "u2_only", "driver_ok"};
constexpr std::array<rt::NativeCallee, 1> kOvScanU1Calls{rt::NativeCallee{"user", "ov_trigger", 1}};
Machine* g_ov_scan_machine = nullptr;

void ov_scan_u1(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  static constexpr std::array<std::uint32_t, 1> kAlt{rt::state_of(2, 0)};
  if (state == rt::kCall) {
    frame = rt::push_alternative(m, r, frame, &ov_scan_u1, kAlt);
    if (!rt::unify(m, rt::arg(r, frame, 0), rt::atom_cell(r.atoms[0]))) return rt::fail(m);
    return rt::proceed(m, rt::frame_cont(r, frame));
  }
  if (state == rt::state_of(2, 0)) {
    return rt::interpret_clause(m, r, 0, frame, 2);
  }
  rt::fail(m);
}

void ov_scan_u2(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  if (!rt::unify(m, rt::arg(r, frame, 0), rt::atom_cell(r.atoms[1]))) return rt::fail(m);
  rt::proceed(m, rt::frame_cont(r, frame));
}

void ov_driver_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    // ov_trigger の実引数に一時セルを渡すことで、MOSA_GC_STRESS=1 でも ov_trigger 突入前の安全点では生存させ、
    // ov_trigger 突入後（native_reg_active 解除後）の :- garbage_collect. で確実に回収させて再開枠 next を前へ詰める。
    const Cell scratch = rt::put_list(rt::alloc(m, 2), rt::small_int(1), rt::small_int(2));
    const auto next = rt::resume_frame(m, r, &ov_driver_proc, rt::state_of(1, 1), r.cut, rt::frame_cont(r, frame),
                                       std::array<Cell, 1>{rt::arg(r, frame, 0)});
    return rt::call_goal(m, r, 0, std::array<Cell, 1>{scratch}, next, r.cut);
  }
  if (state == rt::state_of(1, 1)) {
    if (!rt::unify(m, rt::var(r, frame, 0), rt::atom_cell(r.atoms[2]))) return rt::fail(m);
    return rt::proceed(m, rt::heap_cont(r, frame));
  }
  rt::fail(m);
}

void ov_trigger_proc(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != rt::kCall) return rt::fail(m);
  // runtime.hpp の手書きテスト専用再入契約に従い、再入前に継続を退避して RootScope で保護し、以後は r と frame を読まない。
  check(frame == rt::kRegFrame, "ov_trigger entered via unrooted register frame");
  const std::uint64_t cont_before = rt::frame_cont(r, frame);
  std::uint64_t cont = cont_before;
  const mosa::RootScope roots(m, [&cont](mosa::GcVisitor& visitor) { visitor.frame(cont); });
  const std::uint64_t gc_before = m.gc_stats.count;
  const std::vector<rt::NativeEntry> u2_entries{entry_of(kOvScanSrc, "ov_scan", 1, &ov_scan_u2)};
  // 空ソース単位 U2 で既にアタッチ済みの ov_scan/1 を上書き attach し、続けて再定義（+ GC とヒープ上書き確保）で
  // detach_native + retire_clauses と継続枠の再配置を走らせる。
  check(rt::install_unit(*g_ov_scan_machine,
                         rt::NativeUnit{"ov_u2", "", &kOvScanU2Tag, u2_entries, kOvScanU1Atoms, {}}),
        "install empty-source overlay unit U2");
  check(g_ov_scan_machine->load_program("ov_scan(replaced).\n:- garbage_collect, X = [a,b,c,d,e,f,g,h], nonvar(X).\n").ok,
        "redefine ov_scan/1 under parked choice point");
  check(m.gc_stats.count > gc_before && cont != mosa::kNoFrame && cont < cont_before,
        "directive GC ran and relocated rooted continuation frame");
  rt::proceed(m, cont);
}

// テスト 6 (AB2-m02・AB5-I01): 開いた Pick::Native 選択点（第 2 節が interpret_clause）がある状態で空ソース単位 U2 を上書き
// attach し、さらに指示内再定義（+ GC）で retire_clauses と継続枠の再配置が走っても、RootScope 保護された継続から復帰して
// 旧選択点の第 2 解を返せることを検証。
void check_empty_source_overlay_preserves_open_scans() {
  const std::vector<rt::NativeEntry> u1_entries{entry_of(kOvScanSrc, "ov_scan", 1, &ov_scan_u1),
                                                entry_of(kOvScanSrc, "ov_trigger", 1, &ov_trigger_proc),
                                                entry_of(kOvScanSrc, "ov_driver", 1, &ov_driver_proc)};
  auto machine = Machine::create();
  g_ov_scan_machine = machine.get();
  check(rt::install_unit(*machine,
                         rt::NativeUnit{"ov_u1", kOvScanSrc, &kOvScanU1Tag, u1_entries, kOvScanU1Atoms, kOvScanU1Calls}),
        "install initial U1 for empty-source overlay scan test");
  const auto first = machine->query("ov_scan(X).");
  check(first.kind == mosa::StopKind::Success && first.more && mosa::format_answer(*machine, first) == "X = u1_first",
        "ov_scan first solution leaves open U1 choice point");
  check(machine->load_program(":- ov_driver(R), R == driver_ok.\n").ok,
        "run directive triggering empty-source overlay + redefine + GC relocation");
  const auto second = machine->next();
  check(second.kind == mosa::StopKind::Success && !second.more &&
            mosa::format_answer(*machine, second) == "X = u1_second",
        "open U1 choice point preserves fallback clause across empty-source overlay and retire_clauses");
  const auto fresh = machine->query("ov_scan(Y).");
  check(fresh.kind == mosa::StopKind::Success && !fresh.more && mosa::format_answer(*machine, fresh) == "Y = replaced",
        "subsequent query observes replaced clause");
  g_ov_scan_machine = nullptr;
}

constinit rt::UnitTag kNullProcBaseTag{}, kNullProcAttachedTag{}, kNullProcDetachedTag{};

// テスト 7 (AB3-m01): proc == nullptr の手書き NativeEntry を渡しても attach_unit が無視し、
// 既存アタッチ済み述語の native/native_unit およびデタッチ済み述語の native_ids を破壊しないことを検証。
void check_null_proc_entry_ignored() {
  const std::vector<rt::NativeEntry> base_entries{entry_of(kOvScanSrc, "ov_scan", 1, &ov_scan_u1)};
  const std::vector<rt::NativeEntry> null_entries{entry_of(kOvScanSrc, "ov_scan", 1, nullptr)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine,
                         rt::NativeUnit{"null_base", kOvScanSrc, &kNullProcBaseTag, base_entries, kOvScanU1Atoms, {}}),
        "install base unit for null proc test");
  auto& impl = mosa::engine_impl(*machine);
  const auto key = mosa::PredKey{impl.user_module, impl.atoms.intern("ov_scan"), 1};
  mosa::Predicate* pred = mosa::find_pred(impl, key);
  check(pred != nullptr && pred->native == &ov_scan_u1 && pred->native_unit != nullptr, "base unit attached");
  const auto* original_unit = pred->native_unit;

  // アタッチ中に proc == nullptr 単位を重ねても既存アタッチが壊れないこと。
  check(rt::install_unit(*machine,
                         rt::NativeUnit{"null_while_attached", "", &kNullProcAttachedTag, null_entries, {}, {}}),
        "install null-proc unit while attached");
  check(pred->native == &ov_scan_u1 && pred->native_unit == original_unit,
        "null-proc unit does not overwrite attached native/native_unit");

  // 選択点を開いてデタッチした状態で proc == nullptr 単位を重ねても native_ids と第 2 解が保たれること。
  const auto first = machine->query("ov_scan(X).");
  check(first.kind == mosa::StopKind::Success && first.more && mosa::format_answer(*machine, first) == "X = u1_first",
        "null-proc test first solution leaves choice point");
  mosa::detach_native(impl, *pred);
  check(pred->native == nullptr && pred->native_unit == nullptr && pred->native_ids.size() == 2,
        "detached predicate retains native_ids");
  check(rt::install_unit(*machine,
                         rt::NativeUnit{"null_while_detached", "", &kNullProcDetachedTag, null_entries, {}, {}}),
        "install null-proc unit while detached");
  check(pred->native == nullptr && pred->native_unit == nullptr && pred->native_ids.size() == 2,
        "null-proc unit keeps detached native_unit null and preserves native_ids");
  const auto second = machine->next();
  check(second.kind == mosa::StopKind::Success && !second.more &&
            mosa::format_answer(*machine, second) == "X = u1_second",
        "open detached choice point still yields second solution after null-proc install");
}

}  // namespace

int main() {
  check_icf_same_proc_detach_isolation();
  check_failed_bundled_load_detaches_erased_preds();
  check_failed_install_unit_and_resume_frame_cut();
  check_overflow_unit_icf_and_gc_compaction();
  check_reinstall_same_unit_tag_preserves_live_state();
  check_empty_source_overlay_preserves_open_scans();
  check_null_proc_entry_ignored();
  return mosa_test::failures() == 0 ? 0 : 1;
}
