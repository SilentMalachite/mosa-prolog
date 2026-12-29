// フェーズ 14（ADR 0028）。追跡しても答えが変わらないこと（カット、findall/3、catch/3、setup_call_cleanup/3、call/N）、
// 決定的な問い合わせの後に番兵が残らないこと（has_more は箱の選択点を数えないので、; の問いでは見つからない）、
// DebugConsole の無い機械（mosatest、mosac の実行ファイル、埋め込み）は trace の後も箱を作らないこと、
// setup_call_cleanup/3 の選択点を中に残した箱を r と f で切っても後始末が外された回数だけ動くこと（タスク 6）、
// 定義が見える前に置いたスパイポイントが、後で読み込んだ述語の呼び出しで止まること（タスク 8）、利用者が Lib:G と
// 書いたライブラリの呼び出しが 1 つの箱になること（ADR 0028 の改訂）、デバッガの述語の節は permission_error で読み込みを
// 止めること（SPEC 第5節）。a は debugger_abort_test.cpp が見る。
// ポートの行そのものはトランスクリプト（tests/cpp/data/debugger）で確かめる。
#include "debugger_support.hpp"

#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace debugger_support;

// 書いた行を覚える。読む行はいつも空で、どのポートでも creep になる。
struct Console {
  std::string text;
  std::size_t writes = 0;
};

void give_console(mosa::Machine& machine, Console& console) {
  mosa::DebugConsole made;
  made.write = [&console](std::string_view text) {
    console.text += text;
    ++console.writes;
  };
  made.read_line = [](std::string& line) {
    line = "\n";
    return true;
  };
  mosa::engine_impl(machine).debug.console = std::move(made);
}

// 答えを尽きるまで順に字面にする。上限は、答えが尽きない誤りでテストが止まらないため。
std::vector<std::string> all_answers(mosa::Machine& machine, const std::string& goal) {
  std::vector<std::string> texts;
  mosa::Stop stop = machine.query(goal + ".");
  bool ended = false;
  for (int count = 0; count < 8 && !ended; ++count) {
    texts.push_back(stop_text(machine, stop));
    ended = stop.kind != mosa::StopKind::Success || !stop.more;
    if (!ended) stop = machine.next();
  }
  // 上限で切ると、9 個目からの違いを見落とす。比べるゴールはどれも 8 個より少ない答えで尽きる（Muse のレビュー）。
  mosa_test::check(ended, goal + ": the answers end within 8");
  return texts;
}

std::string joined(const std::vector<std::string>& texts) {
  std::string out;
  for (const std::string& text : texts) out += "[" + text + "]";
  return out;
}

// Review Focus 1。creep で最後まで追った答えと、デバッグなしの答えが、答えの数と ; の有無まで同じ。
void check_trace_same_answers() {
  constexpr std::array<std::string_view, 9> goals{
      "findall(X, (member(X, [1,2,3]), X > 1), L)",
      "once(member(X, [a,b]))",
      "(member(X, [1,2]) -> Y = X ; Y = none)",
      "(member(X, [1,2]) *-> true ; X = none)",
      "\\+ member(z, [a])",
      "catch((member(X, [1,2]), X > 1, throw(t(X))), t(Y), true)",
      "setup_call_cleanup(true, member(X, [1,2]), true), X > 1",
      "call(len, [a,b], N)",
      "(member(X, [1,2,3]), X >= 2, !)",
  };
  for (const std::string_view goal : goals) {
    auto plain = make_machine();
    auto traced = make_machine();
    Console console;
    give_console(*traced, console);
    const std::string label{goal};
    const auto expected = all_answers(*plain, label);
    const auto actual = all_answers(*traced, "trace, " + label);
    mosa_test::check(expected == actual, label + ": same answers, plain " + joined(expected) + " traced " + joined(actual));
    mosa_test::check(console.writes > 0, label + ": ports were written");
  }
}

// 決定的な問い合わせを追った後、番兵も DebugRedo も残らない。catch/3 と *-> の中で抜ける箱も見る。どちらも上に
// 選択点が無いかを stack.size() で決める（disarm_catch、SoftCommit）ので、番兵が残れば選択点も残る。
void check_trace_choice_depth() {
  constexpr std::array<std::string_view, 3> goals{
      "len([a,b], N)",
      "catch(len([a],N), _, true)",
      "(len([a],N) *-> true ; true)",
  };
  for (const std::string_view goal : goals) {
    auto plain = make_machine();
    auto traced = make_machine();
    Console console;
    give_console(*traced, console);
    const std::string label{goal};
    const mosa::Stop plain_stop = plain->query(label + ".");
    const mosa::Stop traced_stop = traced->query("trace, " + label + ".");
    mosa_test::check(plain_stop.kind == mosa::StopKind::Success && traced_stop.kind == mosa::StopKind::Success,
                     label + ": both succeed");
    mosa_test::check(plain->choice_depth() == traced->choice_depth(),
                     label + ": depth " + std::to_string(plain->choice_depth()) + " plain, " +
                         std::to_string(traced->choice_depth()) + " traced");
    mosa_test::check(console.writes > 0, label + ": ports were written");
    if (goal == goals[0]) {
      mosa_test::check(console.text.find(" Exit: (1) len([a,b],2) ? ") != std::string::npos,
                       label + ": the exit port of the outer box, got [" + console.text + "]");
    }
  }
}

// 深い再帰を追った後の GC は、抜けた箱の行を開いている箱の表から捨て、伸びた容量を返す。表は Heap::state に
// 数えないので、返さないと一番深かったときの大きさを持ち続ける（Muse のレビュー）。
void check_open_boxes_given_back() {
  auto machine = make_machine();
  Console console;
  give_console(*machine, console);
  const auto& impl = mosa::engine_impl(*machine);
  mosa_test::check(machine->query("length(L, 5000), trace, len(L, _).").kind == mosa::StopKind::Success,
                   "open_boxes: trace a deep recursion");
  const std::size_t grown = impl.debug.open_boxes.capacity();
  mosa_test::check(machine->query("nodebug, garbage_collect.").kind == mosa::StopKind::Success, "open_boxes: collect");
  // MOSA_GC_STRESS=1 では問い合わせの中の GC がもう返しているので、伸びた大きさは確かめない。
  mosa_test::check(impl.debug.open_boxes.capacity() <= 64,
                   "open_boxes: given back, " + std::to_string(grown) + " then " +
                       std::to_string(impl.debug.open_boxes.capacity()));
  // 開いている箱の行は捨てない。容量だけを見ると、GC が表を空にする壊し方でも通る。空にすると、GC の後に開く箱は外の
  // 箱を見つけず深さ 1 になる（敵対的レビュー、2026-11-19）。
  mosa_test::check(machine->load_program("outer :- garbage_collect, len([a], _).\n").ok, "open_boxes: load outer/0");
  console.text.clear();
  mosa_test::check(machine->query("trace, outer.").kind == mosa::StopKind::Success, "open_boxes: trace outer");
  mosa_test::check(console.text.find(" Call: (2) len([a],") != std::string::npos,
                   "open_boxes: a box opened after a GC inside outer is at depth 2, got [" + console.text + "]");
}

// spy/1、nospy/1、leash/1 が置いた組そのもの。tests/pl/debugger.pl の行は成功しか見ないので、引数を無視する壊し方や、
// 誤りの前に一部を置く壊し方でも通る（敵対的レビュー、2026-11-19）。ポートの bit は call、exit、redo、fail、exception。
void check_spy_and_leash_state() {
  auto machine = make_machine();
  auto& impl = mosa::engine_impl(*machine);
  const auto leashed_after = [&](std::string_view goal) {
    mosa_test::check(machine->query(std::string{goal} + ".").kind == mosa::StopKind::Success, std::string{goal});
    return static_cast<int>(impl.debug.leashed);
  };
  mosa_test::check(leashed_after("leash([none, +call, exit])") == 0b00011, "leash: none, then +call and exit");
  mosa_test::check(leashed_after("leash(all), leash(-exit)") == 0b11101, "leash: -exit after all");
  mosa_test::check(leashed_after("leash(none), leash(+exit), leash(-exit), leash(+exit)") == 0b00010,
                   "leash: +exit after -exit");
  mosa_test::check(leashed_after("leash([])") == 0b00010, "leash: [] keeps the set");
  mosa_test::check(leashed_after("catch(leash([fail, nope]), _, true)") == 0b00010, "leash: an error changes nothing");
  std::ostringstream err;
  std::streambuf* saved_err = std::cerr.rdbuf(err.rdbuf());
  const mosa::Stop bad =
      machine->query("catch(spy([len/2, 3]), E, true), E = error(type_error(predicate_indicator, 3), _).");
  const bool none_placed = impl.debug.spies.empty() && !impl.debug_on;
  const mosa::Stop named = machine->query("spy(len).");
  const std::vector<mosa::SpyKey> placed = impl.debug.spies;
  const mosa::Stop removed = machine->query("nospy(len).");
  std::cerr.rdbuf(saved_err);
  mosa_test::check(bad.kind == mosa::StopKind::Success && none_placed, "spy: an error in the list places nothing");
  mosa_test::check(named.kind == mosa::StopKind::Success && placed.size() == 1 && placed[0].arity == 2 &&
                       placed[0].name == impl.atoms.intern("len") && placed[0].module == impl.user_module,
                   "spy: a bare name places len/2 in user");
  mosa_test::check(removed.kind == mosa::StopKind::Success && impl.debug.spies.empty(), "nospy: a bare name takes it off");
}

// 例外のポートで取り込んだ投げられた項は、ポートを書いたら捨てる。巻き戻しは 1 歩の中で箱をみな通るので、前は
// 箱の数だけ写しが積もり、8 MiB では 400 段の再帰が投げた 3000 要素のリストが、追うときだけヒープの上限で問い合わせ
// ごと止まった（深さ 318 の例外のポートの後、敵対的レビュー、2026-11-19）。追っても追わなくても catch/3 が受ける。
void check_exception_ports_leave_no_copies() {
  constexpr std::string_view program =
      "d(0) :- length(L, 3000), throw(big(L)).\n"
      "d(N) :- N > 0, M is N - 1, d(M).\n";
  for (const std::string_view prefix : {"", "trace, "}) {
    auto machine = mosa::Machine::create(std::size_t{8} << 17);
    mosa_test::check(machine->load_program(program).ok, "exception copies: load");
    mosa::engine_impl(*machine).message_lang = mosa::MessageLanguage::En;
    Console console;
    give_console(*machine, console);
    const std::string label = "exception copies [" + std::string{prefix} + "]";
    bool caught = false;
    try {
      const mosa::Stop stop =
          machine->query("catch((" + std::string{prefix} + "d(400)), E, true), notrace, E = big(_), nodebug.");
      caught = stop.kind == mosa::StopKind::Success;
    } catch (...) {
      // 前の実装では、ヒープの上限が query の外へ出た。
    }
    mosa_test::check(caught, label + ": caught under 8 MiB");
    if (!prefix.empty()) {
      mosa_test::check(occurrences(console.text, " Exception: (") >= 400, label + ": the exception ports were written");
    }
  }
}

// spy/1 の知らせの項は書いたらヒープから捨てる。前は鍵の数だけ積もり（1 つ 3 語）、--heap-max 1 では 14000 個の
// foo/1 のリストで上限に当たって、置いて知らせたのにデバッガは切れたままになった（敵対的レビュー、2026-11-19）。
// 14000 個の知らせは 1 つずつ文面の機械を作るので遅い。100 個で spy/1 の前後のヒープの差を見る。前は 2400 バイト。
void check_spy_notices_leave_no_garbage() {
  auto machine = make_machine();
  mosa_test::check(machine->load_program("foo(1).\nfill([]).\nfill([foo/1|T]) :- fill(T).\n").ok, "spy heap: load");
  std::ostringstream err;
  std::streambuf* saved_err = std::cerr.rdbuf(err.rdbuf());
  const mosa::Stop stop = machine->query(
      "length(L, 100), fill(L), statistics(heap, [H0|_]), spy(L), statistics(heap, [H1|_]), D is H1 - H0, D < 800.");
  std::cerr.rdbuf(saved_err);
  mosa_test::check(stop.kind == mosa::StopKind::Success, "spy heap: 100 notices leave under 800 bytes, got " +
                                                              stop_text(*machine, stop));
  mosa_test::check(mosa::engine_impl(*machine).debug_on, "spy heap: the debugger is on");
}

// 口が無ければ、trace の後もポートの行はどこにも出ず、箱の番号も 1 つも使わない。
void check_no_console() {
  auto plain = make_machine();
  auto bare = make_machine();
  const mosa::Stop plain_stop = plain->query("len([a], N).");
  std::ostringstream out;
  std::ostringstream err;
  std::streambuf* saved_out = std::cout.rdbuf(out.rdbuf());
  std::streambuf* saved_err = std::cerr.rdbuf(err.rdbuf());
  const mosa::Stop stop = bare->query("trace, len([a], N).");
  std::cout.rdbuf(saved_out);
  std::cerr.rdbuf(saved_err);
  const auto& impl = mosa::engine_impl(*bare);
  mosa_test::check(stop.kind == mosa::StopKind::Success && plain_stop.kind == mosa::StopKind::Success,
                   "no console: succeeds");
  mosa_test::check(impl.debug_on && impl.debug.mode == mosa::DebugMode::Creep, "no console: trace still sets the state");
  mosa_test::check(out.str().empty() && err.str().empty(), "no console: nothing written, got [" + err.str() + "]");
  mosa_test::check(impl.debug.next_box == 1, "no console: no box was opened");
  mosa_test::check(bare->choice_depth() == plain->choice_depth(), "no console: same choice depth");
}

// 成功のポートで r。再試行で番兵より上を切るので 1 回、閉じて 1 回。
void check_retry_cleanup() {
  std::string answer;
  std::string ports;
  const std::string count = run_cleanup_case({"retry_cleanup", "trace, r", " Exit: (1) r ? ", "r"}, answer, ports);
  mosa_test::check(count_is(count, 2), "retry_cleanup: N = 2, got [" + count + "]");
  mosa_test::check(answer.ends_with(" ;"), "retry_cleanup: answer with more, got [" + answer + "]");
  mosa_test::check(occurrences(ports, " Call: (1) r ? ") == 2, "retry_cleanup: the box was reopened, [" + ports + "]");
}

// 最初の再試行のポートで r。切り詰めで 1 回、2 回目の s が member を使い切って 1 回。
void check_redo_retry_cleanup() {
  std::string answer;
  std::string ports;
  const std::string count =
      run_cleanup_case({"redo_retry_cleanup", "trace, s, fail", " Redo: (1) s ? ", "r"}, answer, ports);
  mosa_test::check(count_is(count, 2), "redo_retry_cleanup: N = 2, got [" + count + "]");
  mosa_test::check(answer == "false", "redo_retry_cleanup: false, got [" + answer + "]");
}

// 最初の再試行のポートで f。切り詰めで 1 回だけ。f を creep と読むと 2 つ目の答えの成功のポートが出るので、
// s の成功のポートが 1 回だけであることも見る。
void check_redo_fail_cleanup() {
  std::string answer;
  std::string ports;
  const std::string count =
      run_cleanup_case({"redo_fail_cleanup", "trace, s, fail", " Redo: (1) s ? ", "f"}, answer, ports);
  mosa_test::check(count_is(count, 1), "redo_fail_cleanup: N = 1, got [" + count + "]");
  mosa_test::check(answer == "false", "redo_fail_cleanup: false, got [" + answer + "]");
  mosa_test::check(occurrences(ports, " Exit: (1) s ? ") == 1, "redo_fail_cleanup: one exit of s, [" + ports + "]");
  mosa_test::check(occurrences(ports, " Fail: (1) s ? ") == 1, "redo_fail_cleanup: one fail of s, [" + ports + "]");
}

// 例外のポートで f。巻き戻しで後始末が 1 回動き、失敗に変えても二度目は動かない。例外は失敗になるので
// catch/3 には届かず、問い合わせは失敗する。
void check_exception_fail_cleanup() {
  std::string answer;
  std::string ports;
  const std::string count = run_cleanup_case(
      {"exception_fail_cleanup", "trace, catch(e, _, true)", " Exception: (1) e oops ? ", "f"}, answer, ports);
  mosa_test::check(count_is(count, 1), "exception_fail_cleanup: N = 1, got [" + count + "]");
  mosa_test::check(answer == "false", "exception_fail_cleanup: false, got [" + answer + "]");
  mosa_test::check(occurrences(ports, " Exception: (1) e oops ? ") == 1,
                   "exception_fail_cleanup: one exception of e, [" + ports + "]");
}

// 例外のポートで r。1 回目の巻き戻しの後始末と、やり直してまた投げたときの後始末で 2 回。二度目の例外は
// catch/3 が受ける。
void check_exception_retry_cleanup() {
  std::string answer;
  std::string ports;
  const std::string count = run_cleanup_case(
      {"exception_retry_cleanup", "trace, catch(e, _, true)", " Exception: (1) e oops ? ", "r"}, answer, ports);
  mosa_test::check(count_is(count, 2), "exception_retry_cleanup: N = 2, got [" + count + "]");
  mosa_test::check(answer != "false", "exception_retry_cleanup: caught, got [" + answer + "]");
  mosa_test::check(occurrences(ports, " Call: (1) e ? ") == 2,
                   "exception_retry_cleanup: the box was reopened, [" + ports + "]");
  mosa_test::check(occurrences(ports, " Exception: (1) e oops ? ") == 2,
                   "exception_retry_cleanup: two exceptions of e, [" + ports + "]");
}

// library(Name) で読んだモジュールを、利用者のテキストが同じ名前で宣言し直したら、ライブラリの印は戻る。
// 印が残ると、再定義した側の中の呼び出しまでトレースから隠れる。
void check_library_redefine() {
  auto machine = make_machine();
  const auto& impl = mosa::engine_impl(*machine);
  const auto is_library = [&impl](std::string_view name) {
    for (const mosa::Module& module : impl.modules) {
      if (impl.atoms.name(module.name) == name) return module.library;
    }
    return false;
  };
  mosa_test::check(is_library("lists"), "library_redefine: library(lists) is marked");
  mosa_test::check(machine->load_program(":- module(lists, [mine/1]).\nmine(a).\n").ok,
                   "library_redefine: the user text redeclares lists");
  mosa_test::check(!is_library("lists"), "library_redefine: the mark is gone after the redeclaration");
}

// デバッガの 9 つの述語は system の述語なので、利用者の節は permission_error で読み込みを止める（SPEC 第5節）。
// tests/pl/debugger.pl の dbg_redefine は consult の失敗しか見ないので、誤りの形はここで見る（PR #4 の 2 度目の
// 敵対的レビュー）。
void check_redefine_permission() {
  struct Case {
    std::string_view clause;
    std::string_view indicator;
  };
  constexpr std::array<Case, 9> cases{{{"trace.", "trace/0"},
                                       {"notrace.", "notrace/0"},
                                       {"debug.", "debug/0"},
                                       {"nodebug.", "nodebug/0"},
                                       {"spy(_).", "spy/1"},
                                       {"nospy(_).", "nospy/1"},
                                       {"nospyall.", "nospyall/0"},
                                       {"leash(_).", "leash/1"},
                                       {"debugging.", "debugging/0"}}};
  for (const Case& item : cases) {
    auto machine = mosa::Machine::create();
    const mosa::LoadStatus status = machine->load_program(std::string{item.clause} + "\n");
    const std::string want = "permission_error(modify,static_procedure," + std::string{item.indicator} + ")";
    mosa_test::check(!status.ok && status.message.find(want) != std::string::npos,
                     "redefine_permission: " + std::string{item.clause} + " got [" + status.message + "]");
  }
}

// 失敗した読み込みは leash/1 の変更も残さない（2026-11-18 の持ち主の決定 B。入り切りと進み方と同じ組で戻す）。
// 成功した読み込みの変更は実行の旗と同じく残る。
void check_leash_rollback() {
  auto machine = make_machine();
  const auto& impl = mosa::engine_impl(*machine);
  mosa_test::check(machine->query("leash([none, call]).").kind == mosa::StopKind::Success,
                   "leash_rollback: set call only");
  const mosa::LoadStatus failed = machine->load_program(":- leash(all).\n:- fail.\n");
  mosa_test::check(!failed.ok, "leash_rollback: the load fails");
  mosa_test::check(impl.debug.leashed == 0x01, "leash_rollback: back to call only");
  const mosa::LoadStatus kept = machine->load_program(":- leash(-call).\n");
  mosa_test::check(kept.ok && impl.debug.leashed == 0x00, "leash_rollback: a good load keeps the change");
}

// 失敗した :- Goal の指令の中で打った n は、読み込みの巻き戻しで取り消される（CHANGELOG の既知の制限、持ち主の決定 B）。
// 対照に、同じ n を成功する指令の中で打てば残ることを見る。
bool nodebug_in_directive(std::string_view label, std::string_view text, bool& loaded) {
  auto machine = make_machine();
  const auto& impl = mosa::engine_impl(*machine);
  Scripted script{" Call: (1) dbg_t ? ", "n", {}, {}, false};
  give_script(*machine, script);
  mosa_test::check(machine->query("trace.").kind == mosa::StopKind::Success, std::string{label} + ": trace");
  loaded = machine->load_program(text).ok;
  mosa_test::check(script.used, std::string{label} + ": n was typed, [" + script.text + "]");
  return impl.debug_on && impl.debug.mode == mosa::DebugMode::Creep;
}

void check_directive_nodebug_rollback() {
  bool loaded = true;
  const bool undone = nodebug_in_directive("nodebug_rollback", "dbg_t.\n:- dbg_t, fail.\n", loaded);
  mosa_test::check(!loaded && undone, "nodebug_rollback: a failed directive undoes n");
  const bool kept_on = nodebug_in_directive("nodebug_kept", "dbg_t.\n:- dbg_t.\n", loaded);
  mosa_test::check(loaded && !kept_on, "nodebug_kept: n stays after a good load");
}

// コントローラの裁定 16。skip のまま捨てた問い合わせの skip_box はもうポートを出さない。次の問い合わせの drop_run
// が creep に戻さないと、次の trace まで箱が 1 つも作られない。
void check_skip_dropped() {
  auto machine = make_machine();
  auto& impl = mosa::engine_impl(*machine);
  impl.debug_on = true;
  impl.debug.mode = mosa::DebugMode::Skip;
  impl.debug.skip_box = 7;
  mosa_test::check(machine->query("true.").kind == mosa::StopKind::Success, "skip_dropped: the query succeeds");
  mosa_test::check(impl.debug.mode == mosa::DebugMode::Creep && impl.debug.skip_box == 0,
                   "skip_dropped: drop_run returns skip to creep");
  // trace を呼ばずに次の問い合わせを追う。trace は進み方を creep にするので、呼ぶと古い skip を見落とす（Muse のレビュー）。
  Console console;
  give_console(*machine, console);
  mosa_test::check(machine->query("len([], N).").kind == mosa::StopKind::Success, "skip_dropped: the next query");
  mosa_test::check(console.text.find(" Call: (1) len([],_G1) ? ") != std::string::npos &&
                       console.text.find(" Exit: (1) len([],0) ? ") != std::string::npos,
                   "skip_dropped: the next query writes its ports, [" + console.text + "]");
}

// コントローラの裁定 17。読み込む前に置いたスパイポイントは (user, append, 3) で覚えられ、use_module の後の呼び出しは
// (lists, append, 3) に引き当たる。置いた鍵を今引き直して合わせるので、leap はその呼び出しで止まる。nospy/1 も
// 同じ引き直しで外す。
void check_spy_before_load() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  impl.message_lang = mosa::MessageLanguage::En;
  Console console;
  give_console(*machine, console);
  mosa_test::check(machine->query("spy(append/3).").kind == mosa::StopKind::Success, "spy_before_load: spy");
  mosa_test::check(machine->query("use_module(library(lists)).").kind == mosa::StopKind::Success,
                   "spy_before_load: use_module");
  const mosa::Stop stop = machine->query("append([a], [b], L).");
  mosa_test::check(stop.kind == mosa::StopKind::Success, "spy_before_load: append succeeds");
  mosa_test::check(console.text.find(" Call: (1) append([a],[b],_G1) ? ") != std::string::npos,
                   "spy_before_load: leap stops at append, [" + console.text + "]");
  mosa_test::check(machine->query("nospy(append/3).").kind == mosa::StopKind::Success, "spy_before_load: nospy");
  mosa_test::check(impl.debug.spies.empty(), "spy_before_load: nospy removes the early spy point");
}

// spy を読み込みの前後で二度置いても、同じ述語の鍵は一つだけ。
void check_spy_twice_one_key() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  impl.message_lang = mosa::MessageLanguage::En;
  Console console;
  give_console(*machine, console);
  mosa_test::check(machine->query("spy(append/3), use_module(library(lists)), spy(append/3).").kind ==
                       mosa::StopKind::Success,
                   "spy_twice: query");
  mosa_test::check(impl.debug.spies.size() == 1, "spy_twice: one key, got " + std::to_string(impl.debug.spies.size()));
}

void check_control_alias_ports() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  impl.message_lang = mosa::MessageLanguage::En;
  Console console;
  give_console(*machine, console);
  mosa_test::check(machine->load_program(":- module(ctrl, [(!)/0, call/1]).").ok, "export controls");
  const auto my_call = impl.atoms.intern("my_call");
  mosa::ImportSpec spec;
  spec.kind = mosa::ImportSpec::Kind::Only;
  spec.only.push_back(mosa::Import{impl.atoms.intern("call"), 1, my_call});
  spec.only.push_back(mosa::Import{impl.atoms.intern("!"), 0, impl.atoms.intern("my_cut")});
  mosa_test::check(!mosa::apply_imports(impl, impl.atoms.intern("ctrl"), impl.user_module, spec), "alias controls");
  const std::string notice = mosa::spy_command(impl, impl.user_module, my_call, 1, true);
  mosa_test::check(!impl.debug_on && impl.debug.spies.empty() && notice.find("has no ports") != std::string::npos,
                   "+ cannot place a spy point on call/1 through an alias");
  const auto stop = machine->query("trace, my_call(true), (true ; fail), my_cut.");
  mosa_test::check(stop.kind == mosa::StopKind::Success && !stop.more && console.text.empty(),
                   "aliases of call and cut have no box, [" + console.text + "]");
}

void check_spy_alias_rollback() {
  auto machine = make_machine();
  Console console;
  give_console(*machine, console);
  const std::string header = ":- module(m_spy, []).\n";
  mosa_test::check(machine->load_program(header).ok, "create spy context");
  mosa_test::check(machine->query("spy(m_spy:my_p/2), debug.").kind == mosa::StopKind::Success, "spy before import");
  const std::string use = header + ":- use_module(library(lists), [";
  mosa_test::check(machine->load_program(use + "sum_list/2 as my_p]).\nrun(X) :- lists:sum_list([2,3],X).").ok,
                   "import the first alias");
  mosa_test::check(!machine->load_program(use + "max_list/2 as my_p]).\n:- fail.").ok, "reject the new alias");
  console.text.clear();
  const auto stop = machine->query("m_spy:run(5).");
  mosa_test::check(stop.kind == mosa::StopKind::Success && console.text.find(" Call: (1) sum_list(") != std::string::npos,
                   "leap stops at the original definition after rollback, [" + console.text + "]");
}

struct Traced {
  std::string ports;
  std::string answers;
};

// creep で答えを尽きるまで聞き、ポートの行と答えを返す。
Traced trace_goal(const std::string& goal) {
  auto machine = make_machine();
  mosa_test::check(machine->load_program("qa(L) :- lists:append([a], [b], L).\n").ok, "qualified: load qa/1");
  Console console;
  give_console(*machine, console);
  const std::string answers = joined(all_answers(*machine, goal));
  return Traced{console.text, answers};
}

// 利用者の文脈から Lib:G と書いたライブラリの呼び出しも、修飾しない append/3 と同じく 1 つの箱で、中の再帰は見せない
// （ADR 0028 の改訂、敵対的レビュー）。トップレベル、節の本体、call/1、call/N、leap のスパイポイントで同じになる。
void check_library_qualified() {
  const Traced top = trace_goal("trace, lists:append([a], [b], L)");
  mosa_test::check(top.ports.find(" Call: (1) append([a],[b],_G1) ? ") != std::string::npos &&
                       top.ports.find(" Exit: (1) append([a],[b],[a,b]) ? ") != std::string::npos &&
                       occurrences(top.ports, " Call: ") == 1,
                   "qualified: one box at the top, [" + top.ports + "]");
  const Traced body = trace_goal("trace, qa(L)");
  mosa_test::check(body.ports.find(" Call: (2) append([a],[b],_G1) ? ") != std::string::npos &&
                       occurrences(body.ports, " Call: ") == 2,
                   "qualified: one box in a clause body, [" + body.ports + "]");
  const Traced called = trace_goal("trace, call(lists:append([a], [b], L))");
  mosa_test::check(called.ports.find(" Call: (1) append([a],[b],_G1) ? ") != std::string::npos &&
                       occurrences(called.ports, " Call: ") == 1,
                   "qualified: one box through call/1, [" + called.ports + "]");
  const Traced extra = trace_goal("trace, call(lists:append([a]), [b], L)");
  mosa_test::check(extra.ports.find(" Call: (1) append([a],[b],_G1) ? ") != std::string::npos &&
                       occurrences(extra.ports, " Call: ") == 1,
                   "qualified: one box through call/3, [" + extra.ports + "]");
  const Traced leap = trace_goal("spy(lists:append/3), lists:append([a], [b], L)");
  mosa_test::check(leap.ports.find(" Call: (1) append([a],[b],_G1) ? ") != std::string::npos,
                   "qualified: leap stops at the spy point, [" + leap.ports + "]");
  // 箱を見せた後も答えは同じ。ポートだけを見ると、箱を作ったゴールが失敗しても通る（Muse のレビュー）。
  for (const Traced* traced : {&top, &body, &called, &extra, &leap}) {
    mosa_test::check(traced->answers == "[L = [a,b] .]", "qualified: the answer is kept, " + traced->answers);
  }
}

// Lib:G の箱のやり直し。答えごとに Redo と Exit が出て、最後に Fail が 1 回出る。system:G は見せない。
void check_library_qualified_redo() {
  const Traced redo = trace_goal("trace, lists:append(X, Y, [a])");
  mosa_test::check(occurrences(redo.ports, " Call: ") == 1 && occurrences(redo.ports, " Redo: (1) append(") == 2 &&
                       occurrences(redo.ports, " Exit: (1) append(") == 2 &&
                       occurrences(redo.ports, " Fail: (1) append(_G1,_G2,[a]) ? ") == 1,
                   "qualified: redo of the box, [" + redo.ports + "] " + redo.answers);
  const Traced hidden = trace_goal("trace, system:atom_length(abc, N)");
  mosa_test::check(hidden.ports.empty(), "qualified: system:G has no box, [" + hidden.ports + "]");
}

// BUG-05（ADR 0001）: '.'/2 のデバッグポートはリスト表記 [a] / [a|b] で出し、'.'/1 や '.'/3 は構造体表記を保つ。
void check_dot_goal_ports() {
  for (const std::string_view goal :
       {"trace, catch([a], _, true)", "trace, catch(call('.', a, []), _, true)",
        "trace, catch(call('.'(a), []), _, true)", "trace, catch(call(user:'.', a, []), _, true)"}) {
    const Traced traced = trace_goal(std::string{goal});
    mosa_test::check(traced.ports.find(" Call: (1) [a] ? ") != std::string::npos &&
                         traced.ports.find(" Exception: (1) [a] ") != std::string::npos &&
                         traced.ports.find("'.'(a,[])") == std::string::npos,
                     std::string{goal} + ": dot/2 port uses list notation, [" + traced.ports + "]");
  }
  const Traced improper = trace_goal("trace, catch([a|b], _, true)");
  mosa_test::check(improper.ports.find(" Call: (1) [a|b] ? ") != std::string::npos &&
                       improper.ports.find("'.'(a,b)") == std::string::npos,
                   "dot/2 improper list port uses [a|b], [" + improper.ports + "]");
  const Traced unary = trace_goal("trace, catch(call('.', a), _, true)");
  mosa_test::check(unary.ports.find(" Call: (1) '.'(a) ? ") != std::string::npos,
                   "dot/1 keeps structure notation, [" + unary.ports + "]");
  const Traced ternary = trace_goal("trace, catch(call([a], b), _, true)");
  mosa_test::check(ternary.ports.find(" Call: (1) '.'(a,[],b) ? ") != std::string::npos,
                   "dot/3 keeps structure notation, [" + ternary.ports + "]");
  // ライブラリ修飾付き '.'/2 も Tag::Lis (IrTag::List) のまま debug_box_qualified の対象になる（BUG-05 レビュー修正）。
  for (const std::string_view goal :
       {"trace, catch(lists:[a], _, true)", "trace, catch(call(lists:'.', a, []), _, true)",
        "trace, catch(call(lists:'.'(a), []), _, true)", "spy(lists:'.'/2), catch(call(lists:'.', a, []), _, true)",
        "spy(lists:'.'/2), catch(lists:[a], _, true)"}) {
    const Traced traced = trace_goal(std::string{goal});
    mosa_test::check(traced.ports.find(" Call: (1) [a] ? ") != std::string::npos &&
                         traced.ports.find(" Exception: (1) [a] ") != std::string::npos &&
                         occurrences(traced.ports, " Call: ") == 1 &&
                         traced.ports.find("'.'(a,[])") == std::string::npos,
                     std::string{goal} + ": library-qualified dot/2 opens a list-notation box, [" + traced.ports + "]");
  }
}

// BUG-05 2次レビュー修正: 定義済みの多解 '.'/2（非ライブラリモジュール）で Exit/Redo/Fail もリスト表記になり、
// builtin_qualify と step の双方を通っても箱が二重に開かないことを確かめる。
void check_defined_dot_goal_ports() {
  const auto run = [](const std::string& goal) {
    auto machine = make_machine();
    mosa_test::check(machine->load_program(":- module(m_dot, ['.'/2]).\n'.'(a, [1]).\n'.'(b, [1]).\n").ok,
                     "load m_dot:'.'/2");
    Console console;
    give_console(*machine, console);
    const std::string answers = joined(all_answers(*machine, goal));
    return Traced{console.text, answers};
  };
  for (const std::string_view goal :
       {"trace, m_dot:[X, 1]", "trace, call(m_dot:'.', X, [1])", "trace, call(m_dot:'.'(X), [1])"}) {
    const Traced traced = run(std::string{goal});
    mosa_test::check(traced.answers == "[X = a ;][X = b .]", std::string{goal} + ": answers, " + traced.answers);
    mosa_test::check(occurrences(traced.ports, " Call: ") == 1 &&
                         traced.ports.find(" Call: (1) [_G1,1] ? ") != std::string::npos &&
                         traced.ports.find(" Exit: (1) [a,1] ? ") != std::string::npos &&
                         traced.ports.find(" Redo: (1) [_G1,1] ? ") != std::string::npos &&
                         traced.ports.find(" Exit: (1) [b,1] ? ") != std::string::npos &&
                         traced.ports.find("'.'(") == std::string::npos,
                     std::string{goal} + ": single box with list notation across Exit/Redo, [" + traced.ports + "]");
  }
  const Traced failed = run("trace, m_dot:[c, 1]");
  mosa_test::check(failed.answers == "[false]" && occurrences(failed.ports, " Call: ") == 1 &&
                       failed.ports.find(" Call: (1) [c,1] ? ") != std::string::npos &&
                       failed.ports.find(" Fail: (1) [c,1] ? ") != std::string::npos &&
                       failed.ports.find("'.'(") == std::string::npos,
                   "defined dot/2 fail port uses list notation in single box, [" + failed.ports + "]");
}

// 無修飾（layers.empty()）の call('.', a, []) / call('.'(a), []) でもヒープに Tag::Str '.'/2 が現れず、
// call('.'(a), b) ではゴール枠とは別に 2 語コンスセル [a|b] がヒープに確保されることを確かめる。
void check_call_dot_unqualified_heap_case(std::string_view query, std::string_view label, bool expect_ab_cons = false) {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  impl.gc_stress = 0;
  impl.gc_trigger = std::numeric_limits<std::size_t>::max();
  const auto stop = machine->query(query);
  const std::string text = stop_text(*machine, stop);
  mosa_test::check(stop.kind == mosa::StopKind::Exception &&
                       text.find("existence_error(procedure,'.'/2)") != std::string::npos,
                   std::string{label} + ": raises existence_error for '.'/2, got [" + text + "]");
  const std::uint32_t dot_id = impl.atoms.intern(".");
  const std::uint64_t bad_dot_hdr = mosa::pack_functor(dot_id, 2);
  const std::uint64_t a_raw = impl.heap.atom(impl.atoms.intern("a")).raw();
  const std::uint64_t b_raw = impl.heap.atom(impl.atoms.intern("b")).raw();
  const std::uint64_t dot_goal_word = mosa::pack_goal_word(2, impl.user_module);
  bool found_bad_dot = false;
  bool found_cons = false;
  for (std::size_t i = 0; i < impl.heap.size(); ++i) {
    if (impl.heap.word_at(i) == bad_dot_hdr) found_bad_dot = true;
    if (expect_ab_cons && i + 1 < impl.heap.size() && impl.heap.word_at(i) == a_raw &&
        impl.heap.word_at(i + 1) == b_raw) {
      const bool in_goal_frame =
          i >= 4 && impl.heap.word_at(i - 4) == dot_id && impl.heap.word_at(i - 3) == dot_goal_word;
      if (!in_goal_frame) found_cons = true;
    }
  }
  mosa_test::check(!found_bad_dot, std::string{label} + ": no Tag::Str '.'/2 on heap");
  if (expect_ab_cons) mosa_test::check(found_cons, std::string{label} + ": with_args allocates 2-word cons [a|b]");
}

// debug_port を介さず control.cpp (with_args) 単体がヒープ上へ Tag::Lis を作ることを直接確かめる。
void check_call_dot_heap_case(std::string_view query, std::string_view label) {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  // MOSA_GC_STRESS=1 では安全点で一時項 ':'(no_such_mod, built) が回収されるため、このヒープ観察のみ GC を抑止する。
  impl.gc_stress = 0;
  impl.gc_trigger = std::numeric_limits<std::size_t>::max();
  const auto stop = machine->query(query);
  mosa_test::check(stop.kind == mosa::StopKind::Exception, std::string{label} + ": raises module existence_error");
  const std::uint32_t colon_id = impl.atoms.intern(":");
  const std::uint32_t mod_id = impl.atoms.intern("no_such_mod");
  const std::uint32_t dot_id = impl.atoms.intern(".");
  const std::uint32_t a_id = impl.atoms.intern("a");
  const std::uint32_t nil_id = impl.atoms.intern("[]");
  const std::uint64_t colon_hdr = mosa::pack_functor(colon_id, 2);
  const std::uint64_t bad_dot_hdr = mosa::pack_functor(dot_id, 2);
  const std::uint64_t mod_raw = impl.heap.atom(mod_id).raw();
  const std::uint64_t dot_atom_raw = impl.heap.atom(dot_id).raw();
  bool found_built = false;
  bool found_bad_dot = false;
  for (std::size_t i = 0; i < impl.heap.size(); ++i) {
    const std::uint64_t word = impl.heap.word_at(i);
    if (word == bad_dot_hdr) found_bad_dot = true;
    if (word == colon_hdr && i + 2 < impl.heap.size() && impl.heap.word_at(i + 1) == mod_raw) {
      const mosa::Cell arg1{impl.heap.word_at(i + 2)};
      const bool is_input =
          arg1.raw() == dot_atom_raw ||
          (arg1.tag() == mosa::Tag::Str && impl.heap.functor_atom(arg1) == dot_id && impl.heap.functor_arity(arg1) == 1);
      if (is_input) continue;
      found_built = true;
      mosa_test::check(arg1.tag() == mosa::Tag::Lis &&
                           impl.heap.list_head(arg1).raw() == impl.heap.atom(a_id).raw() &&
                           impl.heap.list_tail(arg1).raw() == impl.heap.atom(nil_id).raw(),
                       std::string{label} + ": with_args builds Tag::Lis [a]");
    }
  }
  mosa_test::check(found_built && !found_bad_dot, std::string{label} + ": no Tag::Str '.'/2 on heap");
}

void check_call_dot_and_wide_heap_invariants() {
  check_call_dot_heap_case("call(no_such_mod:'.', a, []).", "call/3 dot atom");
  check_call_dot_heap_case("call(no_such_mod:'.'(a), []).", "call/2 dot unary");
  check_call_dot_unqualified_heap_case("call('.', a, []).", "call/3 unqualified dot atom");
  check_call_dot_unqualified_heap_case("call('.'(a), []).", "call/2 unqualified dot unary");
  check_call_dot_unqualified_heap_case("call('.'(a), b).", "call/2 unqualified dot cons", true);
  // C++ 側から kMaxFunctorArity (2047) 引数の項を渡しても、Heap::structure の ResourceLimit で catch/3 を貫通しない。
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const std::vector<mosa::Cell> args(mosa::kMaxFunctorArity, impl.heap.atom(impl.atoms.intern("a")));
  const mosa::Cell wide = impl.heap.structure(impl.atoms.intern("p"), args);
  mosa::GlobalValue entry;
  entry.value = mosa::export_term(impl, wide);
  impl.globals.insert_or_assign(impl.atoms.intern("wide2047"), std::move(entry));
  try {
    const auto stop = machine->query("nb_getval(wide2047, G), catch(call(G, a), error(F, _), true).");
    const std::string answer = stop.kind == mosa::StopKind::Success ? mosa::format_answer(*machine, stop) : "";
    mosa_test::check(stop.kind == mosa::StopKind::Success && answer.find("F = representation_error(max_arity)") != std::string::npos,
                     "wide 2047-arg term raises catchable representation_error(max_arity), got [" + answer + "]");
  } catch (const mosa::ResourceLimit& err) {
    mosa_test::check(false, std::string{"wide 2047-arg term pierced catch/3 with ResourceLimit: "} + err.what());
  }
}

// BUG-12B: 失敗ロードで消滅した新規モジュールの孤児 spy を除去し、既存モジュールおよび一時モジュールへ
// 書き換えられた事前 spy は保持・復元する。
void check_failed_module_spy_rollback() {
  const std::string bad_mod = ":- module(temp_mod, [secret/0]).\n:- spy(secret/0).\nsecret.\nbroken(\n";
  const auto load_quiet = [](mosa::Machine& m, std::string_view src) {
    std::ostringstream err;
    std::streambuf* saved = std::cerr.rdbuf(err.rdbuf());
    const bool ok = m.load_program(src).ok;
    std::cerr.rdbuf(saved);
    return ok;
  };
  auto fresh = make_machine();
  auto& fresh_impl = mosa::engine_impl(*fresh);
  mosa_test::check(!load_quiet(*fresh, bad_mod), "spy rollback: bad module load fails");
  mosa_test::check(fresh_impl.debug.spies.empty() && !fresh_impl.debug_on,
                   "spy rollback: orphan spy removed and debug stays off");
  std::ostringstream err;
  std::streambuf* saved_err = std::cerr.rdbuf(err.rdbuf());
  const bool dbg_ok = fresh->query("debugging.").kind == mosa::StopKind::Success;
  std::cerr.rdbuf(saved_err);
  mosa_test::check(dbg_ok && err.str().find("temp_mod") == std::string::npos,
                   "spy rollback: debugging omits vanished module, got [" + err.str() + "]");
  auto kept = make_machine();
  auto& kept_impl = mosa::engine_impl(*kept);
  mosa_test::check(kept->query("spy(keep_me/0).").kind == mosa::StopKind::Success, "spy rollback: spy keep_me");
  mosa_test::check(!load_quiet(*kept, bad_mod), "spy rollback: bad module load fails with existing spy");
  mosa_test::check(kept_impl.debug.spies.size() == 1 && kept_impl.debug.spies[0].module == kept_impl.user_module &&
                       kept_impl.debug.spies[0].name == kept_impl.atoms.intern("keep_me"),
                   "spy rollback: surviving module spy is kept");
  const auto mod_file = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "spy_rollback_mod.pl";
  std::filesystem::create_directories(mod_file.parent_path());
  { std::ofstream out(mod_file, std::ios::binary); out << ":- module(temp_mod2, [early_p/0]).\nearly_p.\n"; }
  auto retarget = make_machine();
  auto& rt_impl = mosa::engine_impl(*retarget);
  mosa_test::check(retarget->query("spy(early_p/0).").kind == mosa::StopKind::Success, "spy rollback: spy early_p");
  const std::string use_bad =
      ":- use_module('" + mosa::utf8_from_path(mod_file) + "').\n:- spy(early_p/0).\nbroken(\n";
  mosa_test::check(!load_quiet(*retarget, use_bad), "spy rollback: retargeted bad load fails");
  std::error_code ec;
  std::filesystem::remove(mod_file, ec);
  mosa_test::check(rt_impl.debug.spies.size() == 1 && rt_impl.debug.spies[0].module == rt_impl.user_module &&
                       rt_impl.debug.spies[0].name == rt_impl.atoms.intern("early_p"),
                   "spy rollback: retargeted spy restored to user:early_p/0");
  mosa_test::check(retarget->query("nospy(early_p/0).").kind == mosa::StopKind::Success &&
                       rt_impl.debug.spies.empty(),
                   "spy rollback: nospy removes restored early_p/0");
}

}  // namespace

int main() {
  check_trace_same_answers();
  check_trace_choice_depth();
  check_no_console();
  check_open_boxes_given_back();
  check_spy_notices_leave_no_garbage();
  check_exception_ports_leave_no_copies();
  check_spy_and_leash_state();
  check_retry_cleanup();
  check_redo_retry_cleanup();
  check_redo_fail_cleanup();
  check_exception_fail_cleanup();
  check_exception_retry_cleanup();
  check_library_redefine();
  check_redefine_permission();
  check_leash_rollback();
  check_directive_nodebug_rollback();
  check_skip_dropped();
  check_spy_before_load();
  check_spy_twice_one_key();
  check_control_alias_ports();
  check_spy_alias_rollback();
  check_library_qualified();
  check_library_qualified_redo();
  check_dot_goal_ports();
  check_defined_dot_goal_ports();
  check_call_dot_and_wide_heap_invariants();
  check_failed_module_spy_rollback();
  return mosa_test::failures() == 0 ? 0 : 1;
}
