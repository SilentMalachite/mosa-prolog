// 計画 Task 11。差分テストの原文の組み立てと、1 ファイルの実行。
// tests/pl: 原文は元のバイト列に節 '$mosa_diff_goal'(K, 名前のある変数...) :- ゴール. を足した物。test/3 の事実は
// mosatest と同じ横取り（hook_test_facts）で両方の側とも節にしない。ゴールは suite.cpp と同じ read_test_file で取る。
// .lgt: 原文は実行器が load_program に渡す物（lgt_selected_text）に、判定器を通らない case の節を足した物。
// 節の本体は演算子に頼らず書くので、読む側の表が op/3 で変わっていても同じ項に戻る。

#include "diff.hpp"

#include "answer_text.hpp"
#include "internal.hpp"
#include "load_api.hpp"
#include "std_capture.hpp"
#include "test_file.hpp"

#include "mosa/char_class.hpp"
#include "mosa/path_text.hpp"
#include "mosa/heap_option.hpp"
#include "mosa/reader.hpp"
#include "mosa/writer.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mosa {
namespace {

constexpr std::string_view kGoal = "'$mosa_diff_goal'";

std::optional<std::string> read_bytes(const std::filesystem::path& file) {
  std::ifstream input(file, std::ios::binary);
  if (!input) return std::nullopt;
  return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// 先頭の試験番号も 1 引数使う。max_arity に収まらないときは変数をリスト 1 つに束ねる。
std::size_t head_arity(std::size_t names) { return names >= std::size_t{kMaxArity} ? 2 : names + 1; }

template <class Name>
std::string head_text(std::size_t index, const std::vector<Name>& names) {
  std::string head = std::string{kGoal} + "(" + std::to_string(index);
  const bool list = names.size() >= std::size_t{kMaxArity};
  for (std::size_t i = 0; i < names.size(); ++i) {
    head += list && i == 0 ? ", [" : ", ";
    head += names[i].name;
  }
  return head + (list ? "])" : ")");
}

struct Clause {
  std::size_t arity = 0;
  std::string text;
};

// char_conversion が有効なとき、追記指令の区切り文字へ写る原像を探す。
std::optional<char> preimage_of(const CharConv& conv, char target) {
  const auto want = static_cast<char32_t>(static_cast<unsigned char>(target));
  if (conv.apply(want) == want) return target;
  if (conv.apply(U'\n') == want) return '\n';
  for (int code = 0x20; code <= 0x7E; ++code) {
    if (conv.apply(static_cast<char32_t>(code)) == want) return static_cast<char>(code);
  }
  return std::nullopt;
}

struct OffDirective {
  std::string lead;
  std::string directive;
  char after_dot = '\n';
};

// char_conversion == on の間に skip_ignorable() で安全に消える原像の配置文字を探す。
std::optional<char> layout_preimage(const CharConv& conv) {
  for (const char candidate : {'\n', ' ', '\t', '\r'}) {
    const auto code = static_cast<char32_t>(static_cast<unsigned char>(candidate));
    if (classify(conv.apply(code)) == CharClass::Layout) return candidate;
  }
  for (int code = 0x20; code <= 0x7E; ++code) {
    if (classify(conv.apply(static_cast<char32_t>(code))) == CharClass::Layout) return static_cast<char>(code);
  }
  return std::nullopt;
}

// off 実行前の end_follows と実行直後の無変換 skip_ignorable() の両方で合法になる終端直後文字を選ぶ。
std::optional<char> dual_after_dot(const CharConv& conv) {
  for (const char candidate : {'\n', ' ', '\t', '\r', '%'}) {
    const char32_t mapped = conv.apply(static_cast<char32_t>(static_cast<unsigned char>(candidate)));
    if (classify(mapped) == CharClass::Layout || mapped == U'%') return candidate;
  }
  return std::nullopt;
}

// 変換後の区切りと終端直後文字がすべて表せる場合だけ char_conversion 解除指令を組み立てる。
std::optional<OffDirective> off_directive_for(const CharConv& conv) {
  if (!conv.enabled) return OffDirective{"\n", "':-'('set_prolog_flag'('char_conversion','off')).\n"};
  const auto lead_ch = layout_preimage(conv);
  const auto quote = preimage_of(conv, '\'');
  const auto lp = preimage_of(conv, '(');
  const auto rp = preimage_of(conv, ')');
  const auto comma = preimage_of(conv, ',');
  const auto dot = preimage_of(conv, '.');
  const auto after_dot = dual_after_dot(conv);
  if (!lead_ch || !quote || !lp || !rp || !comma || !dot || !after_dot) return std::nullopt;
  // quoted_body は raw_ = true で生の '\'' を閉じ引用符として探すため、開き引用符のみ *quote にする。
  std::string out;
  out.push_back(*quote);
  out += ":-'";
  out.push_back(*lp);
  out.push_back(*quote);
  out += "set_prolog_flag'";
  out.push_back(*lp);
  out.push_back(*quote);
  out += "char_conversion'";
  out.push_back(*comma);
  out.push_back(*quote);
  out += "off'";
  out.push_back(*rp);
  out.push_back(*rp);
  out.push_back(*dot);
  out.push_back(*after_dot);
  if (*after_dot != '\n') out.push_back('\n');
  return OffDirective{std::string(1, *lead_ch), std::move(out), *after_dot};
}

// 同じ述語の節は続けて置く。アリティごとの '$mosa_diff_goal' が交ざると、読み込み器が節の離れを誤りにする。
std::string clause_text(std::vector<Clause> clauses, const OffDirective& off, bool conversion) {
  std::stable_sort(clauses.begin(), clauses.end(),
                   [](const Clause& left, const Clause& right) { return left.arity < right.arity; });
  std::string text = off.lead;
  if (!conversion) text += "% mosatest --diff が足した節（計画 Task 11）。手で直さない。\n";
  // 追記した節はすでに文字変換済み。指令名と :- 演算子にも依存しない正規形で書く。
  text += off.directive;
  text += "':-'('set_prolog_flag'('japanese_punctuation','false')).\n";
  for (const Clause& clause : clauses) text += clause.text;
  // char_conversion はファイルを越えて残るので、ゴールが見る値は元に戻す。
  // 復帰指令の終止符直後も変換前・変換後の両方で合法な文字を使い、末尾に生の '\n' を残さない。
  if (conversion) {
    text += "':-'('set_prolog_flag'('char_conversion','on')).";
    text.push_back(off.after_dot);
  }
  return text;
}

std::string with_newline(std::string text) {
  if (!text.empty() && text.back() != '\n') text.push_back('\n');
  return text;
}

WriteOptions canonical_options() {
  WriteOptions options;
  options.ignore_ops = true;
  options.fullwidth = true;
  options.underscore_once = true;
  // 裸の演算子アトム（+ 等）を ':-'(Head, (+)) の被演算子として安全に括弧付けする。
  options.operand_priority = 999;
  return options;
}

// 足した '$mosa_diff_goal' の節は、ファイルの終わりで効いているモジュールに入る。module/2 はファイルの最初の項なので、
// このファイルがモジュールを作ったなら節はそこに入り、user からの問い合わせは両方の側で同じ existence_error になって
// 試験を流さずに一致と数える（レビュー H-42）。ファイルの中で節を user に置く道は無い（SPEC 第 5 節）ので組み立てない。
std::optional<std::string> module_of_file(Machine& machine, const std::filesystem::path& file) {
  const Impl& impl = engine_impl(machine);
  const std::string key = utf8_from_path(canonical_key(file));
  for (const Module& module : impl.modules) {
    if (!module.file.empty() && module.file == key) return std::string{impl.atoms.name(module.name)};
  }
  return std::nullopt;
}

DiffSource pl_source(const std::filesystem::path& file, const std::string& bytes) {
  DiffSource out;
  auto scratch = Machine::create();
  std::vector<Exam> exams;
  try {
    // 指示の出力は捨てる。両方の側が読むときに改めて出る。
    StdCapture quiet;
    if (!read_test_file(*scratch, bytes, utf8_from_path(file.parent_path()), utf8_from_path(file), exams, out.error)) {
      return out;
    }
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    out.error = heap_limit_text(engine_impl(*scratch));
    return out;
  }
  if (const auto module = module_of_file(*scratch, file)) {
    out.error = render_message_fresh(default_message_language(), "diff_module_file", std::array{*module});
    return out;
  }
  const CharConv& conv = engine_impl(*scratch).char_conv;
  const auto off_directive = off_directive_for(conv);
  if (!off_directive) {
    out.source = bytes;
    return out;
  }
  std::vector<Clause> clauses;
  for (std::size_t index = 0; index < exams.size(); ++index) {
    const Exam& exam = exams[index];
    DiffGoal goal{exam.name, exam.goal, head_text(index + 1, exam.names), {}, exam.solutions, exam.enumerate};
    clauses.push_back(Clause{head_arity(exam.names.size()),
                             "':-'(" + goal.query + ", " + exam.canonical + ").\n"});
    out.goals.push_back(std::move(goal));
  }
  out.source = (conv.enabled ? bytes : with_newline(bytes)) + clause_text(std::move(clauses), *off_directive, conv.enabled);
  return out;
}

// 本体の問い合わせの字面を実行器と同じ読み方で読み、節の頭部（名前のある変数）と本体（演算子に頼らない字面）にする。
std::optional<Clause> lgt_clause(Machine& machine, std::size_t index, const std::string& text, std::string& head) {
  Impl& impl = engine_impl(machine);
  Reader reader(text, impl.heap, impl.operators, current_double_quotes(impl), nullptr);
  reader.set_fullwidth(impl.japanese_punct);
  const ReadOutcome outcome = reader.next();
  if (!outcome.term) return std::nullopt;
  head = head_text(index, outcome.term->names);
  const std::string body = write_term(impl.heap, impl.operators, outcome.term->term, canonical_options(), outcome.term->names);
  return Clause{head_arity(outcome.term->names.size()), "':-'(" + head + ", " + body + ").\n"};
}

void lgt_case(Machine& machine, LgtCase& item, std::size_t index, DiffSource& out, std::vector<Clause>& clauses) {
  DiffGoal goal{item.name, item.body, {}, {}, 1};
  const LgtWant want = classify_lgt_outcome(machine, item.outcome);
  if (want.kind == LgtKind::Other) {
    goal.shape = "unsupported";
  } else if (lgt_routes_to_judge(machine, item.body, want) || !item.setup.empty()) {
    // setup(Goal) の束縛は流すときに本体へ貼るので、前もって節にできない（レビュー M-50）。
    goal.shape = "judge";
  } else if (auto clause = lgt_clause(machine, index, lgt_goal_text(item, want), goal.query)) {
    clauses.push_back(std::move(*clause));
    item.diff_goal = goal.query;
  } else {
    goal.query.clear();
    goal.shape = "unreadable";
  }
  out.goals.push_back(std::move(goal));
}

DiffSource lgt_source(const std::string& bytes) {
  DiffSource out;
  out.lgt = true;
  out.file = read_lgt_file(bytes);
  if (!out.file.error.empty()) {
    out.error = out.file.error;
    return out;
  }
  auto scratch = Machine::create();
  std::vector<int> chosen;
  std::vector<Clause> clauses;
  try {
    StdCapture quiet;
    // 門が決まらないファイルは実行器がどの case も aborted にする。足す節は無く、両方の側が同じに空振りする。
    if (!lgt_choose_gates(*scratch, out.file, chosen)) return out;
    out.source = lgt_selected_text(out.file, chosen);
    // 読めない原文（古い形の succeeds/1 の節が離れているファイルなど）は両方の側が同じに読めない。
    // 節を足しても意味が無いので、読み込みの失敗の字面だけを比べる。
    if (!scratch->load_program(out.source).ok) {
      // halt で止まった原文は読めない原文ではない。両方の側の同じ空振りを一致と数えず、組み立てられない理由にする。
      out.error = halt_reason(*scratch);
      if (out.error.empty()) out.loads = false;
      return out;
    }
    install_lgt_ops(*scratch, out.file.operators, chosen);
    for (std::size_t index = 0; index < out.file.cases.size(); ++index) {
      LgtCase& item = out.file.cases[index];
      if (!lgt_guard_holds(item.guard, chosen) || item.outside) continue;
      lgt_case(*scratch, item, index + 1, out, clauses);
    }
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    out.error = "heap_limit";
    return out;
  }
  const CharConv& conv = engine_impl(*scratch).char_conv;
  const auto off_directive = off_directive_for(conv);
  if (!off_directive) {
    for (DiffGoal& goal : out.goals) goal.query.clear();
    for (LgtCase& item : out.file.cases) item.diff_goal.clear();
    return out;
  }
  out.source =
      (conv.enabled ? std::move(out.source) : with_newline(std::move(out.source))) +
      clause_text(std::move(clauses), *off_directive, conv.enabled);
  return out;
}

// 答えは束縛を 1 つの項 '$a'(V1, ..., Vn)（問い合わせの変数の順）にまとめ、問い合わせの変数の名前を使わずに書く。
// 生成コードは頭部の変数を問い合わせのセルに直に結ぶが、IR は節の新しいセルを間に置くので、名前で書くと束縛の中の
// 問い合わせの変数（L = [a,b|L] と [a,b|_]、t(X,W,Y) と t(_G1,_G2,_G1)）の見え方がセルの同一性で変わる。1 回の書き出し
// の中では名前の無い変数が最初の出現の順の _G<n> になるので、束縛どうしの共有（f(A), g(A)）と束縛の無い変数の別名
// （X = Y）は残り、同じ代入なら同じ字面になる（ADR 0009 の Review Focus 1 の結び方の違いを隠さない）。
// 字面は write_term ではなく answer_text（深い項でも C++ のスタックを使わない。answer_text.hpp の注）。
std::string render(Machine& machine, const Stop& stop) {
  if (stop.kind == StopKind::Halt) return "halt(" + std::to_string(stop.halt_code) + ")";
  // mosatest にはデバッガの口が無いので abort は起きない。起きれば失敗と同じに書く（ADR 0028）。
  if (stop.kind == StopKind::Failure || stop.kind == StopKind::Abort) return "false";
  Impl& impl = engine_impl(machine);
  if (stop.kind == StopKind::Exception) {
    return "exception: " + answer_text(impl.heap, impl.operators, stop.exception);
  }
  if (stop.bindings.empty()) return "true";
  std::string names;
  std::vector<Cell> parts;
  for (const Binding& binding : stop.bindings) {
    names += (names.empty() ? "" : ",") + binding.name;
    parts.push_back(binding.variable);
  }
  // 項はヒープの先に置くだけで、次の next() の巻き戻しが捨てる。
  if (parts.size() > std::size_t{kMaxArity}) {
    Cell list = impl.heap.atom(impl.atoms.intern("[]"));
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) list = impl.heap.list(*it, list);
    return "{" + names + "} = " + answer_text(impl.heap, impl.operators, list);
  }
  const Cell answer = impl.heap.structure(impl.atoms.intern("$a"), parts);
  return "{" + names + "} = " + answer_text(impl.heap, impl.operators, answer);
}

std::string run_goal(Machine& machine, const DiffGoal& goal) {
  StdCapture capture;
  std::string text;
  try {
    const std::string& query = goal.query.empty() ? goal.plain : goal.query;
    Stop stop = query_written(machine, query + full_stop_after(query));
    text = render(machine, stop);
    for (std::size_t index = 1; index < goal.solutions && stop.kind == StopKind::Success; ++index) {
      stop = machine.next();
      text += "\n" + render(machine, stop);
    }
    // solutions([...]) は期待の数の後にもう 1 つ求め、片方だけが余分な解を持つ違いも見せる。
    if (goal.enumerate && stop.kind == StopKind::Success) {
      stop = machine.next();
      text += "\n" + render(machine, stop);
    }
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    text = "resource_limit";
  }
  // halt は次の問い合わせを空振りさせる。lgt の実行器と同じく印を戻す。
  Impl& impl = engine_impl(machine);
  impl.halt_now = false;
  impl.halt_pending = false;
  return text + capture.text();
}

std::vector<DiffLine> pl_results(const std::filesystem::path& file, const DiffSource& source, const TestLoader& loader) {
  auto machine = Machine::create();
  std::vector<DiffLine> lines;
  std::string load;
  {
    StdCapture capture;
    const bool loaded = loader(*machine, file);
    // 横取りは読み込みのため。ゴールが consult するファイルの test/3 は読む側の事実のまま、両方の側で同じに扱う。
    engine_impl(*machine).term_hook = nullptr;
    load = (loaded ? std::string{"ok"} : "failed " + std::string{machine->diagnostic()}) + capture.text();
    if (!loaded) return {DiffLine{"load", load}};
  }
  for (const DiffGoal& goal : source.goals) lines.push_back(DiffLine{goal.name, run_goal(*machine, goal)});
  // 読み込みの出力は最後に置く。ゴールの行の添字が goals と同じになる。
  lines.push_back(DiffLine{"load", load});
  return lines;
}

// 実行器の 1 行は「名前 合否か実際の結果」。名前は空白を含まない。
DiffLine split_label(const std::string& line) {
  const std::size_t space = line.find(' ');
  if (space == std::string::npos) return DiffLine{line, {}};
  return DiffLine{line.substr(0, space), line.substr(space + 1)};
}

std::vector<DiffLine> lgt_results(const std::filesystem::path& file, const std::filesystem::path& dir,
                                  const DiffSource& source, const TestLoader& loader) {
  std::error_code error;
  const auto folder = std::filesystem::relative(file.parent_path(), dir / "logtalk" / "prolog", error);
  bool safe_folder = !error && !folder.empty() && !folder.is_absolute() && folder != ".";
  if (safe_folder) {
    for (const auto& part : folder) {
      if (part == "..") {
        safe_folder = false;
        break;
      }
    }
  }
  const std::string relative_dir = safe_folder ? utf8_from_path(folder) : std::string{};
  std::vector<DiffLine> lines;
  StdCapture capture;
  try {
    const LgtRun run = execute_lgt(source.file, utf8_from_path(file), relative_dir, loader);
    for (const std::string& line : run.results) lines.push_back(split_label(line));
    for (const std::string& line : run.failures) lines.push_back(DiffLine{"failure", line});
    lines.push_back(DiffLine{"summary", "passed " + std::to_string(run.passed) + " failed " + std::to_string(run.failed)});
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    lines.push_back(DiffLine{"summary", "resource_limit"});
  }
  // 実行器は case ごとに出力を捕まえる。ここに残るのは読み込みなどの間の出力で、まとめの行に付ける。
  lines.back().text += capture.text();
  return lines;
}

}  // namespace

std::vector<std::filesystem::path> diff_files(const std::filesystem::path& dir) {
  std::error_code error;
  const std::filesystem::path prolog = dir / "logtalk" / "prolog";
  if (std::filesystem::is_directory(prolog, error) && !error) return lgt_suite_files(prolog);
  if (!std::filesystem::is_directory(dir, error) || error) return {};
  return test_files(dir).value_or(std::vector<std::filesystem::path>{});
}

DiffSource diff_source(const std::filesystem::path& file) {
  const auto bytes = read_bytes(file);
  if (!bytes) {
    DiffSource out;
    const std::array<std::string, 1> args{utf8_from_path(file)};
    out.error = render_message_fresh(default_message_language(), "cannot_open_file", args);
    return out;
  }
  if (file.extension() == ".lgt") return lgt_source(*bytes);
  return pl_source(file, *bytes);
}

void hook_test_facts(Machine& machine, const std::filesystem::path& file) {
  Impl& impl = engine_impl(machine);
  const std::string key = utf8_from_path(canonical_key(file));
  // origin は consult なら渡したままのパス、埋め込みの単位なら正規化したパスなので、正規化して比べる。
  // 正規化はファイルシステムを見るので、test/3 の形だと分かった項にだけ行う。
  impl.term_hook = [&impl, key](const ReadTerm& read, std::string_view at) {
    if (!is_test_fact(impl.heap, read.term)) return false;
    return utf8_from_path(canonical_key(path_from_utf8(at))) == key;
  };
}

std::vector<DiffLine> run_diff_file(const std::filesystem::path& file, const std::filesystem::path& dir,
                                    const DiffSource& source, const TestLoader& loader) {
  if (source.lgt) return lgt_results(file, dir, source, loader);
  return pl_results(file, source, loader);
}

}  // namespace mosa
