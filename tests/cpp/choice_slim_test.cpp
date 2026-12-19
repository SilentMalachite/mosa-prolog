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
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace mosa_gen::mlists {
mosa::rt::NativeUnit unit(std::string_view source);
}
namespace mosa_gen::mcslim {
mosa::rt::NativeUnit unit(std::string_view source);
}

namespace {

using mosa::Cell;
using mosa::Machine;
using mosa::Tag;
namespace rt = mosa::rt;
using mosa_test::check;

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
  for (mosa::Stop stop = machine.query(query); stop.kind == mosa::StopKind::Success; stop = machine.next()) {
    out.push_back(mosa::format_answer(machine, stop));
  }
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
  if (!next_states.empty() || !next_other.empty()) {
    frame = rt::push_alternative(m, r, frame, proc, next_states, next_other);
  }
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

  (void)rt::push_alternative(impl, regs, impl.ip == mosa::kNoFrame ? 0 : impl.ip, &noop_proc, kRest);
  mosa::drop_run(impl);
  check(impl.counted_vectors.stack == 0, "drop_run resets counted_vectors.stack");
  const auto frame2 = mosa::write_goal_frame(impl, impl.atoms.intern("p"), impl.user_module, 0, mosa::kNoFrame,
                                             std::array<Cell, 1>{rt::small_int(1)});
  (void)rt::push_alternative(impl, regs, frame2, &noop_proc, kRest);
  check(impl.counted_vectors.stack == 1, "push after drop_run re-charges reused stack capacity");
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
      "tbl(_, _, k0, 1).\ntbl(_, _, _, 2).\ntbl(_, _, k1, 3).\ntbl(_, _, k2, 4).\ntbl(_, _, k3, 5).\n"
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
            has(call_body(emitted.source, "pmem_2"), "const Cell first = rt::deref(rt::arg(r, frame, 1));"),
        "pmem_2_call dispatches on arg 1 and enables self-tail loop");
  check(has(emitted.source, "void pright_5fof_3_step(") &&
            has(call_body(emitted.source, "pright_5fof_3"), "const Cell first = rt::deref(rt::arg(r, frame, 2));"),
        "pright_5fof_3_call dispatches on arg 2 and enables self-tail loop");
  check(has(emitted.source, "void pnext_5fto_3_step(") &&
            has(call_body(emitted.source, "pnext_5fto_3"), "const Cell first = rt::deref(rt::arg(r, frame, 2));"),
        "pnext_5fto_3_call dispatches on arg 2 and enables self-tail loop");
  check(has(call_body(emitted.source, "pwrap0_2"), "const Cell first = rt::deref(rt::arg(r, frame, 1));"),
        "pwrap0_2_call skips meta-wrapped arg 0 and dispatches on arg 1");
  check(has(call_body(emitted.source, "ptbl_4"), "const Cell first = rt::deref(rt::arg(r, frame, 2));") &&
            has(call_body(emitted.source, "ptbl_4"), "rt::lookup_dispatch(m, r, 0, first), kOther)"),
        "ptbl_4_call reads arg 2 and passes it to lookup_dispatch");
}

constinit rt::UnitTag kCallerTag{};
constexpr std::array<rt::NativeCallee, 4> kRealCalls{
    rt::NativeCallee{"lists", "member", 2},
    rt::NativeCallee{"cslim", "mem", 2},
    rt::NativeCallee{"cslim", "right_of", 3},
    rt::NativeCallee{"cslim", "next_to", 3},
};

// テスト 2b: ビルド時に mosac が生成した本物の C++ 関数（lists:member/2、cslim:mem/2・right_of/3・next_to/3）に
// [] を渡したとき、ヒープ確保 0・レジスタスピル 0・選択点 0 で即失敗することを確認する。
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
  check(mix1 != nullptr && mix1->native != nullptr && mix1->native_prefers_heap,
        "cslim:mix1/3 with 2 keyless clauses on arg 1 sets native_prefers_heap");
  check(tbl2 != nullptr && tbl2->native != nullptr && !tbl2->native_prefers_heap,
        "cslim:tbl2/4 with 1 keyless clause on arg 2 keeps !native_prefers_heap");

  const rt::Regs regs = rt::regs(impl, kCallerTag);
  const Cell nil = impl.heap.atom(impl.atoms.intern("[]"));
  const auto assert_zero_alloc_fail = [&](std::uint32_t callee, std::size_t arity, std::string_view label) {
    mosa::collect_garbage(impl);
    std::vector<Cell> args;
    for (std::size_t i = 0; i + 1 < arity; ++i) args.push_back(impl.heap.fresh_ref());
    args.push_back(nil);
    const std::size_t heap_before = impl.heap.size();
    rt::call_goal(impl, regs, callee, args, mosa::kNoFrame, 0);
    check(impl.native_reg_active && impl.ip == rt::kRegFrame && impl.heap.size() == heap_before,
          std::string{label} + ": staged in kRegFrame without prefers_heap spill");
    const mosa::Stop stop = mosa::run_loop(impl);
    check(stop.kind == mosa::StopKind::Failure && impl.heap.size() == heap_before && impl.stack.empty(),
          std::string{label} + ": fails on [] with 0 heap words and 0 choice points");
    mosa::drop_run(impl);
  };
  assert_zero_alloc_fail(0, 2, "lists:member(X, [])");
  assert_zero_alloc_fail(1, 2, "cslim:mem(X, [])");
  assert_zero_alloc_fail(2, 3, "cslim:right_of(A, B, [])");
  assert_zero_alloc_fail(3, 3, "cslim:next_to(A, B, [])");
}

// テスト 2c: 本物の mosac 生成単位（cslim.pl）を bundle_library で同梱し、key_arg = 1, 2 の未束縛全節順・
// 鍵あり/鍵なし混在の順序保全・meta_predicate 第 1 引数スキップ・8 キー表がインタプリタと完全一致することを検証。
void check_non_first_dispatch_order_and_table() {
  const std::string cslim_src = read_text(std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "cpp" / "data" / "cslim.pl");
  rt::bundle_library("cslim", mosa_gen::mcslim::unit(cslim_src));

  auto native_m = Machine::create();
  check(native_m->load_program(":- use_module(library(cslim)).\nuser_ok.\n").ok, "load bundled generated cslim");
  auto interp_m = Machine::create();
  check(interp_m->load_program(cslim_src).ok && interp_m->load_program("user_ok.\n").ok, "load interpreted cslim");

  constexpr std::array<std::string_view, 14> kQueries{
      "right_of(X, Y, [a, b, c]).", "next_to(X, Y, [a, b, c]).",
      "mix1(x, a, R).",             "mix1(x, b, R).",             "mix1(x, [], R).",       "mix1(x, K, R).",
      "tbl2(x, y, k0, R).",         "tbl2(x, y, k5, R).",         "tbl2(x, y, [], R).",    "tbl2(x, y, K, R).",
      "wrap0(user_ok, a).",         "wrap0(user_ok, b).",         "wrap0(user_ok, []).",   "wrap0(user_ok, K).",
  };
  for (const std::string_view q : kQueries) {
    const std::string mod_q = "cslim:" + std::string{q};
    check(collect_answers(*native_m, q) == collect_answers(*interp_m, mod_q),
          "generated vs interpreter order matches for " + std::string{q});
  }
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
  check_dispatch_codegen_non_first_arg();
  check_zero_choice_immediate_fail_on_nil();
  check_non_first_dispatch_order_and_table();
  check_entry_aux_control_and_solutions();
  check_native_soft_cut_and_detach();
  check_debugger_with_entry_aux();
  return mosa_test::failures() == 0 ? 0 : 1;
}
