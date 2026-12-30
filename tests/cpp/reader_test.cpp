#include "harness.hpp"
#include "mosa/reader.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace {

struct Fix {
  mosa::AtomTable atoms;
  mosa::Heap heap;
  mosa::OperatorTable ops;

  Fix() : heap(atoms), ops(mosa::OperatorTable::iso_core()) {}

  [[nodiscard]] mosa::ReadOutcome read(std::string_view source,
                                       mosa::DoubleQuotes quotes = mosa::DoubleQuotes::Codes) {
    mosa::Reader reader(source, heap, ops, quotes);
    return reader.next();
  }
};

[[nodiscard]] bool named(const Fix& fix, mosa::Cell cell, std::string_view name) {
  cell = fix.heap.deref(cell);
  if (cell.tag() != mosa::Tag::Atom) return false;
  const auto id = static_cast<std::uint32_t>(cell.raw() >> 3);
  return fix.heap.atoms().name(id) == name;
}

[[nodiscard]] bool functor(const Fix& fix, mosa::Cell cell, std::string_view name, int arity) {
  cell = fix.heap.deref(cell);
  return cell.tag() == mosa::Tag::Str && fix.heap.functor_arity(cell) == static_cast<unsigned>(arity) &&
         fix.heap.atoms().name(fix.heap.functor_atom(cell)) == name;
}

[[nodiscard]] mosa::Cell arg(const Fix& fix, mosa::Cell cell, std::size_t index) {
  return fix.heap.deref(fix.heap.arg(fix.heap.deref(cell), index));
}

void check_term(std::string_view source, bool (*ok)(Fix&, const mosa::ReadTerm&), const char* label) {
  Fix fix;
  const auto outcome = fix.read(source);
  mosa_test::check(outcome.term && !outcome.failure && !outcome.eof && ok(fix, *outcome.term), label);
}

bool foo_ok(Fix& fix, const mosa::ReadTerm& term) { return named(fix, term.term, "foo"); }

// 6.3.4.1: 名前 - の次の数は、空白を挟んでも負の定数。関数表記の -(42) だけが複合項である。
bool negative_ok(Fix& fix, const mosa::ReadTerm& term) {
  const auto body = fix.heap.deref(term.term);
  return body.tag() == mosa::Tag::Int && fix.heap.integer_value(body) == -42;
}

bool minus_ok(Fix& fix, const mosa::ReadTerm& term) {
  const auto body = fix.heap.deref(term.term);
  if (!functor(fix, body, "-", 1)) return false;
  const auto value = arg(fix, body, 0);
  return value.tag() == mosa::Tag::Int && fix.heap.integer_value(value) == 42;
}

bool times_under_plus(Fix& fix, const mosa::ReadTerm& term) {
  return functor(fix, term.term, "+", 2) && named(fix, arg(fix, term.term, 0), "a") &&
         functor(fix, arg(fix, term.term, 1), "*", 2);
}

bool plus_under_times(Fix& fix, const mosa::ReadTerm& term) {
  return functor(fix, term.term, "*", 2) && functor(fix, arg(fix, term.term, 0), "+", 2) &&
         named(fix, arg(fix, term.term, 1), "c");
}

bool left_minus(Fix& fix, const mosa::ReadTerm& term) {
  return functor(fix, term.term, "-", 2) && functor(fix, arg(fix, term.term, 0), "-", 2);
}

bool right_caret(Fix& fix, const mosa::ReadTerm& term) {
  return functor(fix, term.term, "^", 2) && functor(fix, arg(fix, term.term, 1), "^", 2);
}

bool two_args(Fix& fix, const mosa::ReadTerm& term) { return functor(fix, term.term, "f", 2); }

bool comma_arg(Fix& fix, const mosa::ReadTerm& term) {
  return functor(fix, term.term, "f", 1) && functor(fix, arg(fix, term.term, 0), ",", 2);
}

bool not_of_conj(Fix& fix, const mosa::ReadTerm& term) {
  return functor(fix, term.term, "\\+", 1) && functor(fix, arg(fix, term.term, 0), ",", 2);
}

bool not_arity_two(Fix& fix, const mosa::ReadTerm& term) { return functor(fix, term.term, "\\+", 2); }

bool empty_list(Fix& fix, const mosa::ReadTerm& term) {
  const auto cell = fix.heap.deref(term.term);
  return named(fix, cell, "[]") && cell.tag() != mosa::Tag::Lis;
}

bool proper_list(Fix& fix, const mosa::ReadTerm& term) {
  const auto cell = fix.heap.deref(term.term);
  if (cell.tag() != mosa::Tag::Lis) return false;
  const auto tail = fix.heap.deref(fix.heap.list_tail(cell));
  return named(fix, fix.heap.list_head(cell), "a") && tail.tag() == mosa::Tag::Lis &&
         named(fix, fix.heap.list_head(tail), "b") && named(fix, fix.heap.list_tail(tail), "[]");
}

bool list_bar(Fix& fix, const mosa::ReadTerm& term) {
  const auto cell = fix.heap.deref(term.term);
  if (cell.tag() != mosa::Tag::Lis || term.names.size() != 2) return false;
  const auto tail = fix.heap.list_tail(cell);
  return term.names[0].name == "H" && term.names[1].name == "T" && term.names[1].cell.raw() == tail.raw();
}

bool curly_one(Fix& fix, const mosa::ReadTerm& term) {
  return functor(fix, term.term, "{}", 1) && named(fix, arg(fix, term.term, 0), "a");
}

bool curly_atom(Fix& fix, const mosa::ReadTerm& term) { return named(fix, term.term, "{}"); }

bool curly_comma(Fix& fix, const mosa::ReadTerm& term) {
  return functor(fix, term.term, "{}", 1) && functor(fix, arg(fix, term.term, 0), ",", 2);
}

bool shared_var(Fix& fix, const mosa::ReadTerm& term) {
  const auto left = fix.heap.arg(fix.heap.deref(term.term), 0);
  const auto right = fix.heap.arg(fix.heap.deref(term.term), 1);
  return left.raw() == right.raw() && term.names.size() == 1 && term.names[0].name == "X";
}

bool anon_var(Fix& fix, const mosa::ReadTerm& term) {
  const auto left = fix.heap.arg(fix.heap.deref(term.term), 0);
  const auto right = fix.heap.arg(fix.heap.deref(term.term), 1);
  return left.raw() != right.raw() && term.names.empty();
}

bool singleton_b(Fix&, const mosa::ReadTerm& term) {
  return term.singletons.size() == 1 && term.singletons[0].name == "B";
}

bool codes_ab(Fix& fix, const mosa::ReadTerm& term) {
  const auto cell = fix.heap.deref(term.term);
  if (cell.tag() != mosa::Tag::Lis) return false;
  const auto tail = fix.heap.deref(fix.heap.list_tail(cell));
  return fix.heap.integer_value(fix.heap.list_head(cell)) == 97 && tail.tag() == mosa::Tag::Lis &&
         fix.heap.integer_value(fix.heap.list_head(tail)) == 98 && named(fix, fix.heap.list_tail(tail), "[]");
}

void check_shapes() {
  check_term("foo.", foo_ok, "atom");
  check_term("-42.", negative_ok, "negative number");
  check_term("- 42.", negative_ok, "negative number after layout");
  check_term("-(42).", minus_ok, "unary minus");
  check_term("a+b*c.", times_under_plus, "priority times");
  check_term("(a+b)*c.", plus_under_times, "priority plus");
  check_term("a-b-c.", left_minus, "left assoc");
  check_term("a^b^c.", right_caret, "right assoc");
  check_term("f(a, b).", two_args, "arity 2");
  check_term("f((a, b)).", comma_arg, "comma arg");
  check_term("\\+ (true, fail).", not_of_conj, "prefix not");
  check_term("\\+(true, fail).", not_arity_two, "functional not");
}

void check_lists_and_curlies() {
  check_term("[].", empty_list, "empty list");
  check_term("[a, b].", proper_list, "list");
  check_term("[H|T].", list_bar, "list bar");
  check_term("{a}.", curly_one, "curly one");
  check_term("{}.", curly_atom, "empty curly");
  check_term("{a, b}.", curly_comma, "curly comma");
  Fix fix;
  const auto bad = fix.read("[a|b|c].");
  mosa_test::check(bad.failure && bad.failure->reason == mosa::SyntaxReason::UnexpectedToken && !bad.term,
                   "second bar");
}

void check_variables() {
  check_term("f(X, X).", shared_var, "shared var");
  check_term("f(_, _).", anon_var, "anon vars");
  check_term("f(A, A, B).", singleton_b, "singleton");
}

void check_quotes_and_eof() {
  check_term("\"ab\".", codes_ab, "codes");
  Fix chars;
  const auto as_chars = chars.read("\"ab\".", mosa::DoubleQuotes::Chars);
  const auto cell = chars.heap.deref(as_chars.term->term);
  const auto tail = chars.heap.deref(chars.heap.list_tail(cell));
  mosa_test::check(as_chars.term && cell.tag() == mosa::Tag::Lis && named(chars, chars.heap.list_head(cell), "a") &&
                       named(chars, chars.heap.list_head(tail), "b"),
                   "chars");
  Fix atom;
  const auto as_atom = atom.read("\"ab\".", mosa::DoubleQuotes::Atom);
  mosa_test::check(as_atom.term && named(atom, as_atom.term->term, "ab"), "atom quotes");
  Fix empty_codes;
  mosa_test::check(named(empty_codes, empty_codes.read("\"\".").term->term, "[]"), "empty codes");
  Fix empty_atom;
  const auto blank = empty_atom.read("\"\".", mosa::DoubleQuotes::Atom);
  mosa_test::check(blank.term && named(empty_atom, blank.term->term, ""), "empty atom quotes");
  Fix eof;
  const auto ended = eof.read("");
  mosa_test::check(ended.eof && !ended.term && !ended.failure, "eof");
  check_term("end_of_file.", [](Fix& fix, const mosa::ReadTerm& term) {
    return named(fix, term.term, "end_of_file");
  }, "end_of_file atom");
}

void check_errors_and_operator() {
  bool threw = false;
  try {
    Fix fix;
    const auto bad = fix.read("（a）.");
    mosa_test::check(bad.failure && bad.failure->reason == mosa::SyntaxReason::UnexpectedToken && !bad.eof,
                     "fullwidth paren");
  } catch (...) {
    threw = true;
  }
  mosa_test::check(!threw, "fullwidth paren does not throw");
  Fix where;
  const auto ended = where.read("\nあ");
  mosa_test::check(ended.failure && ended.failure->reason == mosa::SyntaxReason::IncompleteTerm &&
                       ended.failure->line == 2 && ended.failure->column == 2 && ended.failure->token.empty(),
                   "failure column is a code point");
  std::string many = "f(";
  for (int index = 0; index < 1024; ++index) {
    if (index != 0) many += ", ";
    many += "a";
  }
  many += ").";
  Fix wide;
  const auto ok = wide.read(many);
  mosa_test::check(ok.term && !ok.failure && functor(wide, ok.term->term, "f", 1024), "arity 1024");
  many.insert(many.size() - 2, ", a");
  Fix over;
  const auto too_many = over.read(many);
  mosa_test::check(too_many.failure && too_many.failure->reason == mosa::SyntaxReason::MaxArity &&
                       too_many.failure->line >= 1 && too_many.failure->column >= 1,
                   "arity 1025");
  Fix op;
  mosa_test::check(op.ops.define(700, mosa::Specifier::Xfx, "は") == mosa::OpResult::Ok, "define は");
  const auto term = op.read("太郎 は 学生.");
  mosa_test::check(term.term && functor(op, term.term->term, "は", 2), "japanese op");
  check_term("/* c */ foo.", foo_ok, "comment");
}

// 1 つの Reader で、誤り、ok、終わりの順に読めること。どの呼び出しも進むか終わりを返す。
void check_resumes(std::string_view source, const char* label, bool fullwidth = false) {
  Fix fix;
  mosa::Reader reader(source, fix.heap, fix.ops);
  reader.set_fullwidth(fullwidth);
  const auto bad = reader.next();
  const auto after_bad = reader.consumed();
  const auto good = reader.next();
  const auto after_good = reader.consumed();
  const auto ended = reader.next();
  mosa_test::check(bad.failure && !bad.term && !bad.eof, std::string{label} + ": failure first");
  mosa_test::check(good.term && named(fix, good.term->term, "ok") && after_good > after_bad,
                   std::string{label} + ": ok next");
  mosa_test::check(ended.eof && !ended.failure, std::string{label} + ": eof last");
}

// レビュー H-15。終止符そのものが誤りの項の後も、次の読みは終止符の先から始まる。前は読み手が終止符を持ったままで、
// 次の読みも同じ終止符で落ち、何も進まなかった。終わりで止まる誤りは、次の読みが終わりを返す。
void check_after_full_stop() {
  check_resumes("f(a. ok.", "open argument");
  check_resumes(". ok.", "bare full stop");
  check_resumes("f(a) :- . ok.", "empty body");
  check_resumes("f(a b). ok.", "error before the full stop");
  check_resumes("X = 'a\\zb''c. d'. ok.", "bad escape before a doubled quote");
  check_resumes("\"a\tb\". ok.", "tab in a string");
  check_resumes("「a\xff」. ok.", "invalid UTF-8 in a quoted atom", true);
  check_resumes("X = 'a\\+b'. ok.", "bad graphic escape");
  check_resumes("X = 'a\\(b'. ok.", "bad solo escape");
  check_resumes("f(a `). ok.", "illegal char after layout");
  check_resumes("f(a b `). ok.", "illegal char after layout during recovery");
  check_resumes("X = 0'\\+. ok.", "char code bad graphic escape");
  check_resumes("X = 0'\\%.\nok.", "char code bad percent escape");
  check_resumes("X = 0'\\.. ok.", "char code bad double dot escape");
  check_resumes("X = 0'\\. ok.", "char code bad single dot escape");
  check_resumes("X = 0'\\x\". ok.", "char code bad hex quote escape");
  check_resumes("X = 0'\\\xE3\x80\x8C. ok.", "char code bad kagi escape", true);
  check_resumes("X = 0'\\\xE3\x80\x82 ok.", "char code bad kuten escape", true);
  check_resumes("X = 'a\\x\\'. ok.", "quoted empty hex escape");
  check_resumes("X = 'a\\xD800\\'. ok.", "quoted surrogate hex escape");
  check_resumes("X = 'a\\x110000\\'. ok.", "quoted overflow hex escape");
  check_resumes("X = 'a\\154000\\'. ok.", "quoted surrogate octal escape");
  check_resumes("X = 'a\\7777777\\'. ok.", "quoted overflow octal escape");
  check_resumes("X = 0'\\x110000\\. ok.", "char code overflow hex escape");
  check_resumes("X = 0'\\7777777\\. ok.", "char code overflow octal escape");
  Fix fix;
  mosa::Reader reader("f(a.", fix.heap, fix.ops);
  const auto bad = reader.next();
  const auto ended = reader.next();
  mosa_test::check(bad.failure && ended.eof && !ended.failure, "full stop at the end: eof next");
  Fix open;
  mosa::Reader unfinished("f(a", open.heap, open.ops);
  const auto incomplete = unfinished.next();
  const auto stays = unfinished.next();
  mosa_test::check(incomplete.failure && incomplete.failure->reason == mosa::SyntaxReason::IncompleteTerm &&
                       stays.eof,
                   "no full stop: eof next");
}

void check_solo_operators() {
  Fix fix;
  mosa_test::check(fix.ops.define(500, mosa::Specifier::Xf, ")") == mosa::OpResult::Ok, "define solo operator");
  mosa_test::check(fix.ops.define(500, mosa::Specifier::Xfx, "(") == mosa::OpResult::Ok, "define solo operator");
  const auto call = fix.read("f(a).");
  mosa_test::check(call.term && functor(fix, call.term->term, "f", 1), "bare closing parenthesis ends the call");
  mosa_test::check(fix.read("1 ( 2.").failure.has_value(), "bare opening parenthesis is not an infix");
  const auto quoted = fix.read("(a,b)')'.");
  mosa_test::check(quoted.term && functor(fix, quoted.term->term, ")", 1), "quoted parenthesis is a postfix");
  mosa_test::check(fix.ops.define(1000, mosa::Specifier::Fx, ";") == mosa::OpResult::Ok, "define solo operator");
  const auto disj = fix.read("\\+ ; b.");
  mosa_test::check(disj.term && functor(fix, disj.term->term, ";", 2) && named(fix, arg(fix, disj.term->term, 0), "\\+"),
                   "a loose prefix cannot start the operand");
}

}  // namespace

int main() {
  check_shapes();
  check_lists_and_curlies();
  check_variables();
  check_quotes_and_eof();
  check_errors_and_operator();
  check_after_full_stop();
  check_solo_operators();
  return mosa_test::failures();
}
