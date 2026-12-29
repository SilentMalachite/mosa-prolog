#include "mosa/suite.hpp"
#include "mosa/path_text.hpp"

#include "internal.hpp"
#include "lgt_suite.hpp"
#include "test_file.hpp"
#include "mosa/heap_option.hpp"
#include "mosa/machine.hpp"
#include "mosa/reader.hpp"
#include "mosa/writer.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace mosa {

bool is_test_fact(const Heap& heap, Cell term) {
  term = heap.deref(term);
  return term.tag() == Tag::Str && heap.functor_arity(term) == 3 &&
         heap.atoms().name(heap.functor_atom(term)) == "test";
}

namespace {

std::string written(const Heap& heap, const OperatorTable& ops, Cell term, const std::vector<VarName>& names) {
  return write_term(heap, ops, term, {}, names);
}

// 期待の solutions(L) の L は閉じたリストに限る。前はリストでない尾で止まったので、typo は空のリストに、
// [X = 1|bad] と [X = 1|_] は [X = 1] になって通った（レビュー M-53）。
std::optional<std::vector<Cell>> list_items(const Heap& heap, Cell list) {
  std::vector<Cell> items;
  while (true) {
    list = heap.deref(list);
    if (list.tag() != Tag::Lis) break;
    items.push_back(heap.list_head(list));
    list = heap.list_tail(list);
  }
  if (list.tag() != Tag::Atom || heap.atoms().name(static_cast<std::uint32_t>(list.raw() >> 3)) != "[]") {
    return std::nullopt;
  }
  return items;
}

// ゴールと期待は演算子に頼らず書く。読む側の表が op/3 で変わっていても、同じ項に読み戻せる。
// 1 度だけ出る名前の無い変数は _ にする。_G1 と書くと節の中で 1 度しか出ない名前の付いた変数になる。
WriteOptions canonical_options() {
  WriteOptions options;
  options.ignore_ops = true;
  options.fullwidth = true;
  options.underscore_once = true;
  // 裸の演算子アトム（+ 等）を ':-'(Head, (+)) の被演算子として安全に括弧付けする。
  options.operand_priority = 999;
  return options;
}

Exam make_exam(Machine& machine, Cell term, const std::vector<VarName>& names) {
  const Heap& heap = machine.heap();
  const Cell goal = heap.arg(term, 1);
  const Cell expect = heap.deref(heap.arg(term, 2));
  Exam exam;
  exam.name = written(heap, machine.operators(), heap.arg(term, 0), names);
  // 報告にだけ元の演算子を使い、無名変数は問い合わせと同じく _ で示す。
  WriteOptions display;
  display.underscore_once = true;
  exam.goal = write_term(heap, machine.operators(), goal, display, names);
  exam.expect = write_term(heap, machine.operators(), expect, canonical_options(), names);
  exam.canonical = write_term(heap, machine.operators(), goal, canonical_options(), names);
  // 出現した変数の節点を写すと、期待だけの名前が混ざらず、問い合わせの前に字面を読み直す必要もない。
  exam.saved = export_term(engine_impl(machine), goal, names, exam.names);
  if (expect.tag() == Tag::Str && heap.functor_arity(expect) == 1 &&
      heap.atoms().name(heap.functor_atom(expect)) == "solutions") {
    const auto items = list_items(heap, heap.arg(expect, 0));
    exam.solutions = std::max<std::size_t>(1, items ? items->size() : 0);
    exam.enumerate = true;
  }
  return exam;
}

}  // namespace

bool read_test_file(Machine& machine, std::string_view source, std::string_view directory, std::string_view origin,
                    std::vector<Exam>& exams, std::string& error) {
  Impl& impl = engine_impl(machine);
  struct Unhook {
    Impl& impl;
    ~Unhook() { impl.term_hook = nullptr; }
  } unhook{impl};
  // test/3 だけを横取りし、ほかの項は読み込み器がその場で処理する。include した先の test/3 は節のまま残す。
  impl.term_hook = [&](const ReadTerm& read, std::string_view at) {
    if (at != origin) return false;
    const Cell term = machine.heap().deref(read.term);
    if (!is_test_fact(machine.heap(), term)) return false;
    exams.push_back(make_exam(machine, term, read.names));
    return true;
  };
  if (load_source(impl, source, directory, origin).ok) return true;
  // 試験は読み終わっていないので、halt で止まっても理由を書いて失敗にする。空のままだと mosatest F は「F: 」だけを
  // 書き、--diff は組み立てた扱いで先へ進み、試験を 1 件も流さずに一致と数えた（全体の Muse レビュー）。
  error = halt_reason(machine);
  if (error.empty()) error = std::string{machine.diagnostic()};
  return false;
}

std::string halt_reason(Machine& machine) {
  const Impl& impl = engine_impl(machine);
  if (!impl.halt_now) return {};
  return message_text(impl, "suite_halted", {std::to_string(impl.halt_code)});
}

// 例外の版は読めないフォルダで filesystem_error を投げ、mosatest が落ちる（Muse のレビューの低）。
// 一覧を取れなければ nullopt を返し、呼び手が失敗にする。種類の分からない項目は流せないので飛ばす。
std::optional<std::vector<std::filesystem::path>> test_files(const std::filesystem::path& dir) {
  std::vector<std::filesystem::path> files;
  std::error_code error;
  std::filesystem::directory_iterator at(dir, error);
  for (; !error && at != std::filesystem::directory_iterator{}; at.increment(error)) {
    std::error_code kind;
    if (!at->is_regular_file(kind) || kind) continue;
    const std::filesystem::path& path = at->path();
    if (path.extension() != ".pl") continue;
    files.push_back(path);
  }
  if (error) return std::nullopt;
  std::sort(files.begin(), files.end());
  return files;
}

namespace {

bool atom_named(const Heap& heap, Cell cell, std::string_view name) {
  cell = heap.deref(cell);
  return cell.tag() == Tag::Atom && heap.atoms().name(static_cast<std::uint32_t>(cell.raw() >> 3)) == name;
}

bool numeric_cell(const Heap& heap, Cell cell) {
  cell = heap.deref(cell);
  return is_integer_tag(cell.tag()) || cell.tag() == Tag::Float;
}

// -(-2^63) は Big の 2^63 に、-(2^63) は IntBox の -2^63 になる。int64 では反転できないので BigInt で反転し、
// heap.big の正規形に戻す（ADR 0025）。エラーの項の数と同じ Cell になり、単一化で合う。
Cell negate_number(Machine& machine, Cell cell) {
  Heap& heap = machine.heap();
  cell = heap.deref(cell);
  if (cell.tag() == Tag::Float) return heap.floating(-heap.float_value(cell));
  return heap.big(-heap.big_value(cell));
}

// 期待の `-1` は前置演算子で読まれる。エラーの項は整数なので、数の符号だけ畳む。
Cell fold_minus(Machine& machine, Cell root) {
  Heap& heap = machine.heap();
  // 読んだばかりの期待項には巡回がない。後順で子を先に畳み、その結果を親の引数にする。
  std::vector<std::pair<Cell, bool>> todo{{root, false}};
  std::vector<Cell> values;
  while (!todo.empty()) {
    const auto [term, done] = todo.back();
    todo.pop_back();
    const Cell cell = heap.deref(term);
    if (cell.tag() != Tag::Lis && cell.tag() != Tag::Str) {
      values.push_back(cell);
      continue;
    }
    const bool list = cell.tag() == Tag::Lis;
    const std::size_t arity = list ? 2 : heap.functor_arity(cell);
    if (!done) {
      todo.emplace_back(cell, true);
      if (list) {
        todo.emplace_back(heap.list_tail(cell), false);
        todo.emplace_back(heap.list_head(cell), false);
      } else {
        for (std::size_t i = arity; i > 0; --i) todo.emplace_back(heap.arg(cell, i - 1), false);
      }
      continue;
    }
    const auto args = std::span<const Cell>(values).last(arity);
    Cell result;
    if (list) result = heap.list(args[0], args[1]);
    else if (arity == 1 && machine.atoms().name(heap.functor_atom(cell)) == "-" && numeric_cell(heap, args[0])) {
      result = negate_number(machine, args[0]);
    } else {
      result = heap.structure(heap.functor_atom(cell), args);
    }
    values.resize(values.size() - arity);
    values.push_back(result);
  }
  return values.back();
}

// 期待の Formal が、投げた error(F, _) の F を包摂するか。前は両向きの単一化で、変数や一部が変数の F も合い、
// error/2 でない投げた項は項ごと比べたので、生の type_error(integer, a) も合った（レビュー H-41）。
// Context は比べない（AGENTS.md）。包摂は Logtalk の判定と同じ lgt_subsumes で、束縛を残さない。
bool thrown_formal_matches(const Heap& heap, Cell ball, Cell expected) {
  ball = heap.deref(ball);
  if (ball.tag() != Tag::Str || heap.functor_arity(ball) != 2 || heap.atoms().name(heap.functor_atom(ball)) != "error") {
    return false;
  }
  return lgt_subsumes(heap, expected, heap.arg(ball, 0));
}

// 期待の (Name = Value, ...) から名前と値の組を拾う。値はまだ書かない（freeze_answers が 1 つの番号付けで書く）。
// = でない項は書き損じとして偽を返す。前は黙って捨てたので、(X = 1, Y == 2) は X だけを比べて通った（レビュー M-53）。
bool binding_pairs(const Heap& heap, Cell term, std::vector<std::pair<std::string, Cell>>& pairs,
                   const std::vector<VarName>& names) {
  std::vector<Cell> todo{term};
  while (!todo.empty()) {
    term = heap.deref(todo.back());
    todo.pop_back();
    if (term.tag() != Tag::Str || heap.functor_arity(term) != 2) return false;
    const auto functor = heap.atoms().name(heap.functor_atom(term));
    if (functor == ",") {
      todo.push_back(heap.arg(term, 1));
      todo.push_back(heap.arg(term, 0));
      continue;
    }
    if (functor != "=") return false;
    std::string name;
    const Cell left = heap.arg(term, 0);
    for (const VarName& var : names) {
      if (var.cell.raw() == left.raw() || heap.deref(var.cell).raw() == heap.deref(left).raw()) name = var.name;
    }
    if (name.empty() && left.tag() == Tag::Ref) name = "V";
    pairs.emplace_back(name, heap.arg(term, 1));
  }
  return true;
}

std::vector<VarName> stop_names(const Stop& stop) {
  std::vector<VarName> names;
  for (const Binding& binding : stop.bindings) names.push_back(VarName{binding.name, binding.variable});
  return names;
}

// next はヒープを選択点まで戻す。期待項は query のあとで同じヒープに読むので、組は先に文字列にする。
bool freeze_answers(const Machine& machine, const std::vector<Cell>& items, const std::vector<VarName>& names,
                    std::vector<std::vector<std::pair<std::string, std::string>>>& rows) {
  rows.clear();
  rows.reserve(items.size());
  for (const Cell item : items) {
    std::vector<std::pair<std::string, Cell>> found;
    // 組が無い答えは、切れた項を成功と見なさない。
    if (!binding_pairs(machine.heap(), item, found, names) || found.empty()) return false;
    std::vector<Cell> values;
    values.reserve(found.size());
    for (const auto& pair : found) values.push_back(pair.second);
    // 組ごとに書くと、作る名前が組ごとに _G1 から始まり、別の変数と共有した変数を区別できない（レビュー M22）。
    // saved_matches も同じ順に 1 つの番号付けで書く。
    std::vector<std::string> texts = write_terms(machine.heap(), machine.operators(), values, {}, names);
    std::vector<std::pair<std::string, std::string>> pairs;
    pairs.reserve(found.size());
    for (std::size_t at = 0; at < found.size(); ++at) pairs.emplace_back(found[at].first, std::move(texts[at]));
    rows.push_back(std::move(pairs));
  }
  return true;
}

bool saved_matches(const Machine& machine, const Stop& stop,
                   const std::vector<std::pair<std::string, std::string>>& pairs) {
  std::vector<Cell> values;
  values.reserve(pairs.size());
  for (const auto& pair : pairs) {
    const Binding* found = nullptr;
    for (const Binding& binding : stop.bindings) {
      if (binding.name == pair.first) found = &binding;
    }
    if (found == nullptr) return false;
    values.push_back(machine.heap().deref(found->variable));
  }
  const std::vector<std::string> texts =
      write_terms(machine.heap(), machine.operators(), values, {}, stop_names(stop));
  for (std::size_t at = 0; at < pairs.size(); ++at) {
    if (texts[at] != pairs[at].second) return false;
  }
  return true;
}

bool run_exam(Machine& machine, const Exam& exam) {
  Stop stop = query_exported(machine, exam.saved, exam.names);
  const std::string expect_text = exam.expect + full_stop_after(exam.expect);
  Reader expect_reader(expect_text, machine.heap(), machine.operators());
  const ReadOutcome outcome = expect_reader.next();
  if (!outcome.term) return false;
  const Cell expect = machine.heap().deref(outcome.term->term);
  if (atom_named(machine.heap(), expect, "true")) return stop.kind == StopKind::Success;
  if (atom_named(machine.heap(), expect, "fail")) return stop.kind == StopKind::Failure;
  if (expect.tag() == Tag::Str && machine.atoms().name(machine.heap().functor_atom(expect)) == "error" &&
      machine.heap().functor_arity(expect) == 1) {
    if (stop.kind != StopKind::Exception) return false;
    return thrown_formal_matches(machine.heap(), stop.exception, fold_minus(machine, machine.heap().arg(expect, 0)));
  }
  // error/2 でない投げた項は ball(Ball) で期待する。投げた項そのものを包摂で比べる（レビュー H-41）。
  if (expect.tag() == Tag::Str && machine.atoms().name(machine.heap().functor_atom(expect)) == "ball" &&
      machine.heap().functor_arity(expect) == 1) {
    if (stop.kind != StopKind::Exception) return false;
    return lgt_subsumes(machine.heap(), fold_minus(machine, machine.heap().arg(expect, 0)), stop.exception);
  }
  // solutions も 1 引数だけ。前はアリティを見ず、solutions([X = 1], garbage) の 2 つ目を黙って捨てた（レビュー R-M15）。
  if (expect.tag() == Tag::Str && machine.atoms().name(machine.heap().functor_atom(expect)) == "solutions" &&
      machine.heap().functor_arity(expect) == 1) {
    const auto wanted = list_items(machine.heap(), machine.heap().arg(expect, 0));
    if (!wanted) return false;
    std::vector<std::vector<std::pair<std::string, std::string>>> rows;
    if (!freeze_answers(machine, *wanted, outcome.term->names, rows)) return false;
    Stop current = stop;
    for (std::size_t index = 0; index < rows.size(); ++index) {
      if (index > 0) current = machine.next();
      if (current.kind != StopKind::Success) return false;
      if (!saved_matches(machine, current, rows[index])) return false;
    }
    // 並べた解の後に解が残っていれば一致しない。空のリストはゴールが失敗するときだけ通る。
    const Stop rest = rows.empty() ? stop : machine.next();
    return rest.kind == StopKind::Failure;
  }
  return false;
}

int run_one(const std::filesystem::path& path) try {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    std::cerr << render_message_fresh(default_message_language(), "cannot_open_file", std::array{utf8_from_path(path)})
              << '\n';
    return 1;
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  auto machine = Machine::create();
  std::vector<Exam> exams;
  std::string error;
  const std::string source = buffer.str();
  if (!read_test_file(*machine, source, utf8_from_path(path.parent_path()), utf8_from_path(path), exams, error)) {
    std::cerr << utf8_from_path(path) << ": " << error << '\n';
    return 1;
  }
  // 試験が 0 件なら何も確かめていない。前はそのまま 0 で終え、消えた試験に気づけなかった（全体レビュー推奨3）。
  if (exams.empty()) {
    std::cerr << render_message_fresh(default_message_language(), "suite_no_tests", std::array{utf8_from_path(path)})
              << '\n';
    return 1;
  }
  int failures = 0;
  for (const Exam& exam : exams) {
    try {
      if (run_exam(*machine, exam)) continue;
      std::cerr << utf8_from_path(path) << ": " << exam.goal << '\n';
    } catch (...) {
      if (!is_heap_exhaustion()) throw;
      // 問い合わせ後の期待の照合中に上限に達した場合も、次の試験へ選択点を持ち越さない。
      drop_run(engine_impl(*machine));
      std::cerr << utf8_from_path(path) << ": " << exam.name << ": " << heap_limit_text(engine_impl(*machine)) << '\n';
    }
    ++failures;
  }
  return failures == 0 ? 0 : 1;
} catch (...) {
  if (!is_heap_exhaustion()) throw;
  std::cerr << utf8_from_path(path) << ": "
            << render_message_fresh(default_message_language(), heap_stop_key(), std::array{heap_limit_mib_text(kDefaultHeapMax)})
            << '\n';
  return 1;
}

}  // namespace

int run_suite(std::string_view path) {
  const std::filesystem::path file = path_from_utf8(path);
  std::error_code error;
  if (!std::filesystem::is_directory(file, error)) return run_one(file);
  const auto files = test_files(file);
  if (!files) {
    std::cerr << render_message_fresh(default_message_language(), "cannot_open_file", std::array{utf8_from_path(file)})
              << '\n';
    return 1;
  }
  if (files->empty()) {
    std::cerr << render_message_fresh(default_message_language(), "diff_no_files", std::array{utf8_from_path(file)})
              << '\n';
    return 1;
  }
  // 落ちたファイルで止めない。後ろのファイルの失敗が隠れ、直す前に失敗を見られなくなる。
  int code = 0;
  for (const auto& item : *files) {
    if (run_one(item) != 0) code = 1;
  }
  return code;
}

}
