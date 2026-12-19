// ADR 0032（選択点の EntryAux 分離と mosac の非第 1 引数ディスパッチ）の単体テスト。
// sizeof(Entry) 上限・ムーブ専用性・EntryAux の heap_limit 計上、key_arg = 1, 2 での [] 選択点ゼロ即失敗と
// 未束縛・鍵混在時の原文順保全、および setup_call_cleanup/catch/*->/findall/with_output_to/デバッガの回帰を検証する。

#include "harness.hpp"

#include "codegen/codegen.hpp"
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
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace mosa_gen::mlists { mosa::rt::NativeUnit unit(std::string_view source); }
namespace mosa_gen::mcslim { mosa::rt::NativeUnit unit(std::string_view source); }

namespace {

using mosa::Cell, mosa::Machine, mosa::Tag, mosa_test::check;
namespace rt = mosa::rt;

static_assert(sizeof(mosa::Entry) <= 160);
static_assert(!std::is_copy_constructible_v<mosa::Entry>);
static_assert(!std::is_copy_assignable_v<mosa::Entry>);
static_assert(std::is_nothrow_move_constructible_v<mosa::Entry>);
static_assert(std::is_nothrow_move_assignable_v<mosa::Entry>);
constexpr std::size_t kEntryAuxWords = (sizeof(mosa::EntryAux) + sizeof(std::uint64_t) - 1) / sizeof(std::uint64_t);

bool has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

// 生成 C++ から特定の `void <proc>_call(...)` 本体だけを切り出し、節本体等の rt::arg と混同しないように照合する。
std::string_view call_body(std::string_view source, std::string_view proc) {
  const std::string header = "void " + std::string{proc} + "_call(";
  const std::size_t start = source.find(header);
  if (start == std::string_view::npos) return {};
  const std::size_t end = source.find("\n}\n", start);
  return end == std::string_view::npos ? source.substr(start) : source.substr(start, end - start + 3);
}

std::string read_text(const std::filesystem::path& path) {
  std::ifstream in{path, std::ios::binary};
  return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

std::vector<std::string> collect_answers(Machine& machine, std::string_view query) {
  std::vector<std::string> out;
  for (mosa::Stop stop = machine.query(query); stop.kind == mosa::StopKind::Success; stop = machine.next())
    out.push_back(mosa::format_answer(machine, stop));
  return out;
}

// 解ごとに答えと「まだ解があるか（Stop::more）」を並べる。生成コードとインタプリタで選択点の残り方まで比べる（ADR 0032 改訂）。
std::vector<std::string> collect_answers_more(Machine& machine, std::string_view query) {
  std::vector<std::string> out;
  for (mosa::Stop stop = machine.query(query); stop.kind == mosa::StopKind::Success; stop = machine.next())
    out.push_back(mosa::format_answer(machine, stop) + (stop.more ? " ;" : " ."));
  return out;
}

rt::NativeEntry entry_of(std::string_view source, std::string_view name, std::uint16_t arity, rt::NativeProc proc,
                         std::string_view mod = "user") {
  auto machine = Machine::create();
  check(machine->load_program(source).ok, "fingerprint load");
  auto& impl = mosa::engine_impl(*machine);
  const auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.atoms.intern(mod), impl.atoms.intern(name), arity});
  check(pred != nullptr, "fingerprint pred");
  return rt::NativeEntry{mod, name, arity, mosa::clause_fingerprint(impl.atoms, *pred), proc};
}

void first_of(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, rt::NativeProc proc, rt::NativeProc run,
              std::span<const std::uint32_t> states, std::span<const std::uint32_t> other = {}) {
  if (states.empty() && other.empty()) return rt::fail(m);
  const bool from_states = other.empty() || (!states.empty() && states.front() <= other.front());
  const std::uint32_t first = from_states ? states.front() : other.front();
  const auto next_states = from_states ? states.subspan(1) : states;
  const auto next_other = from_states ? other : other.subspan(1);
  if (!next_states.empty() || !next_other.empty()) frame = rt::push_alternative(m, r, frame, proc, next_states, next_other);
  run(m, r, frame, first);
}

void noop_proc(Machine::Impl& m, rt::Regs&, std::uint64_t, std::uint32_t) { rt::fail(m); }

constinit rt::UnitTag kAuxTag{};

// テスト 1a: Entry サイズ・aux == nullptr 維持・EntryAux 生成/破棄時の Heap::state 計上と drop_run 後の再計上を検証。
void check_entry_layout_and_aux_accounting() {
  check(sizeof(mosa::Entry) <= 160, "sizeof(Entry) <= 160");
  constexpr std::string_view src = "p(1).\np(2).\n";
  const std::vector<rt::NativeEntry> entries{entry_of(src, "p", 1, &noop_proc)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"aux_t", src, &kAuxTag, entries, {}, {}}), "install aux_t");
  auto& impl = mosa::engine_impl(*machine);
  const rt::Regs regs = rt::regs(impl, kAuxTag);
  static constexpr std::array<std::uint32_t, 1> kRest{rt::state_of(2, 0)};

  const auto frame = mosa::write_goal_frame(impl, impl.atoms.intern("p"), impl.user_module, 0, mosa::kNoFrame,
                                            std::array<Cell, 1>{rt::small_int(1)});
  (void)rt::push_alternative(impl, regs, frame, &noop_proc, kRest);
  check(impl.stack.size() == 1 && impl.stack.back().aux == nullptr, "Pick::Native keeps aux == nullptr");
  const std::size_t state_with_one = impl.heap.state();
  impl.stack.pop_back();
  // ADR 0010 改訂 5・ADR 0032: 再計上点（GC・drop_run 等）の間はピーク要素数を保持し、GC で現在の長さへ数え直す。
  check(impl.heap.state() == state_with_one && impl.counted_vectors.stack == 1,
        "pop between recount points retains peak stack charge");
  (void)rt::push_alternative(impl, regs, frame, &noop_proc, kRest);
  check(impl.heap.state() == state_with_one, "push within peak depth skips recount and adds zero state words");

  mosa::EntryAux& aux = impl.stack.back().ensure_aux(impl.heap);
  check(impl.stack.back().aux != nullptr && impl.heap.state() == state_with_one + kEntryAuxWords,
        "ensure_aux charges kEntryAuxWords to Heap::state");
  check(&impl.stack.back().ensure_aux(impl.heap) == &aux &&
            impl.heap.state() == state_with_one + kEntryAuxWords,
        "second ensure_aux is idempotent");
  impl.stack.pop_back();
  check(impl.heap.state() == state_with_one, "destroying EntryAux subtracts kEntryAuxWords from Heap::state");
  mosa::collect_garbage(impl);
  check(impl.counted_vectors.stack == 0 && impl.heap.state() == 0, "GC recounts empty choice stack back to 0");

  const auto frame1 = mosa::write_goal_frame(impl, impl.atoms.intern("p"), impl.user_module, 0, mosa::kNoFrame,
                                             std::array<Cell, 1>{rt::small_int(1)});
  (void)rt::push_alternative(impl, regs, frame1, &noop_proc, kRest);
  mosa::drop_run(impl);
  check(impl.counted_vectors.stack == 0, "drop_run resets counted_vectors.stack");
  const auto frame2 = mosa::write_goal_frame(impl, impl.atoms.intern("p"), impl.user_module, 0, mosa::kNoFrame,
                                             std::array<Cell, 1>{rt::small_int(1)});
  (void)rt::push_alternative(impl, regs, frame2, &noop_proc, kRest);
  check(impl.counted_vectors.stack == 1, "push after drop_run re-charges reused stack capacity");
  mosa::drop_run(impl);
}

// テスト 1c: 鍵あり節走査（Clauses / ClauseScan / Retract）が aux == nullptr を保つことと、GC 時の死んだ scan_log 刈り込みを検証。
void check_keyed_scans_and_gc_scan_log() {
  auto machine = Machine::create();
  check(machine->load_program(":- dynamic(dkp/2).\n"
                              "kp(f(1), a).\nkp(f(1), b).\nkp(_, c).\n"
                              "dkp(f(1), a).\ndkp(f(1), b).\ndkp(_, c).\n")
            .ok,
        "load keyed scan program");
  auto& impl = mosa::engine_impl(*machine);

  check(machine->query("kp(f(1), X).").kind == mosa::StopKind::Success, "open keyed Pick::Clauses");
  check(!impl.stack.empty() && impl.stack.back().pick == mosa::Pick::Clauses && impl.stack.back().aux == nullptr &&
            mosa::entry_key(impl.stack.back()).kind == mosa::KeyKind::Fun,
        "keyed Pick::Clauses stores IndexKey inline with aux == nullptr");
  mosa::drop_run(impl);

  check(machine->query("clause(dkp(f(1), X), B).").kind == mosa::StopKind::Success, "open keyed Pick::ClauseScan");
  check(!impl.stack.empty() && impl.stack.back().pick == mosa::Pick::ClauseScan && impl.stack.back().aux == nullptr,
        "keyed Pick::ClauseScan keeps aux == nullptr");
  mosa::drop_run(impl);

  check(machine->query("retract(dkp(f(1), X)).").kind == mosa::StopKind::Success, "open keyed Pick::Retract");
  check(!impl.stack.empty() && impl.stack.back().pick == mosa::Pick::Retract && impl.stack.back().aux == nullptr,
        "keyed Pick::Retract keeps aux == nullptr");
  mosa::drop_run(impl);

  const auto frame = mosa::write_goal_frame(impl, impl.atoms.intern("kp"), impl.user_module, 0, mosa::kNoFrame,
                                            std::array<Cell, 2>{rt::small_int(1), rt::small_int(2)});
  for (int i = 0; i < 300; ++i) {
    mosa::Entry scan;
    scan.pick = mosa::Pick::Clauses;
    scan.redo_goal = frame;
    mosa::push_frame(impl, std::move(scan));
  }
  check(impl.scan_log.size() == 300 && impl.scan_log.capacity() >= 300, "scan_log populated to 300");
  mosa::trim_stack(impl, 0);
  check(impl.stack.empty() && !impl.scan_log.empty(), "trim_stack defers scan_log pruning");
  {
    const mosa::ScanLogWalk walking(impl);
    impl.heap.recount_state();
    check(impl.scan_log.size() == 300, "recount_state leaves scan_log intact while ScanLogWalk is active");
  }
  impl.heap.recount_state();
  check(impl.scan_log.empty(), "recount_state prunes dead scan_log entries outside ScanLogWalk");
  mosa::collect_garbage(impl);
  check(impl.scan_log.empty() && impl.counted_vectors.scan_log == 0 && impl.heap.state() == 0 &&
            impl.scan_log.capacity() <= 64,
        "GC give_back_vectors prunes dead scan_log entries, shrinks capacity, and recounts state to 0");
}

// テスト 1d: インタプリタ経路で選択点ピーク解消後に PairMemo が古い Heap::state() で誤停止しないこと（ADR32-01）。
void check_stale_peak_recount_interp() {
  constexpr std::size_t kTwoMiBWords = std::size_t{1} << 18;
  constexpr std::string_view src =
      "dive(0) :- fail.\n"
      "dive(N) :- N > 0, atom_concat(X, _, ab), dive_step(X, N).\n"
      "dive_step(a, N) :- N1 is N - 1, dive(N1).\n"
      "after_dive(D) :- dive(D).\n"
      "after_dive(_) :- atom_concat(X, _, ab), finish_dive(X).\n"
      "finish_dive(a).\n"
      "cyc(0, Root, End) :- !, End = Root.\n"
      "cyc(N, Root, [a|Rest]) :- N1 is N - 1, cyc(N1, Root, Rest).\n"
      "entry_setup(A, B) :- cyc(225, A, A), cyc(226, B, B).\n"
      "entry_unify :- cyc(225, A, A), cyc(226, B, B), after_dive(1200), A = B.\n";
  auto machine = Machine::create(kTwoMiBWords);
  check(machine->load_program(src).ok, "load ADR32-01 interp repro program");
  auto& impl = mosa::engine_impl(*machine);

  // 巡回項構築のゴミを GC で払って通常・GCストレスの heap.size() を揃え、1200 段 dive 後の古いピーク残存と
  // PairMemo での再計上を厳密に検証する。
  check(machine->query("entry_setup(A, B).").kind == mosa::StopKind::Success, "build cyclic A and B");
  mosa::collect_garbage(impl);
  impl.ip = mosa::write_goal_frame(impl, impl.atoms.intern("after_dive"), impl.user_module, 0, mosa::kNoFrame,
                                   std::array<Cell, 1>{rt::small_int(1200)});
  check(mosa::run_loop(impl).kind == mosa::StopKind::Success, "unwind 1200-deep dive without push_extra");
  if (impl.gc_stress == 0) {
    check(impl.stack.size() <= 2 && impl.counted_vectors.stack >= 1200,
          "stale interpreter choice peak retained before cyclic =/2");
  }
  check(mosa::do_unify(impl, impl.bindings[0].variable, impl.bindings[1].variable) &&
            impl.counted_vectors.stack == impl.stack.size(),
        "cyclic =/2 recounts stale interpreter choice peak in PairMemo");
  mosa::drop_run(impl);
  check(machine->query("entry_unify.").kind == mosa::StopKind::Success,
        "cyclic =/2 succeeds end-to-end after 1200-deep choice peak unwinds");
}

// テスト 1e: push_extra を通らない Pick::Native ピーク保持後に PairNumbers（@=<）と PairMemo（rt::unify）が再計上すること（ADR32-01）。
void check_stale_peak_recount_native() {
  constexpr std::size_t kOneMiBWords = std::size_t{1} << 17;
  constexpr std::string_view src =
      "only_leq(A, B) :- A @=< B.\n"
      "cyc(0, Root, End) :- !, End = Root.\n"
      "cyc(N, Root, [a|Rest]) :- N1 is N - 1, cyc(N1, Root, Rest).\n";
  auto machine = Machine::create(kOneMiBWords);
  check(machine->load_program(src).ok, "load ADR32-01 native repro program");
  const std::vector<rt::NativeEntry> entries{entry_of("np(1).\nnp(2).\n", "np", 1, &noop_proc)};
  check(rt::install_unit(*machine, rt::NativeUnit{"peak_n", "np(1).\nnp(2).\n", &kAuxTag, entries, {}, {}}),
        "install peak_n");
  auto& impl = mosa::engine_impl(*machine);
  check(machine->query("cyc(85, A, A), cyc(86, B, B).").kind == mosa::StopKind::Success, "build cyclic A and B");
  mosa::collect_garbage(impl);
  const rt::Regs regs = rt::regs(impl, kAuxTag);
  static constexpr std::array<std::uint32_t, 1> kRest{rt::state_of(2, 0)};
  const auto np_frame1 = mosa::write_goal_frame(impl, impl.atoms.intern("np"), impl.user_module, 0, mosa::kNoFrame,
                                                std::array<Cell, 1>{rt::small_int(1)});

  for (int i = 0; i < 5000; ++i) (void)rt::push_alternative(impl, regs, np_frame1, &noop_proc, kRest);
  impl.stack.clear();
  check(impl.counted_vectors.stack >= 5000, "native peak retained before PairNumbers (@=<)");
  impl.ip = mosa::write_goal_frame(impl, impl.atoms.intern("only_leq"), impl.user_module, 0, mosa::kNoFrame,
                                   std::array<Cell, 2>{impl.bindings[0].variable, impl.bindings[1].variable});
  check(mosa::run_loop(impl).kind == mosa::StopKind::Success && impl.counted_vectors.stack == 0,
        "PairNumbers (@=<) succeeds and recounts stale native peak");

  // run_loop 中の GC でヒープが詰まるため、GC 根の impl.bindings から読み直し、新しい枠を確保する。
  const auto np_frame2 = mosa::write_goal_frame(impl, impl.atoms.intern("np"), impl.user_module, 0, mosa::kNoFrame,
                                                std::array<Cell, 1>{rt::small_int(1)});
  for (int i = 0; i < 5000; ++i) (void)rt::push_alternative(impl, regs, np_frame2, &noop_proc, kRest);
  impl.stack.clear();
  check(impl.counted_vectors.stack >= 5000, "native peak retained before rt::unify");
  check(rt::unify(impl, impl.bindings[0].variable, impl.bindings[1].variable) && impl.counted_vectors.stack == 0,
        "rt::unify recounts stale native choice peak in PairMemo without throwing heap_limit");
  mosa::drop_run(impl);
}

// テスト 1b: 生きた項で残り語数を kEntryAuxWords 未満にしたとき、aux == nullptr なら gc_safe_point を通過し、
// ensure_aux で EntryAux 語が加算されると gc_safe_point が ResourceLimit("heap_limit") を送出し drop_run で戻ること。
void check_entry_aux_heap_limit() {
  constexpr std::size_t kSmallLimit = std::size_t{1} << 17;
  auto machine = Machine::create(kSmallLimit);
  check(machine->load_program("aux_runaway :- catch((aux_runaway ; true), e, true).\n").ok, "load aux_runaway");
  auto& impl = mosa::engine_impl(*machine);
  mosa::Entry entry;
  entry.pick = mosa::Pick::Clauses;
  mosa::push_frame(impl, std::move(entry));

  // 先に GC で読み込み時の不要語を詰めてから、impl.ball から辿れる生きたリストで上限直前まで埋める。
  mosa::collect_garbage(impl);
  Cell chain = impl.heap.atom(impl.atoms.intern("[]"));
  while (impl.heap.size() + impl.heap.state() + 2 <= impl.heap.limit()) {
    chain = impl.heap.list(rt::small_int(1), chain);
  }
  impl.ball = chain;
  impl.exception = true;
  mosa::gc_safe_point(impl);
  (void)impl.stack.back().ensure_aux(impl.heap);
  bool hit_limit = false;
  try {
    mosa::gc_safe_point(impl);
  } catch (const mosa::ResourceLimit& err) {
    hit_limit = (std::string_view{err.what()} == "heap_limit");
  }
  check(hit_limit, "EntryAux state words push gc_safe_point over heap_limit");
  mosa::drop_run(impl);
  check(impl.heap.state() == 0, "drop_run releases EntryAux and vector state words");

  bool runaway_limited = false;
  try {
    (void)machine->query("aux_runaway.");
  } catch (const mosa::ResourceLimit& err) {
    runaway_limited = (std::string_view{err.what()} == "heap_limit");
  }
  check(runaway_limited && machine->heap().state() < (kSmallLimit / 8),
        "runaway EntryAux choice stack hits heap_limit and releases state words");
}

// テスト 2a: emit_module と select_dispatch_arg / always_pushes_choice が非第 1 引数・meta_predicate・8 キー表で整合すること。
void check_dispatch_codegen_non_first_arg() {
  constexpr std::string_view src =
      "mem(X, [X|_]).\nmem(X, [_|T]) :- mem(X, T).\n"
      "right_of(A, B, [B, A|_]).\nright_of(A, B, [_|Hs]) :- right_of(A, B, Hs).\n"
      "next_to(A, B, [A, B|_]).\nnext_to(A, B, [B, A|_]).\nnext_to(A, B, [_|Hs]) :- next_to(A, B, Hs).\n"
      ":- meta_predicate wrap0(0, +).\nwrap0(true, a).\nwrap0(fail, b).\n"
      ":- meta_predicate wrap_all(0, :).\nwrap_all(true, a).\nwrap_all(fail, b).\n"
      "tbl(_, _, k0, 1).\ntbl(_, _, k1, 3).\ntbl(_, _, k2, 4).\ntbl(_, _, k3, 5).\n"
      "tbl(_, _, k4, 6).\ntbl(_, _, k5, 7).\ntbl(_, _, k6, 8).\ntbl(_, _, k7, 9).\n";
  auto machine = Machine::create();
  check(machine->load_program(src).ok, "load non-first dispatch codegen program");
  auto& impl = mosa::engine_impl(*machine);
  const auto find = [&](std::string_view name, std::uint16_t arity) -> const mosa::Predicate* {
    return mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern(name), arity});
  };
  const auto* mem = find("mem", 2);
  const auto* ro = find("right_of", 3);
  const auto* nt = find("next_to", 3);
  const auto* w0 = find("wrap0", 2);
  const auto* wa = find("wrap_all", 2);
  const auto* tb = find("tbl", 4);
  check(mem && mosa::select_dispatch_arg(*mem) == 1 && !mosa::always_pushes_choice(*mem), "mem/2 key_arg == 1");
  check(ro && mosa::select_dispatch_arg(*ro) == 2 && !mosa::always_pushes_choice(*ro), "right_of/3 key_arg == 2");
  check(nt && mosa::select_dispatch_arg(*nt) == 2 && !mosa::always_pushes_choice(*nt), "next_to/3 key_arg == 2");
  check(w0 && mosa::select_dispatch_arg(*w0) == 1 && !mosa::always_pushes_choice(*w0),
        "meta_predicate on arg 0 skips arg 0 and selects arg 1");
  check(wa && !mosa::select_dispatch_arg(*wa).has_value() && mosa::always_pushes_choice(*wa),
        "all meta-wrapped args yield nullopt key_arg and always_pushes_choice");
  check(tb && mosa::select_dispatch_arg(*tb) == 2 && !mosa::always_pushes_choice(*tb), "tbl/4 key_arg == 2");

  const auto emitted = mosa::codegen::emit_module(*machine, impl.user_module, "t");
  check(has(emitted.source, "void pmem_2_step(") &&
            has(call_body(emitted.source, "pmem_2"), "const Cell key_cell = rt::deref(rt::arg(r, frame, 1));"),
        "pmem_2_call dispatches on arg 1 and enables self-tail loop");
  check(has(emitted.source, "void pright_5fof_3_step(") &&
            has(call_body(emitted.source, "pright_5fof_3"), "const Cell key_cell = rt::deref(rt::arg(r, frame, 2));"),
        "pright_5fof_3_call dispatches on arg 2 and enables self-tail loop");
  check(has(emitted.source, "void pnext_5fto_3_step(") &&
            has(call_body(emitted.source, "pnext_5fto_3"), "const Cell key_cell = rt::deref(rt::arg(r, frame, 2));"),
        "pnext_5fto_3_call dispatches on arg 2 and enables self-tail loop");
  check(has(call_body(emitted.source, "pwrap0_2"), "const Cell key_cell = rt::deref(rt::arg(r, frame, 1));"),
        "pwrap0_2_call skips meta-wrapped arg 0 and dispatches on arg 1");
  check(has(call_body(emitted.source, "ptbl_4"), "const Cell key_cell = rt::deref(rt::arg(r, frame, 2));") &&
            has(call_body(emitted.source, "ptbl_4"), "rt::lookup_dispatch(m, r, 0, key_cell).empty()) return rt::fail(m);") &&
            has(call_body(emitted.source, "ptbl_4"), "kAll);") && !has(call_body(emitted.source, "ptbl_4"), "kOther"),
        "ptbl_4_call only fails fast on a missing key and otherwise takes all clauses");
  check(!has(call_body(emitted.source, "pmem_2"), "kKey0"), "key_arg >= 1 emits no per-key arrays");
}

// テスト 2a-2: arg >= 1 に鍵なし節があれば後続の全節鍵あり引数へ進み、全引数に鍵なし節があれば nullopt になること、
// および < 8 キーの Big 直列ガード（guard_dispatch_body）が key_big_key（rt::big_key_of）を発出することを検証。
void check_dispatch_codegen_skip_and_guard() {
  constexpr std::string_view src =
      "mixk(_, a, 1).\nmixk(_, _, 2).\nmixk(_, b, 3).\n"
      "openk(_, a, _).\nopenk(_, _, 2).\n"
      "gbig(_, 100000000000000000000, R) :- R = pos.\n"
      "gbig(_, -100000000000000000000, R) :- R = neg.\n";
  auto machine = Machine::create();
  check(machine->load_program(src).ok, "load skip and big-guard codegen program");
  auto& impl = mosa::engine_impl(*machine);
  const auto find = [&](std::string_view name, std::uint16_t arity) -> const mosa::Predicate* {
    return mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern(name), arity});
  };
  const auto* mk = find("mixk", 3);
  const auto* ok = find("openk", 3);
  const auto* gb = find("gbig", 3);
  check(mk && mosa::select_dispatch_arg(*mk) == 2 && !mosa::always_pushes_choice(*mk),
        "keyless clause on arg 1 skips to keyless-free arg 2");
  check(ok && !mosa::select_dispatch_arg(*ok).has_value() && mosa::always_pushes_choice(*ok),
        "keyless clauses on every arg yield nullopt key_arg and always_pushes_choice");
  check(gb && mosa::select_dispatch_arg(*gb) == 1 && !mosa::always_pushes_choice(*gb), "gbig/3 key_arg == 1");
  const auto emitted = mosa::codegen::emit_module(*machine, impl.user_module, "t2");
  check(has(call_body(emitted.source, "pmixk_3"), "const Cell key_cell = rt::deref(rt::arg(r, frame, 2));") &&
            !has(call_body(emitted.source, "pmixk_3"), "kKey0"),
        "pmixk_3_call guards on arg 2 without narrowing");
  check(!has(call_body(emitted.source, "popenk_3"), "key_cell"),
        "popenk_3_call emits no key test when every arg has a keyless clause");
  check(has(call_body(emitted.source, "pgbig_3"), "rt::big_key_of(key_cell)") &&
            !has(call_body(emitted.source, "pgbig_3"), "kKey0"),
        "pgbig_3_call (< 8 keys) emits key_big_key serial guard without kKey0");
}

constinit rt::UnitTag kCallerTag{};
constexpr std::array<rt::NativeCallee, 8> kRealCalls{
    rt::NativeCallee{"lists", "member", 2},    rt::NativeCallee{"cslim", "mem", 2},
    rt::NativeCallee{"cslim", "right_of", 3},  rt::NativeCallee{"cslim", "next_to", 3},
    rt::NativeCallee{"cslim", "gflt", 3},      rt::NativeCallee{"cslim", "gtbl", 4},
    rt::NativeCallee{"cslim", "gmix", 4},      rt::NativeCallee{"cslim", "skip2", 3},
};

template <typename MakeArgs>
void assert_zero_alloc_fail(mosa::Impl& impl, const rt::Regs& regs, std::uint32_t callee, MakeArgs make_args,
                            std::string_view label) {
  mosa::collect_garbage(impl);
  const std::vector<Cell> args = make_args();
  const std::size_t heap_before = impl.heap.size();
  rt::call_goal(impl, regs, callee, args, mosa::kNoFrame, 0);
  check(impl.native_reg_active && impl.ip == rt::kRegFrame && impl.heap.size() == heap_before,
        std::string{label} + ": staged in kRegFrame without prefers_heap spill");
  const mosa::Stop stop = mosa::run_loop(impl);
  check(stop.kind == mosa::StopKind::Failure && impl.heap.size() == heap_before && impl.stack.empty(),
        std::string{label} + ": fails with 0 heap words and 0 choice points");
  mosa::drop_run(impl);
}

// < 8 キー直列ガード（gmix/4 の全 KeyKind と skip2/3 の後続引数スキップ）でのヒープ確保 0・選択点 0 即失敗を検証。
void check_zero_choice_serial_guard(mosa::Impl& impl, const rt::Regs& regs) {
  const auto fail_gmix = [&](auto make_key, std::string_view label) {
    assert_zero_alloc_fail(
        impl, regs, 6,
        [&] { return std::vector<Cell>{impl.heap.fresh_ref(), impl.heap.fresh_ref(), make_key(), impl.heap.fresh_ref()}; },
        label);
  };
  static constexpr std::array<std::uint64_t, 2> kNegBig{0x6bc75e2d63100000ULL, 5ULL};
  const std::array<Cell, 3> three_ints{rt::small_int(1), rt::small_int(2), rt::small_int(3)};
  fail_gmix([&impl] { return impl.heap.atom(impl.atoms.intern("beta")); }, "cslim:gmix(A, B, beta, R)");
  fail_gmix([] { return rt::small_int(99); }, "cslim:gmix(A, B, 99, R)");
  fail_gmix([&impl] { return impl.heap.integer(-(std::int64_t{1} << 62)); }, "cslim:gmix(A, B, -2^62, R)");
  fail_gmix([&impl] { return rt::put_big(rt::alloc(impl, 3), true, kNegBig); }, "cslim:gmix(A, B, -10^20, R)");
  fail_gmix([&impl] { return impl.heap.floating(std::numeric_limits<double>::quiet_NaN()); }, "cslim:gmix(A, B, NaN, R)");
  fail_gmix([&impl] { return impl.heap.structure(impl.atoms.intern("g"), std::array<Cell, 1>{rt::small_int(1)}); },
            "cslim:gmix(A, B, g(1), R)");
  fail_gmix([&impl, &three_ints] { return impl.heap.structure(impl.atoms.intern("f"), three_ints); },
            "cslim:gmix(A, B, f(1,2,3), R)");
  assert_zero_alloc_fail(
      impl, regs, 7,
      [&] { return std::vector<Cell>{impl.heap.fresh_ref(), impl.heap.atom(impl.atoms.intern("a")),
                                     impl.heap.atom(impl.atoms.intern("nope"))}; },
      "cslim:skip2(X, a, nope)");
}

// テスト 2b: ビルド時に mosac が生成した本物の C++ 関数（lists:member/2、cslim:mem/2・right_of/3・next_to/3・
// gflt/3・gtbl/4・gmix/4・skip2/3）にどの鍵にも合わない値を渡したとき、ヒープ確保 0・レジスタスピル 0・選択点 0 で
// 即失敗することを確認する。誤って鍵に合うと全節を候補にして push_alternative がスピルするので、ヒープが伸びて検出できる。
void check_zero_choice_immediate_fail_on_nil() {
  const std::string lists_src = read_text(std::filesystem::path{MOSA_SOURCE_DIR} / "lib" / "lists.pl");
  const std::string cslim_src = read_text(std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "cpp" / "data" / "cslim.pl");
  auto machine = Machine::create();
  check(rt::install_unit(*machine, mosa_gen::mlists::unit(lists_src)), "install generated mosa_pl_lists");
  check(rt::install_unit(*machine, mosa_gen::mcslim::unit(cslim_src)), "install generated cslim unit");
  check(rt::install_unit(*machine, rt::NativeUnit{"caller_t", "caller_ok.\n", &kCallerTag, {}, {}, kRealCalls}),
        "install caller_t");
  auto& impl = mosa::engine_impl(*machine);
  const std::uint32_t cslim_mod = impl.atoms.intern("cslim");
  const auto find_cslim = [&](std::string_view name, std::uint16_t arity) -> const mosa::Predicate* {
    return mosa::find_pred(impl, mosa::PredKey{cslim_mod, impl.atoms.intern(name), arity});
  };
  const auto* mix1 = find_cslim("mix1", 3);
  const auto* tbl2 = find_cslim("tbl2", 4);
  const auto* gflt = find_cslim("gflt", 3);
  const auto* gtbl = find_cslim("gtbl", 4);
  const auto* gmix = find_cslim("gmix", 4);
  const auto* skip2 = find_cslim("skip2", 3);
  check(mix1 != nullptr && mix1->native != nullptr && mix1->native_prefers_heap,
        "cslim:mix1/3 with keyless clauses on all args sets native_prefers_heap");
  check(tbl2 != nullptr && tbl2->native != nullptr && tbl2->native_prefers_heap,
        "cslim:tbl2/4 with keyless clauses on all args sets native_prefers_heap");
  check(gflt && gflt->native && !gflt->native_prefers_heap && gtbl && gtbl->native && !gtbl->native_prefers_heap &&
            gmix && gmix->native && !gmix->native_prefers_heap && skip2 && skip2->native && !skip2->native_prefers_heap,
        "cslim:gflt/3, gtbl/4, gmix/4, and skip2/3 keep !native_prefers_heap");

  const rt::Regs regs = rt::regs(impl, kCallerTag);
  const auto fail_at = [&](std::uint32_t callee, std::size_t arity, std::size_t key_pos, auto make_key,
                           std::string_view label) {
    assert_zero_alloc_fail(
        impl, regs, callee,
        [&] {
          std::vector<Cell> args;
          for (std::size_t i = 0; i < arity; ++i) args.push_back(i == key_pos ? make_key() : impl.heap.fresh_ref());
          return args;
        },
        label);
  };
  const auto nil = [&impl] { return impl.heap.atom(impl.atoms.intern("[]")); };
  const auto flt = [&impl](double value) { return [&impl, value] { return impl.heap.floating(value); }; };
  const double qnan = std::numeric_limits<double>::quiet_NaN();
  fail_at(0, 2, 1, nil, "lists:member(X, [])");
  fail_at(1, 2, 1, nil, "cslim:mem(X, [])");
  fail_at(2, 3, 2, nil, "cslim:right_of(A, B, [])");
  fail_at(3, 3, 2, nil, "cslim:next_to(A, B, [])");
  fail_at(4, 3, 1, flt(qnan), "cslim:gflt(A, NaN, R)");
  fail_at(4, 3, 1, flt(2.5), "cslim:gflt(A, 2.5, R)");
  fail_at(5, 4, 2, flt(-qnan), "cslim:gtbl(A, B, -NaN, R)");
  fail_at(5, 4, 2, [] { return rt::small_int(99); }, "cslim:gtbl(A, B, 99, R)");
  fail_at(5, 4, 2, [&impl] { return impl.heap.atom(impl.atoms.intern("beta")); }, "cslim:gtbl(A, B, beta, R)");
  check_zero_choice_serial_guard(impl, regs);
}

// NaN の浮動小数セルを非第 1 引数（鍵なし節を持つ key_arg = 1 の kflt と key_arg = 2 の ktbl_all）へ渡したとき、
// 0.0 / -0.0 / 1.5 に誤一致せず鍵なし節だけが答え、生成コードとインタプリタで一致することを検証。
// 鍵なし節を持たない述語の NaN 即失敗は check_zero_choice_immediate_fail_on_nil が見る。
void check_non_first_nan_dispatch(Machine& native_m, Machine& interp_m) {
  const auto run_nan = [](Machine& m, std::string_view pred, std::size_t arity,
                          double nan_val) -> std::vector<std::string> {
    auto& impl = mosa::engine_impl(m);
    const std::uint32_t mod = impl.atoms.intern("cslim");
    const Cell x = impl.heap.atom(impl.atoms.intern("x"));
    const Cell nan_cell = impl.heap.floating(nan_val);
    const Cell out = impl.heap.fresh_ref();
    const std::vector<Cell> args = (arity == 3) ? std::vector<Cell>{x, nan_cell, out}
                                                : std::vector<Cell>{x, x, nan_cell, out};
    // GC でヒープが詰まっても移動先を追えるよう、出力変数を GC 根の impl.bindings へ載せる。
    impl.bindings = {mosa::Binding{"R", out}};
    impl.ip = mosa::write_goal_frame(impl, impl.atoms.intern(pred), mod, 0, mosa::kNoFrame, args);
    std::vector<std::string> answers;
    for (mosa::Stop stop = mosa::run_loop(impl); stop.kind == mosa::StopKind::Success; stop = mosa::run_loop(impl)) {
      answers.push_back(mosa::format_answer(m, stop));
      if (!mosa::backtrack(impl)) break;
    }
    mosa::drop_run(impl);
    return answers;
  };
  const double qnan = std::numeric_limits<double>::quiet_NaN();
  for (const double nan_val : {qnan, -qnan}) {
    const std::vector<std::string> kExpectedFallback{"R = fallback"};
    const std::vector<std::string> kExpectedAny{"R = any"};
    check(run_nan(native_m, "kflt", 3, nan_val) == kExpectedFallback &&
              run_nan(interp_m, "kflt", 3, nan_val) == kExpectedFallback,
          "kflt/3 NaN on key_arg=1 falls through only to keyless clause");
    check(run_nan(native_m, "ktbl_all", 4, nan_val) == kExpectedAny &&
              run_nan(interp_m, "ktbl_all", 4, nan_val) == kExpectedAny,
          "ktbl_all/4 NaN on key_arg=2 falls through only to keyless clause");
  }
}

// 生成コードとインタプリタで、答えの順と各答えの後に選択点が残るか（Stop::more）を比べる問い合わせ。
constexpr auto kOrderQueries = std::to_array<std::string_view>({
    "right_of(X, Y, [a, b, c]).", "next_to(X, Y, [a, b, c]).", "mix1(x, a, R).", "mix1(x, b, R).",
    "mix1(x, [], R).", "mix1(x, K, R).", "tbl2(x, y, k0, R).", "tbl2(x, y, k5, R).",
    "tbl2(x, y, [], R).", "tbl2(x, y, K, R).", "wrap0(user_ok, a).", "wrap0(user_ok, b).",
    "wrap0(user_ok, []).", "wrap0(user_ok, K).", "kint(x, -7, R).", "kint(x, 42, R).",
    "kint(x, 4611686018427387903, R).", "kint(x, -4611686018427387904, R).", "kint(x, 99, R).", "kint(x, K, R).",
    "kbig(x, 100000000000000000000, R).", "kbig(x, -100000000000000000000, R).",
    "kbig(x, 999999999999999999999, R).", "kbig(x, K, R).", "kflt(x, 0.0, R).", "kflt(x, -0.0, R).",
    "kflt(x, 1.5, R).", "kflt(x, 2.5, R).", "kflt(x, K, R).", "kfun(x, y, f(1), R).",
    "kfun(x, y, f(2), R).", "kfun(x, y, f(a, b), R).", "kfun(x, y, g(9), R).", "kfun(x, y, h(1), R).",
    "kfun(x, y, K, R).", "ktbl_all(x, y, alpha, R).", "ktbl_all(x, y, 42, R).", "ktbl_all(x, y, 4611686018427387903, R).",
    "ktbl_all(x, y, 100000000000000000000, R).", "ktbl_all(x, y, 0.0, R).", "ktbl_all(x, y, -0.0, R).",
    "ktbl_all(x, y, [h], R).", "ktbl_all(x, y, [t], R).", "ktbl_all(x, y, f(1), R).",
    "ktbl_all(x, y, f(1, 2), R).", "ktbl_all(x, y, K, R).", "gflt(x, 0.0, R).", "gflt(x, -0.0, R).",
    "gflt(x, 2.5, R).", "gflt(x, K, R).", "gtbl(x, y, alpha, R).", "gtbl(x, y, [t], R).",
    "gtbl(x, y, beta, R).", "gtbl(x, y, K, R).", "gmix(x, y, alpha, R).", "gmix(x, y, -7, R).",
    "gmix(x, y, 4611686018427387903, R).", "gmix(x, y, 100000000000000000000, R).",
    "gmix(x, y, -100000000000000000000, R).", "gmix(x, y, [h], R).", "gmix(x, y, [t], R).",
    "gmix(x, y, f(1), R).", "gmix(x, y, f(1, 2), R).", "gmix(x, y, K, R).",
    "skip2(x, a, R).", "skip2(x, c, R).", "skip2(x, a, k2).", "skip2(x, a, nope).", "skip2(x, K, R).",
    "kacc(1, [], Y).", "kacc(1, [a, b], Y).", "mem(X, [a, b]).", "mem(b, [a, b]).",
});

// テスト 2c: 本物の mosac 生成単位（cslim.pl）を bundle_library で同梱して native != nullptr を検証し、key_arg = 1, 2 の
// 全 KeyKind（Atom / Int / IntBox / Big / Float 0.0,-0.0,NaN / List / Fun）と 8 キー表で、答えの順と選択点の残り方
// （Stop::more。setup_call_cleanup/3 の後始末の時点を決める）がインタプリタと完全一致することを検証（ADR 0032 改訂）。
void check_non_first_dispatch_order_and_table() {
  const std::string cslim_src = read_text(std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "cpp" / "data" / "cslim.pl");
  rt::bundle_library("cslim", mosa_gen::mcslim::unit(cslim_src));

  auto native_m = Machine::create();
  check(native_m->load_program(":- use_module(library(cslim)).\nuser_ok.\n").ok, "load bundled generated cslim");
  auto interp_m = Machine::create();
  check(interp_m->load_program(cslim_src).ok && interp_m->load_program("user_ok.\n").ok, "load interpreted cslim");

  struct PredSpec {
    std::string_view name;
    std::uint16_t arity;
  };
  constexpr std::array<PredSpec, 16> kPreds{{
      {"mem", 2},  {"right_of", 3}, {"next_to", 3},  {"mix1", 3}, {"tbl2", 4},  {"wrap0", 2}, {"kint", 3}, {"kbig", 3},
      {"kflt", 3}, {"kfun", 4},     {"ktbl_all", 4}, {"gflt", 3}, {"gmix", 4},  {"gtbl", 4},  {"skip2", 3}, {"kacc", 3},
  }};
  auto& native_impl = mosa::engine_impl(*native_m);
  auto& interp_impl = mosa::engine_impl(*interp_m);
  for (const auto& [name, arity] : kPreds) {
    const auto* np = mosa::find_pred(native_impl, mosa::PredKey{native_impl.atoms.intern("cslim"),
                                                                native_impl.atoms.intern(name), arity});
    const auto* ip = mosa::find_pred(interp_impl, mosa::PredKey{interp_impl.atoms.intern("cslim"),
                                                                interp_impl.atoms.intern(name), arity});
    check(np != nullptr && np->native != nullptr, "bundled cslim attached native proc for " + std::string{name});
    check(ip != nullptr && ip->native == nullptr, "interpreted cslim stays unattached for " + std::string{name});
  }
  for (const std::string_view q : kOrderQueries) {
    const std::string mod_q = "cslim:" + std::string{q};
    check(collect_answers_more(*native_m, q) == collect_answers_more(*interp_m, mod_q),
          "generated vs interpreter order and choice points match for " + std::string{q});
  }
  check_non_first_nan_dispatch(*native_m, *interp_m);
}

// テスト 3a: EntryAux を使う setup_call_cleanup/3・catch/3・*->・findall/bagof/setof・with_output_to/2 の回帰検証。
void check_entry_aux_control_and_solutions() {
  constexpr std::string_view src =
      "item(1).\nitem(2).\nitem(3).\n"
      "scc_cut(Log, X) :- setup_call_cleanup(assertz(ev(setup)), (item(X), X == 2, !), assertz(ev(clean(X)))),\n"
      "                   findall(E, retract(ev(E)), Log).\n"
      "scc_err(Log) :- catch(setup_call_cleanup(assertz(ev(s)), (item(X), (X == 2 -> throw(boom) ; fail)),\n"
      "                      assertz(ev(c))), boom, true), findall(E, retract(ev(E)), Log).\n"
      "soft_hit(R) :- (item(X), X > 1 *-> R = hit(X) ; R = miss).\n"
      "soft_miss(R) :- (item(X), X > 9 *-> R = hit(X) ; R = miss).\n"
      "rearm_catch(R) :- catch((item(X), (X == 2 -> throw(b2) ; R = ok(X))), b2, R = caught).\n"
      "all_sols(L, B, S) :- findall(X, item(X), L), bagof(Y, item(Y), B), setof(Z, item(Z), S).\n";
  auto machine = Machine::create();
  check(machine->load_program(":- dynamic(ev/1).\n" + std::string{src}).ok, "load control & solutions test program");
  auto& impl = mosa::engine_impl(*machine);
  impl.gc_stress = 1;
  impl.gc_trigger = 0;

  check(collect_answers(*machine, "scc_cut(Log, X).") ==
            std::vector<std::string>{"Log = [setup,clean(2)], X = 2"},
        "setup_call_cleanup deterministic cut runs cleanup via EntryAux");
  check(collect_answers(*machine, "scc_err(Log).") == std::vector<std::string>{"Log = [s,c]"},
        "setup_call_cleanup exception unwinds and runs cleanup");
  check(collect_answers(*machine, "soft_hit(R).") == std::vector<std::string>{"R = hit(2)", "R = hit(3)"},
        "interpreter *-> commits past else branch across multiple solutions");
  check(collect_answers(*machine, "soft_miss(R).") == std::vector<std::string>{"R = miss"},
        "interpreter *-> runs else branch when condition fails");
  check(collect_answers(*machine, "rearm_catch(R).") ==
            std::vector<std::string>{"R = ok(1)", "R = caught"},
        "catch/3 re-arms via catch_log on backtrack and catches second branch");
  check(collect_answers(*machine, "all_sols(L, B, S).") ==
            std::vector<std::string>{"L = [1,2,3], B = [1,2,3], S = [1,2,3]"},
        "findall/bagof/setof preserve Collect in EntryAux under GC stress");
  check(collect_answers(*machine, "with_output_to(atom(A), (write(hi), write(42))).") ==
            std::vector<std::string>{"A = hi42"},
        "with_output_to/2 preserves Capture and sink_kind in EntryAux under GC stress");
}

constexpr std::string_view kSoftNativeSrc =
    "ns_cond(1).\nns_cond(2).\nns_test(Mode, R) :- (Mode == ok, ns_cond(X) *-> R = X ; R = 99).\n"
    "det_snap(10).\ndet_snap(20).\n";
constinit rt::UnitTag kSoftTag{};
constexpr std::array<std::string_view, 1> kSoftAtoms{"ok"};
constexpr std::array<rt::NativeCallee, 1> kSoftCalls{rt::NativeCallee{"user", "ns_cond", 1}};

void ns_cond_1(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    static constexpr std::array<std::uint32_t, 2> kAll{rt::state_of(1, 0), rt::state_of(2, 0)};
    return first_of(m, r, frame, &ns_cond_1, &ns_cond_1, kAll);
  }
  const std::int64_t val = (state == rt::state_of(1, 0)) ? 1 : 2;
  if (!rt::unify(m, rt::arg(r, frame, 0), rt::small_int(val))) return rt::fail(m);
  rt::proceed(m, rt::frame_cont(r, frame));
}

void ns_test_2(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    const Cell mode = rt::arg(r, frame, 0);
    const Cell out = rt::arg(r, frame, 1);
    const std::uint64_t cont = rt::frame_cont(r, frame);
    const std::size_t mark = rt::choice_mark(m);
    const auto else_frame = rt::resume_frame(m, r, &ns_test_2, rt::state_of(1, 2), r.cut, cont, std::array<Cell, 1>{out});
    const std::size_t soft_id = rt::push_soft(m, else_frame, r.cut);
    if (!rt::unify(m, mode, rt::atom_cell(r.atoms[0]))) return rt::fail(m);
    const Cell x = rt::put_ref(rt::alloc(m, 1));
    const auto then_frame = rt::resume_frame(
        m, r, &ns_test_2, rt::state_of(1, 1), r.cut, cont,
        std::array<Cell, 3>{x, out, rt::small_int(static_cast<std::int64_t>(soft_id))});
    return rt::call_goal(m, r, 0, std::array<Cell, 1>{x}, then_frame, mark);
  }
  if (state == rt::state_of(1, 1)) {
    rt::soft_commit(m, static_cast<std::size_t>(rt::small_value(rt::var(r, frame, 2))));
    if (!rt::unify(m, rt::var(r, frame, 1), rt::var(r, frame, 0))) return rt::fail(m);
    return rt::proceed(m, rt::heap_cont(r, frame));
  }
  if (!rt::unify(m, rt::var(r, frame, 0), rt::small_int(99))) return rt::fail(m);
  rt::proceed(m, rt::heap_cont(r, frame));
}

void det_snap_1(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == rt::kCall) {
    static constexpr std::array<std::uint32_t, 2> kAll{rt::state_of(1, 0), rt::state_of(2, 0)};
    return first_of(m, r, frame, &det_snap_1, &det_snap_1, kAll);
  }
  return rt::interpret_clause(m, r, 2, frame, state >> 16U);
}

// テスト 3b: 生成コード側の *->（push_soft / soft_commit）と開いた Pick::Native 選択点の detach_native を検証。
void check_native_soft_cut_and_detach() {
  const std::vector<rt::NativeEntry> entries{entry_of(kSoftNativeSrc, "ns_cond", 1, &ns_cond_1),
                                             entry_of(kSoftNativeSrc, "ns_test", 2, &ns_test_2),
                                             entry_of(kSoftNativeSrc, "det_snap", 1, &det_snap_1)};
  auto machine = Machine::create();
  check(rt::install_unit(*machine, rt::NativeUnit{"soft_n", kSoftNativeSrc, &kSoftTag, entries, kSoftAtoms, kSoftCalls}),
        "install soft_n");
  check(collect_answers(*machine, "ns_test(ok, R).") == std::vector<std::string>{"R = 1", "R = 2"},
        "native push_soft/soft_commit yields all condition answers and skips committed else");
  check(collect_answers(*machine, "ns_test(no, R).") == std::vector<std::string>{"R = 99"},
        "native push_soft runs else branch when condition fails");

  mosa::Stop first = machine->query("det_snap(X).");
  check(first.kind == mosa::StopKind::Success && mosa::format_answer(*machine, first) == "X = 10",
        "det_snap first answer before detach");
  auto& impl = mosa::engine_impl(*machine);
  mosa::Predicate* snap = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("det_snap"), 1});
  check(snap != nullptr && snap->native != nullptr, "det_snap attached before detach");
  mosa::detach_native(impl, *snap);
  mosa::Stop second = machine->next();
  check(second.kind == mosa::StopKind::Success && mosa::format_answer(*machine, second) == "X = 20",
        "detached open Pick::Native choice point finishes remaining clause via hold_alternatives");
}

// テスト 3c: デバッガの 4 ポート箱（DebugBox / DebugRedo）が EntryAux 分離後も正常に動作することを検証。
void check_debugger_with_entry_aux() {
  auto machine = Machine::create();
  check(machine->load_program("dp(a).\ndp(b).\ndq(a, 1).\ndq(b, 2).\n").ok, "load debugger test program");
  auto& impl = mosa::engine_impl(*machine);
  impl.message_lang = mosa::MessageLanguage::En;
  std::string trace_out;
  mosa::DebugConsole console;
  console.write = [&trace_out](std::string_view text) { trace_out += text; };
  console.read_line = [](std::string& line) {
    line = "c\n";
    return true;
  };
  impl.debug.console = std::move(console);

  const auto answers = collect_answers(*machine, "(trace, dp(X), dq(X, Y)).");
  check(answers == std::vector<std::string>{"X = a, Y = 1", "X = b, Y = 2"},
        "traced backtracking query produces expected answers");
  check(has(trace_out, "Call") && has(trace_out, "Exit") && has(trace_out, "Redo"),
        "traced backtracking query emits Call/Exit/Redo ports: " + trace_out);
}

}  // namespace

int main() {
  check_entry_layout_and_aux_accounting();
  check_entry_aux_heap_limit();
  check_keyed_scans_and_gc_scan_log();
  check_stale_peak_recount_interp();
  check_stale_peak_recount_native();
  check_dispatch_codegen_non_first_arg();
  check_dispatch_codegen_skip_and_guard();
  check_zero_choice_immediate_fail_on_nil();
  check_non_first_dispatch_order_and_table();
  check_entry_aux_control_and_solutions();
  check_native_soft_cut_and_detach();
  check_debugger_with_entry_aux();
  return mosa_test::failures() == 0 ? 0 : 1;
}
