#include "mosa/roundtrip.hpp"

#include "../machine/internal.hpp"
#include "mosa/heap_option.hpp"
#include "mosa/reader.hpp"
#include "mosa/writer.hpp"

#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa {
namespace {

struct Example {
  std::string id;
  std::string expect;
  bool has_expect = false;
  std::string body;
};

const char* reason_name(SyntaxReason reason) {
  switch (reason) {
    case SyntaxReason::InvalidUtf8: return "InvalidUtf8";
    case SyntaxReason::IllegalCharacter: return "IllegalCharacter";
    case SyntaxReason::UnterminatedQuote: return "UnterminatedQuote";
    case SyntaxReason::UnterminatedComment: return "UnterminatedComment";
    case SyntaxReason::BadEscape: return "BadEscape";
    case SyntaxReason::FloatOverflow: return "FloatOverflow";
    case SyntaxReason::UnexpectedToken: return "UnexpectedToken";
    case SyntaxReason::MaxArity: return "MaxArity";
    case SyntaxReason::IncompleteTerm: return "IncompleteTerm";
  }
  return "error";
}

int fail(const Example& example, std::string_view detail) {
  std::cerr << "mosatest: " << example.id << ": " << detail << '\n';
  return 1;
}

std::vector<Example> split_examples(std::string_view text) {
  std::vector<Example> examples;
  Example current;
  bool open = false;
  std::size_t index = 0;
  while (index < text.size()) {
    std::size_t end = text.find('\n', index);
    const bool last = end == std::string_view::npos;
    if (last) end = text.size();
    std::string_view line = text.substr(index, end - index);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.starts_with("% case: ")) {
      if (open) examples.push_back(std::move(current));
      current = Example{};
      current.id = std::string{line.substr(8)};
      open = true;
    } else if (open && line.starts_with("% expect: ")) {
      current.expect = std::string{line.substr(10)};
      current.has_expect = true;
    } else if (open) {
      current.body.append(line);
      current.body.push_back('\n');
    }
    if (last) break;
    index = end + 1;
  }
  if (open) examples.push_back(std::move(current));
  return examples;
}

bool functor_named(const Heap& heap, Cell cell, std::string_view name, int arity) {
  cell = heap.deref(cell);
  return cell.tag() == Tag::Str && heap.functor_arity(cell) == static_cast<unsigned>(arity) &&
         heap.atoms().name(heap.functor_atom(cell)) == name;
}

std::optional<Specifier> specifier_of(std::string_view name) {
  if (name == "xf") return Specifier::Xf;
  if (name == "yf") return Specifier::Yf;
  if (name == "xfx") return Specifier::Xfx;
  if (name == "xfy") return Specifier::Xfy;
  if (name == "yfx") return Specifier::Yfx;
  if (name == "fx") return Specifier::Fx;
  if (name == "fy") return Specifier::Fy;
  return std::nullopt;
}

int apply_directive(const Example& example, Heap& heap, OperatorTable& operators, Cell term) {
  const Cell directive = heap.deref(heap.arg(term, 0));
  if (!functor_named(heap, directive, "op", 3)) return fail(example, "not op/3");
  const Cell priority = heap.deref(heap.arg(directive, 0));
  const Cell spec = heap.deref(heap.arg(directive, 1));
  const Cell name = heap.deref(heap.arg(directive, 2));
  if (priority.tag() != Tag::Int && priority.tag() != Tag::IntBox) return fail(example, "op priority");
  if (spec.tag() != Tag::Atom) return fail(example, "op args");
  const auto parsed = specifier_of(heap.atoms().name(static_cast<std::uint32_t>(spec.raw() >> 3)));
  if (!parsed) return fail(example, "op specifier");
  // op/3 と同じく 0〜1200 の外は断る（8.14.3）。前は int に切り詰め、4294967496 を 200 と取った（レビュー N-08）。
  const std::int64_t value = heap.integer_value(priority);
  if (value < 0 || value > 1200) return fail(example, "op priority");
  const auto define = [&](Cell item) {
    if (item.tag() != Tag::Atom) return false;
    const auto atom = heap.atoms().name(static_cast<std::uint32_t>(item.raw() >> 3));
    return operators.define(static_cast<int>(value), *parsed, std::string{atom}) == OpResult::Ok;
  };
  if (name.tag() == Tag::Atom) return define(name) ? 0 : fail(example, "op rejected");
  Cell tail = name;
  while (tail.tag() == Tag::Lis) {
    if (!define(heap.deref(heap.list_head(tail)))) return fail(example, "op rejected");
    tail = heap.deref(heap.list_tail(tail));
  }
  return tail.raw() == heap.atom(heap.atoms().intern("[]")).raw() ? 0 : fail(example, "op args");
}

int read_example(const Example& example, Heap& heap, OperatorTable& operators, ReadTerm& term) {
  Reader reader(example.body, heap, operators);
  bool saw_term = false;
  while (true) {
    const ReadOutcome outcome = reader.next();
    if (outcome.failure) {
      return fail(example, reason_name(outcome.failure->reason));
    }
    if (outcome.eof) break;
    const Cell cell = heap.deref(outcome.term->term);
    if (functor_named(heap, cell, ":-", 1)) {
      if (saw_term || apply_directive(example, heap, operators, cell) != 0) return 1;
      continue;
    }
    if (saw_term) return fail(example, "extra term");
    term = *outcome.term;
    saw_term = true;
  }
  if (!saw_term) return fail(example, "missing term");
  return 0;
}

// 書き手は名前の無い変数に _G1 などを付ける（iso-notes 7.10.5 a の決定 B）。読み戻すと名前付きになるので、
// 元の項に無い名前は無名として比べる。元の名前はそのまま書かれるので、名前の付き方の検査は残る。
std::vector<VarName> original_names(const std::vector<VarName>& reread, const std::vector<VarName>& original) {
  std::vector<VarName> kept;
  for (const VarName& var : reread) {
    for (const VarName& source : original) {
      if (source.name == var.name) {
        kept.push_back(var);
        break;
      }
    }
  }
  return kept;
}

int reread(const Example& example, const Heap& heap, const ReadTerm& term, const OperatorTable& operators,
           const std::string& text, bool fullwidth = false) {
  if (example.has_expect && text != example.expect) {
    return fail(example, "expect <" + example.expect + "> got <" + text + ">");
  }
  AtomTable atoms;
  Heap again(atoms);
  OperatorTable copy = operators;
  // 字句解析は文字列を所有しない。一時オブジェクトだと、短い字面は壊れずに見え、長い字面だけ落ちる。
  const std::string source = text + full_stop_after(text);
  Reader reader(source, again, copy);
  reader.set_fullwidth(fullwidth);
  const ReadOutcome outcome = reader.next();
  if (!outcome.term) return fail(example, "reread");
  const ReadOutcome tail = reader.next();
  if (!tail.eof || tail.failure) return fail(example, "reread trailing");
  const auto names = original_names(outcome.term->names, term.names);
  if (!same_term(heap, term.term, term.names, again, outcome.term->term, names)) {
    return fail(example, "mismatch <" + text + ">");
  }
  return 0;
}

int check_example(const Example& example) try {
  AtomTable atoms;
  Heap heap(atoms);
  OperatorTable operators = OperatorTable::iso_core();
  ReadTerm term;
  if (const int code = read_example(example, heap, operators, term)) return code;
  const std::string text = write_term(heap, operators, term.term, WriteOptions{}, term.names);
  return reread(example, heap, term, operators, text);
} catch (...) {
  if (!is_heap_exhaustion()) throw;
  return fail(example, heap_stop_key());
}

// 普通のファイルでは指令も 1 項として検査する。以後の読み方に関わる宣言だけ反映し、ゴールは実行しない。
int reader_directive(const Example& example, Impl& impl, Cell term) {
  if (!functor_named(impl.heap, term, ":-", 1)) return 0;
  const Cell body = impl.heap.deref(impl.heap.arg(term, 0));
  if (functor_named(impl.heap, body, "op", 3)) return apply_directive(example, impl.heap, impl.operators, term);
  if (functor_named(impl.heap, body, "set_prolog_flag", 2)) {
    const Cell flag = impl.heap.deref(impl.heap.arg(body, 0));
    if (flag.tag() != Tag::Atom) return 0;
    const auto name = impl.atoms.name(static_cast<std::uint32_t>(flag.raw() >> 3));
    if (name != "double_quotes" && name != "japanese_punctuation" && name != "char_conversion") return 0;
    if (apply_flag_directive(impl, term) < 0) return fail(example, impl.diagnostic);
  }
  if (apply_char_conv_directive(impl, term) < 0) return fail(example, impl.diagnostic);
  return 0;
}

int check_terms(std::string_view input) {
  auto machine = Machine::create();
  Impl& impl = engine_impl(*machine);
  Reader reader(input, impl.heap, impl.operators, impl.quotes, &impl.char_conv);
  Example example;
  std::size_t count = 0;
  while (true) {
    example.id = "term " + std::to_string(count + 1);
    reader.set_quotes(impl.quotes);
    reader.set_fullwidth(impl.japanese_punct);
    const auto outcome = reader.next();
    if (outcome.failure) return fail(example, reason_name(outcome.failure->reason));
    if (outcome.eof) return count == 0 ? fail(example, "missing term") : 0;
    const ReadTerm& term = *outcome.term;
    WriteOptions options;
    options.fullwidth = impl.japanese_punct;
    const std::string text = write_term(impl.heap, impl.operators, term.term, options, term.names);
    if (reread(example, impl.heap, term, impl.operators, text, options.fullwidth)) return 1;
    if (reader_directive(example, impl, term.term)) return 1;
    impl.heap.truncate(0);
    ++count;
  }
}

}  // namespace

int run_roundtrip(std::string_view text) try {
  const std::vector<Example> examples = split_examples(text);
  if (examples.empty()) return check_terms(text);
  std::vector<std::string> seen;
  int result = 0;
  for (const Example& example : examples) {
    for (const std::string& id : seen) {
      if (id == example.id) {
        std::cerr << "mosatest: " << example.id << ": duplicate\n";
        return 1;
      }
    }
    seen.push_back(example.id);
    if (check_example(example) != 0) result = 1;
  }
  return result;
} catch (...) {
  if (!is_heap_exhaustion()) throw;
  std::cerr << "mosatest: " << heap_stop_key() << '\n';
  return 1;
}

}
