// Logtalk のスイートの判定器は、落ちるべき試験を不合格にし、プロセスごと落ちない（レビュー 2026-11-20 の W1）。
// 1 件ごとに 1 ファイルのスイートを tests/tmp/suite-judge に書いて run_iso_suite で流し、報告の不合格の行を見る。
// C-04: 誤りを期待する試験で forall/2 の生成側が halt すると、例外の項の無い Stop を読んでプロセスが落ちた。
// H-36: halt と、選択点の後でスクラッチの機械に回したゴールの例外と halt が失敗と数えられ、false と all が通った。
// H-37: assertion のある本体では、ball/1 が正しく投げても通らず、成功した本体が ball/1 と error/1 で通った。
// H-38: true(Assertion) の本体の最上位の ; が切りの外に出て、表明が失敗すると本体の次の解で通った。
// M-49: ランナー目標の無い ; が Disj になって右の枝へ戻らず、やり直しは query を開いていない連言も行った。
// M-51: 判定器の比べ方。variant の印が本物の '$n'(0) と重なり、包摂は具体の側の変数を束縛し、+(1) を 1 に畳み、
// スクラッチは既定の旗で始め、表明の中のふつうのゴールを偽にし、循環するリストの =~= が止まらなかった。

#include "harness.hpp"
#include "mosa/suite.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

namespace {

bool write_text(const std::filesystem::path& path, std::string_view text) {
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  if (error) return false;
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(text.data(), static_cast<std::streamsize>(text.size()));
  return static_cast<bool>(output);
}

std::string read_text(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

// 報告の「不合格:」から「別欄:」までの行。別欄の行を不合格と取り違えない。
std::string failed_lines(std::string_view report) {
  const auto begin = report.find("不合格:\n");
  if (begin == std::string_view::npos) return {};
  const auto start = begin + std::string_view{"不合格:\n"}.size();
  const auto stop = report.find("別欄:", start);
  return std::string{report.substr(start, stop == std::string_view::npos ? std::string_view::npos : stop - start)};
}

struct Fixture {
  std::filesystem::path path;
  explicit Fixture(std::filesystem::path root) : path(std::move(root)) {
    std::error_code error;
    std::filesystem::remove_all(path, error);
  }
  Fixture(const Fixture&) = delete;
  Fixture& operator=(const Fixture&) = delete;
  ~Fixture() {
    std::error_code error;
    std::filesystem::remove_all(path, error);
  }
};

// 不合格の行は「ファイル 名前 期待 実際」。実際まで見るので、別の理由で落ちたのとも区別できる。
struct Case {
  std::string_view name;
  std::string_view clauses;
  std::string_view failed;
};

std::filesystem::path write_suite(const std::filesystem::path& root, const std::string& name, std::string_view clauses) {
  const auto suite = root / name;
  const std::string text = ":- object(tests, extends(lgtunit)).\n" + std::string{clauses} + "\n:- end_object.\n";
  mosa_test::check(write_text(suite / "logtalk" / "prolog" / "predicates" / "atom_1" / "tests.lgt", text),
                   name + ": write the suite");
  return suite;
}

void check_fails(const std::filesystem::path& root, const Case& item) {
  const std::string name{item.name};
  const auto suite = write_suite(root, name, item.clauses);
  const auto report = root / (name + "-report.md");
  const int code = mosa::run_iso_suite(suite.string(), report.string());
  const std::string body = read_text(report);
  mosa_test::check(code == 1, name + ": the suite fails");
  const std::string line = "predicates/atom_1/tests.lgt " + std::string{item.failed} + "\n";
  mosa_test::check(failed_lines(body).find(line) != std::string::npos, name + ": " + line + " in\n" + body);
}

void check_passes(const std::filesystem::path& root, std::string_view name_view, std::string_view clauses) {
  const std::string name{name_view};
  const auto suite = write_suite(root, name, clauses);
  const auto report = root / (name + "-report.md");
  const int code = mosa::run_iso_suite(suite.string(), report.string());
  const std::string body = read_text(report);
  mosa_test::check(code == 0 && failed_lines(body).empty(), name + ": the suite passes\n" + body);
}

void check_halt_in_forall(const std::filesystem::path& root) {
  const std::array<Case, 3> cases{{
      {"c04_error", "\ttest(c04_error, error(instantiation_error)) :- forall(halt(0), true).",
       "c04_error error(instantiation_error) halt(0)"},
      {"c04_errors", "\ttest(c04_errors, errors([instantiation_error, type_error(_, _)])) :- forall(halt(3), true).",
       "c04_errors errors([instantiation_error,type_error(_,_)]) halt(3)"},
      {"c04_false", "\ttest(c04_false, false) :- forall(halt(0), true).", "c04_false false halt(0)"},
  }};
  for (const Case& item : cases) check_fails(root, item);
}

// assertion があると本体はランナーの道を通る。member/2 の後は選択点が残り、後のゴールはスクラッチの機械で動く。
// gen/1 の 2 つ目の節は、X == 2 が失敗した後のやり直しで halt する。
void check_stops_are_not_failures(const std::filesystem::path& root) {
  const std::array<Case, 6> cases{{
      {"h36_halt_false", "\ttest(h36_halt_false, false) :- assertion(true), halt(0).", "h36_halt_false false halt(0)"},
      {"h36_halt_all", "\ttest(h36_halt_all, all(true)) :- assertion(true), halt(0).",
       "h36_halt_all all(true) halt(0)"},
      {"h36_live_throw", "\ttest(h36_live_throw, false) :- member(_X, [1, 2]), assertion(true), throw(x).",
       "h36_live_throw false x"},
      {"h36_live_throw_all", "\ttest(h36_live_throw_all, all(true)) :- member(_X, [1, 2]), assertion(true), throw(x).",
       "h36_live_throw_all all(true) x"},
      {"h36_live_halt", "\ttest(h36_live_halt, false) :- member(_X, [1, 2]), assertion(true), halt(0).",
       "h36_live_halt false halt(0)"},
      {"h36_retry_halt", "\tgen(1).\n\tgen(_) :- halt(0).\n\ttest(h36_retry_halt, false) :- gen(X), assertion(true), X == 2.",
       "h36_retry_halt false halt(0)"},
  }};
  for (const Case& item : cases) check_fails(root, item);
  // スクラッチの機械の誤りの項は、元の機械で読み直して期待の誤りと比べる。前は失敗と数えて不合格だった。
  check_passes(root, "h36_live_error",
               "\ttest(h36_live_error, error(type_error(atom, f(x)))) :- member(_X, [1, 2]), assertion(true), "
               "atom_length(f(x), _).");
}

// 本体が成功したら、期待の項をゴールとして走らせない。期待どおりに投げなかったので、実際は true である。
// ball/1 は投げられた項そのものを包摂で比べる。halt には投げられた項が無いので、読まずに halt(0) と書く。
void check_thrown_outcomes(const std::filesystem::path& root) {
  const std::array<Case, 5> cases{{
      {"h37_ball_true", "\ttest(h37_ball_true, ball(true)) :- assertion(true).", "h37_ball_true ball(true) true"},
      {"h37_error_true", "\ttest(h37_error_true, error(true)) :- assertion(true).", "h37_error_true error(true) true"},
      {"h37_errors_true", "\ttest(h37_errors_true, errors([true])) :- assertion(true).",
       "h37_errors_true errors([true]) true"},
      {"h37_ball_wrong", "\ttest(h37_ball_wrong, ball(y)) :- assertion(true), throw(x).", "h37_ball_wrong ball(y) x"},
      {"h37_ball_halt", "\ttest(h37_ball_halt, ball(_)) :- assertion(true), halt(0).", "h37_ball_halt ball(_) halt(0)"},
  }};
  for (const Case& item : cases) check_fails(root, item);
  check_passes(root, "h37_ball", "\ttest(h37_ball, ball(x)) :- assertion(true), throw(x).");
  check_passes(root, "h37_ball_pattern", "\ttest(h37_ball_pattern, ball(f(_))) :- assertion(true), throw(f(1)).");
  // member/2 の選択点の後なので、球はスクラッチの機械で投げられ、字面で元の機械に読み直してから比べる。
  check_passes(root, "h37_live_ball", "\ttest(h37_live_ball, ball(x)) :- member(_X, [1, 2]), assertion(true), throw(x).");
}

// 平たい道の true(Assertion) は、本体の最初の解だけで表明を見る。最上位の ; も、その切りの内に入れる。
void check_first_solution_only(const std::filesystem::path& root) {
  check_fails(root, {"h38_disjunction", "\ttest(h38_disjunction, true(X == 1)) :- X = 2 ; X = 1.",
                     "h38_disjunction true(X==1) fail"});
  check_passes(root, "h38_first", "\ttest(h38_first, true(X == 2)) :- X = 2 ; X = 1.");
  check_passes(root, "h38_conjunction", "\ttest(h38_conjunction, true(Y == 3)) :- X = 1, Y is X + 2.");
}

// 選言とやり直しは Prolog の意味のとおり。forall/2 の生成側の ; も、右の枝の解まで並べる。
void check_disjunctions(const std::filesystem::path& root) {
  check_passes(root, "m49_forall", "\ttest(m49_forall, true) :- forall((X = 1 ; X = 2), integer(X)).");
  check_passes(root, "m49_forall_atom", "\ttest(m49_forall_atom, false) :- forall((X = 1 ; X = 2), atom(X)).");
  check_passes(root, "m49_retry", "\ttest(m49_retry, true) :- (X = 1 ; X = 2), assertion(true), X == 2.");
  // ランナー目標を含む左の枝が成功しても、後ろが失敗すれば右の枝へ戻る。
  check_passes(root, "m49_runner_disj", "\ttest(m49_runner_disj, true) :- (X = 1, assertion(true) ; X = 2), X == 2.");
  // やり直した解で束縛の写しも替わるので、後ろのゴールが最初の解の X を読まない。
  check_passes(root, "m49_saved",
               "\ttest(m49_saved, true(Y == 2)) :- (X = 1 ; X = 2), assertion(true), X == 2, Y = X.");
  const std::array<Case, 6> cases{{
      {"m49_forall_false", "\ttest(m49_forall_false, false) :- forall((X = 1 ; X = 2), integer(X)).",
       "m49_forall_false false true"},
      {"m49_retry_false", "\ttest(m49_retry_false, false) :- (X = 1 ; X = 2), assertion(true), X == 2.",
       "m49_retry_false false true"},
      {"m49_runner_disj_false", "\ttest(m49_runner_disj_false, false) :- (X = 1, assertion(true) ; X = 2), X == 2.",
       "m49_runner_disj_false false true"},
      // 前の query を開いた連言がやり直すので、間の assertion も次の解で動かし直して落ちる。
      {"m49_reassert", "\ttest(m49_reassert, true) :- (X = 1 ; X = 2), assertion(X == 1), X == 2.",
       "m49_reassert true assertion"},
      // 左に入れ子の連言でも、query を開いた連言がやり直す。
      {"m49_nested_reassert", "\ttest(m49_nested_reassert, true) :- (member(X, [1, 2]), assertion(X == 1)), X == 2.",
       "m49_nested_reassert true assertion"},
      // ランナー目標を含む生成側は並べられない。失敗と数えると false の試験が通るので、unsupported で落とす。
      {"m49_generator", "\ttest(m49_generator, false) :- forall((X = 1, assertion(true)), integer(X)).",
       "m49_generator false unsupported"},
  }};
  for (const Case& item : cases) check_fails(root, item);
}

// 3 枝以上の選言と入れ子の選言も、後ろが失敗すれば残りの枝をすべて試す（レビュー R-M12）。前は右の (B ; C) と左の
// (A ; B) の中の選言で、後ろの失敗の後に枝へ戻らなかった。
void check_nested_disjunctions(const std::filesystem::path& root) {
  check_passes(root, "rm12_right", "\ttest(rm12_right, true) :- (X = 1 ; assertion(true), X = 2 ; X = 3), X == 3.");
  check_passes(root, "rm12_left", "\ttest(rm12_left, true) :- ((X = 1 ; assertion(true), X = 2) ; X = 3), X == 2.");
  check_fails(root, {"rm12_false", "\ttest(rm12_false, false) :- (X = 1 ; assertion(true), X = 2 ; X = 3), X == 3.",
                     "rm12_false false true"});
}

// forall/2 の行動が表明で落ちても（Abort）、選言の else は forall の前の束縛で動く（レビュー R-M13）。前は生成側の
// 束縛と開いた query を残したので、else の Y = 2 がスクラッチで動いて束縛を失い、生成側の X = 1 が判定へ漏れた。
void check_forall_abort(const std::filesystem::path& root) {
  check_passes(root, "rm13_keeps", "\ttest(rm13_keeps, true(Y == 2)) :- (forall(X = 1, assertion(X == 2)) ; Y = 2).");
  check_fails(root, {"rm13_leak", "\ttest(rm13_leak, true(X == 1)) :- (forall(X = 1, assertion(X == 2)) ; true).",
                     "rm13_leak true(X==1) fail"});
  check_fails(root, {"rm13_no_leak", "\ttest(rm13_no_leak, true(X == 1)) :- (forall(X = 1, X == 2) ; true).",
                     "rm13_no_leak true(X==1) fail"});
}

void check_comparisons(const std::filesystem::path& root) {
  check_passes(root, "cyclic_shape", "\ttest(cyclic_shape, true(X == Y)) :- X = f(X), Y = f(f(Y)).");
  check_passes(root, "cyclic_subsumes", "\ttest(cyclic_subsumes, subsumes(X,Y)) :- X = [A|X], Y = [1|Y].");
  check_passes(root, "m51_variant_ok", "\ttest(m51_variant_ok, variant(f(_X, _Y), f(_A, _B))) :- true.");
  check_passes(root, "m51_subsumes_ok", "\ttest(m51_subsumes_ok, subsumes(f(_), f(a))) :- true.");
  check_passes(root, "m51_minus", "\ttest(m51_minus, error(type_error(integer, -1))) :- throw(error(type_error(integer, -1), _)).");
  check_passes(root, "m51_mixed", "\ttest(m51_mixed, true((X == 1, atom(a), variant(X, 1)))) :- X = 1.");
  check_passes(root, "m51_cyclic",
               "\t:- uses(lgtunit, [op(700, xfx, =~=)]).\n\ttest(m51_cyclic, true(L =~= L)) :- L = [1|L].");
  const std::array<Case, 6> cases{{
      {"m51_variant", "\ttest(m51_variant, variant(f(_X), f('$n'(0)))) :- true.", "m51_variant variant(f(_X),f('$n'(0))) fail"},
      {"m51_variant_shared", "\ttest(m51_variant_shared, variant(f(X, X), f(_A, _B))) :- true.",
       "m51_variant_shared variant(f(X,X),f(_A,_B)) fail"},
      // 8.2.4 の subsumes_term/2 は具体の側の変数を束縛しない。
      {"m51_occurs", "\ttest(m51_occurs, subsumes(X, f(X))) :- true.", "m51_occurs subsumes(X,f(X)) fail"},
      {"m51_swap", "\ttest(m51_swap, subsumes(f(X, Y), f(Y, X))) :- true.", "m51_swap subsumes(f(X,Y),f(Y,X)) fail"},
      {"m51_plus", "\ttest(m51_plus, error(type_error(integer, +(1)))) :- throw(error(type_error(integer, 1), _)).",
       "m51_plus error(type_error(integer,+1)) type_error(integer,1)"},
      {"m51_flags", "\ttest(m51_flags, all(current_prolog_flag(unknown, error))) :- set_prolog_flag(unknown, fail).",
       "m51_flags all(current_prolog_flag(unknown,error)) fail"},
  }};
  for (const Case& item : cases) check_fails(root, item);
}

// ランナー目標の後の問いは、前の問いの束縛を字面で貼って流す。その後の判定と、解を開いたままの問いも前の束縛を
// 見る（レビュー R-L19）。前は後の問いの束縛だけを残し、X = 1 の X が後の variant/2 と == から消えた。
void check_bindings_after_runner(const std::filesystem::path& root) {
  check_passes(root, "rl19_check", "\ttest(rl19_check, true) :- X = 1, assertion(true), Y = 2, variant(X, 1), Y == 2.");
  check_passes(root, "rl19_assert",
               "\ttest(rl19_assert, true) :- X = 1, assertion(true), member(_, [a, b]), assertion(X == 1).");
  check_passes(root, "rl19_live",
               "\ttest(rl19_live, true) :- X = 1, assertion(true), member(_, [a, b]), assertion(true), X == 1.");
  check_fails(root, {"rl19_false", "\ttest(rl19_false, false) :- X = 1, assertion(true), Y = 2, variant(X, 1), Y == 2.",
                     "rl19_false false true"});
}

// 書ける旗はスクラッチの機械にも写す（レビュー R-M16）。前は char_conversion、message_language、trace_gc を写さず、
// 既定の値で判定した。message_language は既定が環境で変わるので、ja と en の両方を見る。
void check_scratch_flags(const std::filesystem::path& root) {
  check_fails(root, {"rm16_char_conv",
                     "\ttest(rm16_char_conv, all(current_prolog_flag(char_conversion, off))) :- "
                     "set_prolog_flag(char_conversion, on).",
                     "rm16_char_conv all(current_prolog_flag(char_conversion,off)) fail"});
  check_passes(root, "rm16_lang_ja",
               "\ttest(rm16_lang_ja, all(current_prolog_flag(message_language, ja))) :- "
               "set_prolog_flag(message_language, ja).");
  check_passes(root, "rm16_lang_en",
               "\ttest(rm16_lang_en, all(current_prolog_flag(message_language, en))) :- "
               "set_prolog_flag(message_language, en).");
  check_passes(root, "rm16_trace_gc",
               "\ttest(rm16_trace_gc, all(current_prolog_flag(trace_gc, true))) :- set_prolog_flag(trace_gc, true).");
}

// 解決済みの選言（; や *->）で出た assertion/2 の注記が、後続の失敗した assertion/1 の報告に漏れない（BUG-12C）。
void check_stale_assert_note(const std::filesystem::path& root) {
  const std::array<Case, 6> cases{{
      {"stale_note_disj",
       "\ttest(stale_note_disj, true) :- (assertion(old_note, fail) ; true), (fail ; assertion(fail)).",
       "stale_note_disj true assertion"},
      {"stale_note_soft",
       "\ttest(stale_note_soft, true) :- (assertion(old_note, fail) -> true ; true), (fail ; assertion(fail)).",
       "stale_note_soft true assertion"},
      {"stale_note_after_disj_then",
       "\ttest(stale_note_after_disj_then, true) :- ((assertion(old_note, fail) ; true), true), (fail ; assertion(fail)).",
       "stale_note_after_disj_then true assertion"},
      {"keep_left_note_on_abort",
       "\ttest(keep_left_note_on_abort, true) :- (assertion(left_note, fail) ; assertion(fail)).",
       "keep_left_note_on_abort true left_note"},
      {"keep_left_note_on_fail",
       "\ttest(keep_left_note_on_fail, true) :- (assertion(left_note, fail) ; fail).",
       "keep_left_note_on_fail true left_note"},
      {"keep_disj_then_left_note",
       "\ttest(keep_disj_then_left_note, true) :- (assertion(left_note, fail) ; fail), true.",
       "keep_disj_then_left_note true left_note"},
  }};
  for (const Case& item : cases) check_fails(root, item);
}

// BUG-12C: 長いリストと深い連言・入れ子リストでも lgt_* 経路が壊れずに全件通過する。
void check_deep_terms(const std::filesystem::path& root) {
  std::string list20k = "1";
  for (int i = 1; i < 20000; ++i) list20k += ",1";
  std::string rconj10k = "true";
  for (int i = 1; i < 10000; ++i) rconj10k += ",true";
  std::string lconj10k = std::string(9999, '(') + "true";
  for (int i = 1; i < 10000; ++i) lconj10k += ",true)";
  std::string nest5k = std::string(5000, '[') + "1.0" + std::string(5000, ']');
  std::string aconj = "assertion(true)";
  std::string disj = "fail";
  std::string if_chain = "true";
  std::string if_else_open;
  std::string if_else_close;
  for (int i = 1; i < 500; ++i) {
    aconj += ",assertion(true)";
    disj = "fail;" + disj;
    if_chain = "true->" + if_chain;
    if_else_open += "(true->";
    if_else_close += ";fail)";
  }
  const std::string if_else_chain = if_else_open + "assertion(true)" + if_else_close;
  std::string clauses =
      "\tbig_data([" + list20k + "]).\n"
      "\ttest(deep_load_list, true) :- big_data(L), length(L, 20000), {user::true}.\n"
      "\ttest(deep_copy_list, true) :- member(_M, [1, 2]), L = [" + list20k +
      "], assertion(true), L == [" + list20k + "].\n"
      "\ttest(deep_error_list, error(my_err([" + list20k + "]))) :- assertion(true), throw(error(my_err([" + list20k +
      "]), _)).\n"
      "\ttest(deep_right_conj, true) :- (" + rconj10k + "), {user::true}, assertion(true).\n"
      "\ttest(deep_left_conj, true) :- (" + lconj10k + "), assertion(true).\n"
      "\ttest(deep_check, true((" + rconj10k + ", X == 1))) :- X = 1.\n"
      "\ttest(deep_check_if, true((" + if_chain + "->assertion(true)))) :- true.\n"
      "\ttest(deep_check_if_else, true(" + if_else_chain + ")) :- true.\n"
      "\ttest(deep_cond, true, [condition((" + rconj10k + ", predicate_property(atom(_), built_in)))]) :- true.\n"
      "\t:- uses(lgtunit, [op(700, xfx, =~=)]).\n"
      "\ttest(deep_approx, true(L =~= L)) :- L = " + nest5k + ".\n"
      "\ttest(deep_assert_conj, true) :- " + aconj + ".\n"
      "\ttest(deep_assert_disj, true) :- " + disj + ";assertion(true).\n"
      "\ttest(deep_assert_if, true) :- " + if_chain + "->assertion(true).\n";
  check_passes(root, "deep_terms", clauses);
}

}  // namespace

int main() {
  const std::filesystem::path root = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "suite-judge";
  {
    Fixture fixture(root);
    check_halt_in_forall(root);
    check_stops_are_not_failures(root);
    check_thrown_outcomes(root);
    check_first_solution_only(root);
    check_disjunctions(root);
    check_nested_disjunctions(root);
    check_forall_abort(root);
    check_comparisons(root);
    check_scratch_flags(root);
    check_bindings_after_runner(root);
    check_stale_assert_note(root);
    check_deep_terms(root);
  }
  return mosa_test::failures();
}
