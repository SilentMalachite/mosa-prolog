// Writer のバイト予算上限（H-3）、portray/1 の括弧遅延付与（L-6）、term_to_atom/2 の EOF 終端（L-7）、
// same_term の変数名 deref（L-8）を検証する。既存の 750 行超テストファイルに追記しないため新設した。

#include "harness.hpp"
#include "machine/internal.hpp"
#include "mosa/heap.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"
#include "mosa/repl.hpp"
#include "mosa/writer.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t kLimit1MiB = std::size_t{1} << 17;

class NullBuf final : public std::streambuf {
 protected:
  int_type overflow(int_type ch) override { return ch == traits_type::eof() ? traits_type::not_eof(ch) : ch; }
  std::streamsize xsputn(const char*, std::streamsize count) override { return count; }
};

class CoutCapture {
 public:
  explicit CoutCapture(std::streambuf* buf) : saved_(std::cout.rdbuf(buf)) {}
  CoutCapture(const CoutCapture&) = delete;
  CoutCapture& operator=(const CoutCapture&) = delete;
  ~CoutCapture() { std::cout.rdbuf(saved_); }

 private:
  std::streambuf* saved_;
};

std::string prolog_path_atom(const std::filesystem::path& path) {
  const std::u8string text = path.generic_u8string();
  std::string out = "'";
  for (const char8_t unit : text) {
    const char ch = static_cast<char>(unit);
    if (ch == '\'') out += "''";
    else out.push_back(ch);
  }
  out.push_back('\'');
  return out;
}

std::string captured_atom(mosa::Machine& machine, std::string_view goal) {
  const mosa::Stop stop = machine.query(goal);
  if (stop.kind != mosa::StopKind::Success) return "<failed>";
  for (const mosa::Binding& binding : stop.bindings) {
    if (binding.name != "A") continue;
    mosa::WriteOptions options;
    options.quoted = false;
    return mosa::write_term(machine.heap(), machine.operators(), machine.heap().deref(binding.variable), options, {});
  }
  return "<missing>";
}

double dag_time_limit(const mosa::Machine& machine) {
  if (mosa::engine_impl(machine).gc_stress != 0) return 30.0;
#ifdef NDEBUG
  return 1.0;
#else
  return 30.0;
#endif
}

void check_hits_heap_limit_query(mosa::Machine& machine, std::string_view goal, std::string_view label) {
  NullBuf sink;
  const CoutCapture capture(&sink);
  const auto started = std::chrono::steady_clock::now();
  bool limited = false;
  try {
    (void)machine.query(goal);
  } catch (const mosa::ResourceLimit& error) {
    limited = std::string_view{error.what()} == "heap_limit";
  }
  const std::chrono::duration<double> took = std::chrono::steady_clock::now() - started;
  const double limit = dag_time_limit(machine);
  mosa_test::check(limited, std::string{label} + " throws heap_limit");
  mosa_test::check(took.count() < limit,
                   std::string{label} + " finishes within " + std::to_string(limit) + "s (got " +
                       std::to_string(took.count()) + "s)");
}

// H-3: WriteOptions::max_bytes 単体の境界（write_term / write_terms 合計）を確認する。
void check_max_bytes_unit() {
  mosa::AtomTable atoms;
  mosa::Heap heap(atoms);
  const auto ops = mosa::OperatorTable::iso_core();
  const auto f = atoms.intern("f");
  const mosa::Cell term = heap.structure(f, std::array<mosa::Cell, 2>{heap.atom(atoms.intern("ab")),
                                                                        heap.atom(atoms.intern("cd"))});
  mosa::WriteOptions exact;
  exact.max_bytes = 8;  // "f(ab,cd)"
  mosa_test::check(mosa::write_term(heap, ops, term, exact, {}) == "f(ab,cd)", "max_bytes exact fits");
  exact.max_bytes = 7;
  bool threw = false;
  try {
    (void)mosa::write_term(heap, ops, term, exact, {});
  } catch (const mosa::ResourceLimit& error) {
    threw = std::string_view{error.what()} == "heap_limit";
  }
  mosa_test::check(threw, "max_bytes one short throws heap_limit");
  const std::array<mosa::Cell, 2> pair{heap.atom(atoms.intern("abcd")), heap.atom(atoms.intern("efgh"))};
  mosa::WriteOptions pair_opt;
  pair_opt.max_bytes = 8;
  mosa_test::check(mosa::write_terms(heap, ops, pair, pair_opt, {}).size() == 2, "write_terms exact sum fits");
  pair_opt.max_bytes = 7;
  threw = false;
  try {
    (void)mosa::write_terms(heap, ops, pair, pair_opt, {});
  } catch (const mosa::ResourceLimit& error) {
    threw = std::string_view{error.what()} == "heap_limit";
  }
  mosa_test::check(threw, "write_terms one short throws heap_limit");
}

// H-3: 1 MiB 上限下で代表 2 経路（write / term_to_atom）を検証し、残りの組み合わせと portray 付き print/1 は
// Debug+ASan の CI 時間を抑えるため 32 KiB 上限（dag(22) 展開 > 12 MiB）で網羅検証する。
void check_dag_budget_stops() {
  const std::string program =
      "dag(0, a).\n"
      "dag(N, f(T, T)) :- N > 0, M is N - 1, dag(M, T).\n"
      "ldag(0, a).\n"
      "ldag(N, [T|T]) :- N > 0, M is N - 1, ldag(M, T).\n"
      "portray(no_match) :- true.\n";
  constexpr std::size_t kLimit32KiB = std::size_t{1} << 12;
  auto big = mosa::Machine::create(kLimit1MiB);
  auto small = mosa::Machine::create(kLimit32KiB);
  mosa_test::check(big->load_program(program).ok && small->load_program(program).ok, "dag budget programs load");
  const auto run_stop = [](mosa::Machine& m, const std::string& goal, const std::string& label) {
    check_hits_heap_limit_query(m, goal, label);
    mosa_test::check(m.query("X = ok, X == ok.").kind == mosa::StopKind::Success, "machine recovers after dag stop");
  };
  for (const std::string_view builder : {"dag(22, T)", "dag(30, T)", "ldag(22, T)", "ldag(30, T)"}) {
    const std::array<std::string_view, 5> ops{"write(T).", "write_term(T, [quoted(true)]).", "write_canonical(T).",
                                              "with_output_to(atom(_), write(T)).", "term_to_atom(T, _)."};
    for (const std::string_view op : ops) {
      const bool on_1mib = builder == "dag(30, T)" && (op == "write(T)." || op == "term_to_atom(T, _).");
      const std::string goal = std::string{builder} + ", " + std::string{op};
      run_stop(on_1mib ? *big : *small, goal, "dag stops quickly: " + goal);
    }
    const std::string print_goal = std::string{builder} + ", print(T).";
    run_stop(*small, print_goal, "dag print stops quickly: " + print_goal);
  }
}

// H-3: フラッシュ済みファイルがある場合、小出力では回収せず、大出力時のみ回収して成功する。
void check_reclaim_on_budget_pressure() {
  const std::filesystem::path dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp";
  std::filesystem::create_directories(dir);
  const std::filesystem::path path = dir / "writer-budget-reclaim.txt";
  const std::string big_atom(200 * 1024, 'x');
  const std::string helper = "portray(no_match) :- true.\n";
  const std::array<std::string, 3> big_goals{
      "with_output_to(atom(_), write('" + big_atom + "')).",
      "with_output_to(atom(_), print('" + big_atom + "')).",
      "term_to_atom('" + big_atom + "', _).",
  };
  for (const std::string& goal : big_goals) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
    auto machine = mosa::Machine::create(kLimit1MiB);
    mosa_test::check(machine->load_program(helper).ok, "reclaim helper loads");
    const std::string setup =
        "open(" + prolog_path_atom(path) + ", write, _, [alias(wb_s)]), tab(wb_s, 921600), flush_output(wb_s).";
    mosa_test::check(machine->query(setup).kind == mosa::StopKind::Success, "reclaim setup flushes 900 KiB");
    auto& impl = mosa::engine_impl(*machine);
    mosa_test::check(impl.streams.at(3).disk_base == 0, "no reclaim before pressure");
    {
      NullBuf sink;
      const CoutCapture capture(&sink);
      mosa_test::check(machine->query("write(a).").kind == mosa::StopKind::Success, "small write succeeds");
    }
    mosa_test::check(impl.streams.at(3).disk_base == 0, "small write does not trigger unnecessary reclaim");
    mosa_test::check(machine->query(goal).kind == mosa::StopKind::Success, "large write succeeds via reclaim");
    mosa_test::check(impl.streams.at(3).disk_base > 0, "large write reclaimed flushed stream");
    mosa_test::check(machine->query("close(wb_s).").kind == mosa::StopKind::Success, "reclaim stream closes");
    std::filesystem::remove(path, ec);
  }
}

// H-3: 予算残が 0 B でも Write モードの既存領域内への上書き（growth == 0）は成功する。
void check_write_overwrite_at_zero_budget() {
  const std::filesystem::path dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp";
  std::filesystem::create_directories(dir);
  const std::filesystem::path path = dir / "writer-budget-overwrite.txt";
  auto machine = mosa::Machine::create(kLimit1MiB);
  const auto prep = machine->query("open(" + prolog_path_atom(path) + ", write, _, [alias(ow_s), reposition(true)]), "
                                   "write(ow_s, '0123456789'), set_stream_position(ow_s, stream_position(0, 1, 1)).");
  mosa_test::check(prep.kind == mosa::StopKind::Success, "overwrite setup opens stream");
  auto& impl = mosa::engine_impl(*machine);
  const std::size_t total = mosa::heap_byte_budget(impl.heap.limit());
  const std::size_t heap_used = mosa::heap_byte_budget(impl.heap.size());
  const std::size_t fill = total > heap_used + 10 ? total - heap_used - 10 : 0;
  mosa::Stream filler;
  filler.kind = mosa::Stream::Kind::Memory;
  filler.mode = mosa::Stream::Mode::Write;
  filler.bytes.assign(fill, 'z');
  const std::size_t filler_id = impl.streams.insert(std::move(filler));
  mosa_test::check(mosa::stream_byte_budget(impl) == 0, "budget reaches zero");
  mosa_test::check(machine->query("write(ow_s, 'ABCDE').").kind == mosa::StopKind::Success,
                   "growth==0 overwrite succeeds at zero budget");
  impl.streams.erase_unaliased(filler_id);
  mosa_test::check(machine->query("close(ow_s).").kind == mosa::StopKind::Success, "overwrite stream closes");
  std::ifstream input(path, std::ios::binary);
  std::string content{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
  mosa_test::check(content == "ABCDE56789", "overwrite kept exact bytes: " + content);
  std::error_code ec;
  std::filesystem::remove(path, ec);
}

// L-6: portray の成功・失敗・GC・halt における括弧付与と呼び出し回数を確認する。
void check_portray_wrap_behavior() {
  {
    auto machine = mosa::Machine::create();
    const std::string program =
        "portray(+) :- write(plus).\n"
        "portray(1) :- write(one).\n"
        "portray(1^2) :- write(pow).\n";
    mosa_test::check(machine->load_program(program).ok, "l6 swap program loads");
    mosa_test::check(captured_atom(*machine, "with_output_to(atom(A), print(a = +)).") == "a=plus", "l6 rhs op swap");
    mosa_test::check(captured_atom(*machine, "with_output_to(atom(A), print((+) = a)).") == "plus=a", "l6 lhs op swap");
    mosa_test::check(captured_atom(*machine, "with_output_to(atom(A), print(- (+))).") == "-plus", "l6 prefix op swap");
    mosa_test::check(captured_atom(*machine, "with_output_to(atom(A), print(-(1))).") == "-one", "l6 minus num swap");
    mosa_test::check(captured_atom(*machine, "with_output_to(atom(A), print(-(1^2))).") == "-pow", "l6 minus pow swap");
  }
  {
    auto machine = mosa::Machine::create();
    const std::string program =
        "portray(+) :- nb_getval(l6_n, N), M is N + 1, nb_setval(l6_n, M), garbage_collect, fail.\n"
        "portray(1) :- nb_getval(l6_n, N), M is N + 1, nb_setval(l6_n, M), garbage_collect, fail.\n";
    mosa_test::check(machine->load_program(program).ok, "l6 keep program loads");
    mosa_test::check(
        machine->query("nb_setval(l6_n, 0), with_output_to(atom(A), print(a = +)), A == 'a=(+)', nb_getval(l6_n, 1).")
            .kind == mosa::StopKind::Success,
        "l6 keep wraps rhs op once after gc");
    mosa_test::check(
        machine->query("nb_setval(l6_n, 0), with_output_to(atom(A), print(-(1))), A == '- (1)', nb_getval(l6_n, 1).")
            .kind == mosa::StopKind::Success,
        "l6 keep wraps minus num once after gc");
  }
  {
    std::string dir = std::string(MOSA_SOURCE_DIR) + "/tests/tmp/l6_portray_halt.pl";
    {
      std::ofstream out(mosa::path_from_utf8(dir), std::ios::binary | std::ios::trunc);
      out << "portray(+) :- write(p), halt(6).\n";
    }
    const std::vector<std::pair<std::string, std::string>> cases{
        {"print(a = +).", "a=p"},
        {"print(- (+)).", "-p"},
    };
    for (const auto& [goal, expected] : cases) {
      std::ostringstream captured;
      const CoutCapture guard(captured.rdbuf());
      const std::vector<std::string_view> args{"mosa", dir, "-g", goal};
      const mosa::SessionResult result = mosa::run_session(args, "", false);
      std::cout.flush();
      mosa_test::check(result.code == 6 && captured.str() == expected,
                       "l6 halt without stray paren: got [" + captured.str() + "]");
    }
    std::error_code ec;
    std::filesystem::remove(mosa::path_from_utf8(dir), ec);
  }
}

void check_same_term_var_names(std::size_t pad_count, std::string_view label) {
  mosa::AtomTable atoms;
  mosa::Heap heap(atoms);
  const mosa::Cell v1 = heap.fresh_ref();
  const mosa::Cell v2 = heap.fresh_ref();
  const mosa::Cell v3 = heap.fresh_ref();
  const mosa::Cell bound_atom = heap.fresh_ref();
  heap.bind(v1, v2);
  heap.bind(bound_atom, heap.atom(atoms.intern("a")));

  std::vector<mosa::VarName> left_names;
  left_names.push_back(mosa::VarName{"X", v1});
  left_names.push_back(mosa::VarName{"FIRST_DUP", v1});
  left_names.push_back(mosa::VarName{"BOUND_A", bound_atom});
  for (std::size_t i = 0; i < pad_count; ++i) {
    left_names.push_back(mosa::VarName{"P" + std::to_string(i), heap.fresh_ref()});
  }
  const std::array<mosa::VarName, 1> right_x{mosa::VarName{"X", v3}};
  const std::array<mosa::VarName, 1> right_y{mosa::VarName{"Y", v3}};
  const std::array<mosa::VarName, 1> right_dup{mosa::VarName{"FIRST_DUP", v3}};
  const std::array<mosa::VarName, 1> right_bound{mosa::VarName{"BOUND_A", v3}};

  mosa_test::check(mosa::same_term(heap, v2, left_names, heap, v3, right_x), std::string{label} + " deref matches X");
  mosa_test::check(!mosa::same_term(heap, v2, left_names, heap, v3, right_y), std::string{label} + " deref rejects Y");
  mosa_test::check(!mosa::same_term(heap, v2, left_names, heap, v3, {}), std::string{label} + " deref rejects unnamed");
  mosa_test::check(!mosa::same_term(heap, v2, left_names, heap, v3, right_dup),
                   std::string{label} + " first name wins after deref");
  mosa_test::check(!mosa::same_term(heap, v2, left_names, heap, v3, right_bound),
                   std::string{label} + " bound atom name ignored");
}

// L-7: term_to_atom/2 が合成の "\n. " を足さず EOF 終端で読むため、末尾の \ が行継続へ化けない。
void check_term_to_atom_trailing_backslash() {
  auto machine = mosa::Machine::create();
  const std::vector<std::pair<std::string, std::string>> syntax_cases{
      {R"(catch(term_to_atom(_, '\'abc\\'), error(syntax_error(bad_escape), _), true).)", "l7 single quote \\"},
      {R"(catch(term_to_atom(_, '"abc\\'), error(syntax_error(bad_escape), _), true).)", "l7 double quote \\"},
      {R"(catch(term_to_atom(_, '\'abc'), error(syntax_error(unterminated_quoted), _), true).)", "l7 unterminated"},
      {R"(term_to_atom(T, '\'abc\\\n\''), T == abc.)", "l7 valid line continuation"},
      {R"(term_to_atom(T, 'foo % c'), T == foo.)", "l7 trailing line comment"},
      {R"(term_to_atom(T, 'foo. bar'), T == foo.)", "l7 term before rest"},
      {R"(catch(term_to_atom(_, ''), error(syntax_error(incomplete_term), _), true).)", "l7 empty"},
      {R"(catch(term_to_atom(_, 'a -'), error(syntax_error(incomplete_term), _), true).)", "l7 dangling operator"},
      {R"(term_to_atom(T, '+.'), T == '+.'.)", "l7 graphic dot atom"},
  };
  for (const auto& [goal, label] : syntax_cases) {
    mosa_test::check(machine->query(goal).kind == mosa::StopKind::Success, label);
  }
  const std::string fw_goal =
      R"(setup_call_cleanup(set_prolog_flag(japanese_punctuation, true),
           catch(term_to_atom(_, '「abc\\'), error(syntax_error(bad_escape), _), true),
           set_prolog_flag(japanese_punctuation, false)).)";
  mosa_test::check(machine->query(fw_goal).kind == mosa::StopKind::Success, "l7 fullwidth bracket \\");
  const std::string conv_goal =
      R"(setup_call_cleanup((set_prolog_flag(char_conversion, on), char_conversion('\n', b)),
           (term_to_atom(T, a), T == a),
           (char_conversion('\n', '\n'), set_prolog_flag(char_conversion, off))).)";
  mosa_test::check(machine->query(conv_goal).kind == mosa::StopKind::Success, "l7 char_conversion newline");
}

// H-3 レビュー: 空アトム演算子・無出力 portray の 0 バイト共有 DAG と collect(underscore_once) が時間バイパスしない。
void check_zero_byte_dag_and_collect() {
  {
    const std::string program =
        ":- op(500, yfx, '').\n"
        ":- dynamic(portray/1).\n"
        "edag(0, '').\n"
        "edag(N, X) :- N > 0, M is N - 1, edag(M, T), X =.. ['', T, T].\n"
        "portray(no_match) :- true.\n";
    // Debug+ASan 環境でも 2 バイト/節点の portray 連打が CI 上限に余裕を持って収まるよう 32 KiB 制限で検証する。
    constexpr std::size_t kLimit32KiB = std::size_t{1} << 12;
    auto machine = mosa::Machine::create(kLimit32KiB);
    mosa_test::check(machine->load_program(program).ok, "zero-byte dag program loads");
    mosa_test::check(
        machine->query("edag(6, T), with_output_to(atom(A), write(T)), atom_length(A, L), L > 0.").kind ==
            mosa::StopKind::Success,
        "small empty-op dag succeeds");
    check_hits_heap_limit_query(*machine, "edag(30, T), write(T).", "empty-op dag write");
    check_hits_heap_limit_query(*machine, "edag(30, T), print(T).", "empty-op dag print");
    mosa_test::check(machine->query("assertz((portray('') :- true)).").kind == mosa::StopKind::Success,
                     "assert empty portray");
    mosa_test::check(
        machine->query("X =.. ['', '', ''], with_output_to(atom(A), print(X)), A == ''.").kind ==
            mosa::StopKind::Success,
        "silent portray zero-byte print succeeds");
    check_hits_heap_limit_query(*machine, "edag(30, T), print(T).", "empty-op dag silent portray");
  }
  {
    mosa::AtomTable atoms;
    mosa::Heap heap(atoms);
    const auto ops = mosa::OperatorTable::iso_core();
    const auto f = atoms.intern("f");
    mosa::Cell cur = heap.fresh_ref();
    for (int depth = 0; depth < 30; ++depth) cur = heap.structure(f, std::array<mosa::Cell, 2>{cur, cur});
    mosa::WriteOptions opt;
    opt.underscore_once = true;
    opt.max_bytes = 64;
    bool threw_one = false;
    try {
      (void)mosa::write_term(heap, ops, cur, opt, {});
    } catch (const mosa::ResourceLimit& error) {
      threw_one = std::string_view{error.what()} == "heap_limit";
    }
    mosa_test::check(threw_one, "collect with underscore_once and max_bytes stops dag");
    bool threw_many = false;
    try {
      (void)mosa::write_terms(heap, ops, std::array<mosa::Cell, 1>{cur}, opt, {});
    } catch (const mosa::ResourceLimit& error) {
      threw_many = std::string_view{error.what()} == "heap_limit";
    }
    mosa_test::check(threw_many, "write_terms collect with underscore_once and max_bytes stops dag");
  }
}

// H-3 レビュー: トップレベル応答・未捕捉例外・読み込み指令例外・デバッガ w コマンドの共有 DAG が上限内で止まる。
void check_session_and_debugger_dag_limits() {
  const std::filesystem::path dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp";
  std::filesystem::create_directories(dir);
  const std::filesystem::path dag_path = dir / "writer-budget-session-dag.pl";
  const std::filesystem::path directive_path = dir / "writer-budget-directive-dag.pl";
  const std::string dag_defs =
      "dag(0, a).\n"
      "dag(N, f(T, T)) :- N > 0, M is N - 1, dag(M, T).\n"
      "use_dag(_).\n";
  {
    std::ofstream out(dag_path, std::ios::binary | std::ios::trunc);
    out << dag_defs;
  }
  {
    std::ofstream out(directive_path, std::ios::binary | std::ios::trunc);
    out << dag_defs << ":- dag(30, T), throw(T).\n";
  }
  constexpr std::size_t kLimit256KiB = std::size_t{1} << 15;
  const std::string dag_utf8 = mosa::utf8_from_path(dag_path);
  const std::string dir_utf8 = mosa::utf8_from_path(directive_path);
  const std::array<std::string_view, 3> goals{"dag(30, T)", "dag(30, T), throw(T)", "dag(30, T), atom_length(T, _)"};
  for (const std::string_view goal : goals) {
    const std::array<std::string_view, 4> args{"mosa", dag_utf8, "-g", goal};
    const std::size_t limit = goal == "dag(30, T), throw(T)" ? kLimit1MiB : kLimit256KiB;
    const auto started = std::chrono::steady_clock::now();
    const mosa::SessionResult result = mosa::run_session(args, "", false, limit);
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - started;
    mosa_test::check(result.code == 2 && !result.err.empty(), "session dag limit exit 2: " + std::string{goal});
    mosa_test::check(took.count() < 30.0, "session dag stops quickly: " + std::string{goal});
  }
  {
    const std::array<std::string_view, 2> args{"mosa", dir_utf8};
    const mosa::SessionResult result = mosa::run_session(args, "", false, kLimit256KiB);
    mosa_test::check(result.code == 2 && !result.err.empty(), "directive throw dag limit exit 2");
  }
  {
    auto machine = mosa::Machine::create(kLimit256KiB);
    mosa_test::check(machine->load_program(dag_defs).ok, "debugger dag program loads");
    auto& impl = mosa::engine_impl(*machine);
    bool sent_w = false;
    mosa::DebugConsole console;
    console.write = [](std::string_view) {};
    console.read_line = [&sent_w](std::string& line) {
      if (!sent_w) {
        sent_w = true;
        line = "w";
        return true;
      }
      line = "n";
      return true;
    };
    impl.debug.console = std::move(console);
    check_hits_heap_limit_query(*machine, "spy(use_dag/1), debug, dag(30, T), use_dag(T).", "debugger w dag");
  }
  std::error_code ec;
  std::filesystem::remove(dag_path, ec);
  std::filesystem::remove(directive_path, ec);
}

// Wave 3 再レビュー: portray/1 内の halt 直後に ResourceLimit で中断しても指令・問い合わせ両経路で halt_now が残留しない。
void check_portray_halt_limit_clears_halt_now() {
  auto machine = mosa::Machine::create(kLimit1MiB);
  const std::string prefix(800 * 1024, 'a');
  const std::string tail(300 * 1024, 'b');
  const std::string program = "portray(h6) :- write('" + tail + "'), halt(6).\n";
  mosa_test::check(machine->load_program(program).ok, "portray halt limit program loads");
  check_hits_heap_limit_query(*machine, "print(f('" + prefix + "', h6)).", "portray halt hits max_bytes");
  mosa_test::check(!mosa::engine_impl(*machine).halt_now, "halt_now cleared after ResourceLimit");
  mosa_test::check(machine->next().kind == mosa::StopKind::Failure, "next does not return stale Halt");
  mosa_test::check(!machine->load_program(":- fail.").ok && !mosa::engine_impl(*machine).halt_now,
                   "failing directive after ResourceLimit sees clean halt_now");
  bool directive_limited = false;
  try {
    (void)machine->load_program(":- print(f('" + prefix + "', h6)).\n");
  } catch (const mosa::ResourceLimit& error) {
    directive_limited = std::string_view{error.what()} == "heap_limit";
  }
  mosa_test::check(directive_limited && !mosa::engine_impl(*machine).halt_now,
                   "directive portray halt ResourceLimit clears halt_now");
  mosa_test::check(machine->query("X = ok, X == ok.").kind == mosa::StopKind::Success,
                   "machine stays usable after portray halt ResourceLimit");
}

// Wave 3 再レビュー 1: 既定上限・1 MiB 上限下で、空アトム演算子の長い共有鎖が note_node で誤停止しない。
void check_zero_byte_shared_not_false_limited() {
  const std::string program =
      ":- op(500, yf, '').\n"
      "chain(0, a) :- !.\n"
      "chain(N, X) :- N > 0, M is N - 1, chain(M, T), X =.. ['', T].\n"
      "same_all([], _).\n"
      "same_all([H|R], T) :- H = T, same_all(R, T).\n"
      "run_shared(A) :- chain(1500, T), garbage_collect, functor(F, f, 25), F =.. [_|L], same_all(L, T), !, "
      "garbage_collect, with_output_to(atom(A), write(F)).\n";
  std::string expected = "f(";
  for (int i = 0; i < 25; ++i) {
    if (i > 0) expected.push_back(',');
    expected.push_back('a');
  }
  expected.push_back(')');
  for (const std::size_t limit : {mosa::kDefaultHeapMax, kLimit1MiB}) {
    auto machine = mosa::Machine::create(limit);
    mosa_test::check(machine->load_program(program).ok, "shared zero-byte program loads");
    const std::string got = captured_atom(*machine, "run_shared(A).");
    mosa_test::check(got == expected, "shared zero-byte term not false limited: " + std::to_string(limit));
  }
}

// Wave 3 再レビュー 2: portray 実行中の親 Printer::out_ を予算計上し、入れ子 print / 大出力を上限内に抑える。
void check_nested_portray_active_write_budget() {
  {
    auto machine = mosa::Machine::create(kLimit1MiB);
    const std::string big800(800 * 1024, 'a');
    const std::string big600(600 * 1024, 'b');
    const std::string program =
        "big600('" + big600 + "').\n"
        "portray(b) :- tab(400000).\n"
        "portray(nest(N)) :- N > 0, M is N - 1, big600(A), print(f(A, nest(M))).\n";
    mosa_test::check(machine->load_program(program).ok, "nested portray program loads");
    check_hits_heap_limit_query(*machine, "print(f('" + big800 + "', b)).", "portray tab sees parent out_");
    mosa_test::check(mosa::engine_impl(*machine).active_write_bytes == 0, "active_write_bytes reset after tab limit");
    check_hits_heap_limit_query(*machine, "print(nest(50)).", "nested portray print hits limit");
    mosa_test::check(mosa::engine_impl(*machine).active_write_bytes == 0, "active_write_bytes reset after nest limit");
    mosa_test::check(machine->query("X = ok, X == ok.").kind == mosa::StopKind::Success,
                     "machine recovers after nested portray limit");
  }
  {
    const std::filesystem::path dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp";
    std::filesystem::create_directories(dir);
    const std::filesystem::path path = dir / "writer-budget-active-reclaim.txt";
    std::error_code ec;
    std::filesystem::remove(path, ec);
    auto machine = mosa::Machine::create(kLimit1MiB);
    const std::string mid400(400 * 1024, 'c');
    mosa_test::check(machine->load_program("portray(p) :- write(ok).\n").ok, "active reclaim portray loads");
    const std::string setup =
        "open(" + prolog_path_atom(path) + ", write, _, [alias(ar_s)]), tab(ar_s, 921600), flush_output(ar_s).";
    mosa_test::check(machine->query(setup).kind == mosa::StopKind::Success, "active reclaim setup flushes");
    mosa_test::check(
        machine->query("with_output_to(atom(A), print(f('" + mid400 + "', p))), atom_length(A, L), L > 400000.").kind ==
            mosa::StopKind::Success,
        "portray write succeeds after reclaiming flushed stream");
    auto& impl = mosa::engine_impl(*machine);
    mosa_test::check(impl.streams.at(3).disk_base > 0 && impl.active_write_bytes == 0,
                     "active reclaim freed flushed prefix and cleared counter");
    mosa_test::check(machine->query("close(ar_s).").kind == mosa::StopKind::Success, "active reclaim close");
    std::filesystem::remove(path, ec);
  }
}

// Wave 3 再レビュー 3: デバッガ g コマンド（write_goals）はスタック全体の累積バイト上限を超えたら停止する。
void check_debugger_goals_command_budget() {
  const std::string program =
      "dag16(0, a).\n"
      "dag16(N, g(T,T,T,T,T,T,T,T,T,T,T,T,T,T,T,T)) :- N > 0, M is N - 1, dag16(M, T).\n"
      "hit(_).\n"
      "rec(0, T) :- hit(T).\n"
      "rec(N, T) :- N > 0, M is N - 1, rec(M, T), hit(a).\n";
  constexpr std::size_t kLimit256KiB = std::size_t{1} << 15;
  auto machine = mosa::Machine::create(kLimit256KiB);
  mosa_test::check(machine->load_program(program).ok, "debugger g budget program loads");
  auto& impl = mosa::engine_impl(*machine);
  std::string output;
  bool record = true;
  int calls = 0;
  int stop_at = 4;
  mosa::DebugConsole console;
  console.write = [&output, &record](std::string_view text) {
    if (record) output.append(text);
  };
  console.read_line = [&calls, &stop_at](std::string& line) {
    ++calls;
    if (calls < stop_at) line = "l";
    else if (calls == stop_at) line = "g";
    else line = "n";
    return true;
  };
  impl.debug.console = std::move(console);
  mosa_test::check(machine->query("spy(rec/2), debug, rec(3, ok).").kind == mosa::StopKind::Success,
                   "debugger g succeeds on small stack");
  mosa_test::check(output.find("rec(3,ok)") != std::string::npos, "debugger g printed small ancestor frame");
  record = false;
  calls = 0;
  stop_at = 4;
  check_hits_heap_limit_query(*machine, "spy(rec/2), debug, dag16(4, T), rec(3, T).",
                              "debugger g cumulative budget stops");
}

}  // namespace

int main() {
  check_max_bytes_unit();
  check_dag_budget_stops();
  check_reclaim_on_budget_pressure();
  check_write_overwrite_at_zero_budget();
  check_portray_wrap_behavior();
  check_same_term_var_names(2, "linear");
  check_same_term_var_names(40, "indexed");
  check_term_to_atom_trailing_backslash();
  check_zero_byte_dag_and_collect();
  check_session_and_debugger_dag_limits();
  check_portray_halt_limit_clears_halt_now();
  check_zero_byte_shared_not_false_limited();
  check_nested_portray_active_write_budget();
  check_debugger_goals_command_budget();
  return mosa_test::failures();
}
