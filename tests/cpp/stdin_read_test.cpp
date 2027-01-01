// レビュー M12。標準入力の read/1 は、項が閉じるまで 1 バイトずつ足す。足した途中で末尾がドットでも、
// 次の字を見るまでは終止符と決めない（6.4.8: end char の後ろは layout char か %）。1.5 の小数点で切らない。
// 読み直すのは、足した字が終止符の後ろの字になりうるときと終わりだけ。その判定は字句と同じ写像を使うので、
// 。と char_conversion の終止符と全角空白の後ろの字も確かめる（時間は stdin_scale_test）。
// std::cin の入力元を差し替え、パイプと同じく端末でない入力として user_input に読ませる。
#include "harness.hpp"
#include "mosa/console.hpp"
#include "mosa/machine.hpp"

#include <cstddef>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <streambuf>
#include <utility>
#include <vector>

namespace {

// console.cpp の先読み返却バッファはプロセス全体で共有されるため、全テストケースの前後で必ず空にする。
class StdinScope {
 public:
  explicit StdinScope(std::streambuf& buf) : old_(std::cin.rdbuf()) {
    drain_returned();
    std::cin.rdbuf(&buf);
    std::cin.clear();
  }
  StdinScope(const StdinScope&) = delete;
  StdinScope& operator=(const StdinScope&) = delete;
  ~StdinScope() {
    drain_returned();
    std::cin.rdbuf(old_);
    std::cin.clear();
  }

 private:
  static void drain_returned() {
    std::stringstream empty;
    std::cin.rdbuf(empty.rdbuf());
    std::cin.clear();
    while (mosa::standard_input_get() != EOF) {
    }
    mosa::standard_input_clear();
  }

  std::streambuf* old_;
};

// input を標準入力に置き、新しいマシンで goal を一度だけ問う。
bool holds(std::string_view input, std::string_view goal) {
  std::stringstream feed;
  feed << input;
  StdinScope scope(*feed.rdbuf());
  auto machine = mosa::Machine::create();
  return machine->query(std::string{goal}).kind == mosa::StopKind::Success;
}

void check(std::string_view input, std::string_view goal, std::string_view label) {
  mosa_test::check(holds(input, goal), std::string{label});
}

void check_floats() {
  check("X = 1.5.\n", "read(T), T = (V = F), var(V), F == 1.5, read(E), E == end_of_file.", "review repro");
  check("1.5.\n", "read(F), F == 1.5.", "bare float");
  check("foo(2.25). bar(3.125).\n", "read(A), A == foo(2.25), read(B), B == bar(3.125).", "two floats");
  check("3.14159.\n", "read(F), F == 3.14159.", "many fraction digits");
  check("1.5e10.\n", "read(F), F == 1.5e10.", "exponent");
  check("2.5E-3.\n", "read(F), F == 2.5e-3.", "negative exponent");
  check("[1.5,2.5|T].\n", "read(L), L = [A, B|T], var(T), A == 1.5, B == 2.5.", "floats in a list");
  check("- 0.5.\n", "read(F), F == -0.5.", "negative float");
  check("X = 1.5.", "read(T), T = (_ = F), F == 1.5.", "float then end of input");
}

void check_ends() {
  check("1.\n", "read(I), I == 1.", "integer then newline");
  check("X = 1.", "read(T), T = (_ = I), I == 1.", "dot at the very end of input");
  check("a.", "read(A), A == a, read(E), E == end_of_file.", "atom at the very end of input");
  check("a.%c\nb.\n", "read(A), A == a, read(B), B == b.", "percent after the end");
  check("a.\tb.\n", "read(A), A == a, read(B), B == b.", "tab after the end");
  check("a.\nx", "read(A), A == a, get_char(N), N == '\\n', get_char(C), C == x.", "layout after the end is left");
  check("a. b.\n", "read(A), A == a, peek_char(S), S == ' ', read(B), B == b.", "space after the end is left");
  check("'a.b'.\n", "read(A), A == 'a.b'.", "dot inside quotes");
  check("X =.. Y.\n", "read(T), T = (A =.. B), var(A), var(B).", "univ");
  check("f(x) .\n", "read(T), T == f(x).", "layout before the end");
  check("a..\n", "catch(read(_), error(syntax_error(_), _), true), read(E), E == end_of_file.", "two dots");
}

// 終止符を確かめるために先読みした字は標準入力の読み取り口へ返す。REPL は次の行をそこから読むので、read/1 の後の
// 改行は修正前と同じく REPL の空行になり、次の問い合わせの get_char に残らない（敵対的レビュー A1）。
// rest は問い合わせのあと読み取り口から読める字。
std::string left_after(std::string_view input, std::string_view goal, bool& ok) {
  std::stringstream feed;
  feed << input;
  StdinScope scope(*feed.rdbuf());
  std::string rest;
  auto machine = mosa::Machine::create();
  ok = machine->query(std::string{goal}).kind == mosa::StopKind::Success;
  for (int ch = mosa::standard_input_get(); ch != EOF; ch = mosa::standard_input_get()) {
    rest.push_back(static_cast<char>(ch));
  }
  return rest;
}

void check_left(std::string_view input, std::string_view goal, std::string_view expected, std::string_view label) {
  bool ok = false;
  const std::string rest = left_after(input, goal, ok);
  mosa_test::check(ok, std::string{label} + " query");
  mosa_test::check(rest == expected, std::string{label} + " left [" + rest + "]");
}

void check_lookahead_returned() {
  check_left("foo.\nbar\n", "read(X), X == foo.", "\nbar\n", "newline goes back");
  check_left("X = 1.5.\nz", "read(T), T = (_ = F), F == 1.5.", "\nz", "newline after a float goes back");
  check_left("a.%c\nz", "read(A), A == a.", "%c\nz", "percent goes back");
  check_left("foo.\nbar\n", "read(X), X == foo, get_char(C), C == '\\n'.", "bar\n", "get_char in the same query");
  check_left("a.\nb.\n", "read(A), A == a, read(B), B == b.", "\n", "two reads");
  check_left("foo.", "read(X), X == foo.", "", "nothing after the end");
  check_left("xy", "peek_char(C), C == x.", "y", "peeked char stays in the stream");
  check_left("xfoo.\nz", "peek_char(C), C == x, get_char(_), read(T), T == foo.", "\nz", "peek then read");
}

// 構文誤りでも、先読みした字は返す。成功と失敗で REPL に渡る字が変わらない（Grok レビュー Low）。
void check_failure_returned() {
  const std::string_view caught = "catch(read(_), error(syntax_error(_), _), true).";
  check_left("foo bar.\nz", caught, "\nz", "newline after an error goes back");
  check_left("foo bar.%c\nz", caught, "%c\nz", "percent after an error goes back");
  check_left("f(.\nz", caught, "\nz", "newline after an unclosed term goes back");
  check("foo bar.\nb.\n", "catch(read(_), error(syntax_error(_), _), true), read(B), B == b.", "read after an error");
}

// 端末で foo. と打って Ctrl-D を押すと、終止符を確かめる読みが入力の終わりに当たる。項はもう読めたので、その終わりは
// 区切りとしてだけ使い、印を下ろす。残すと REPL の次の行の読みがすぐ終わりを見て REPL を閉じる（Grok レビュー Medium）。
// rdbuf を差し替えると終わりの印も下りるので、端末と同じく一度 EOF を返した後も字を出す streambuf で読ませる。
// chunks の空文字列が Ctrl-D の 1 回に当たる。
class TerminalBuf : public std::streambuf {
 public:
  explicit TerminalBuf(std::vector<std::string> chunks) : chunks_(std::move(chunks)) {}

 protected:
  int_type underflow() override {
    while (next_ < chunks_.size()) {
      std::string& chunk = chunks_[next_++];
      if (chunk.empty()) return traits_type::eof();
      setg(chunk.data(), chunk.data(), chunk.data() + chunk.size());
      return traits_type::to_int_type(chunk.front());
    }
    return traits_type::eof();
  }

 private:
  std::vector<std::string> chunks_;
  std::size_t next_ = 0;
};

std::string after_end(std::vector<std::string> chunks, std::string_view goal, bool& ok) {
  TerminalBuf feed(std::move(chunks));
  StdinScope scope(feed);
  std::string rest;
  auto machine = mosa::Machine::create();
  ok = machine->query(std::string{goal}).kind == mosa::StopKind::Success;
  for (int ch = mosa::standard_input_get(); ch != EOF; ch = mosa::standard_input_get()) {
    rest.push_back(static_cast<char>(ch));
  }
  return rest;
}

void check_end_cleared() {
  bool ok = false;
  std::string rest = after_end({"foo.", "", "bar\n"}, "read(X), X == foo.", ok);
  mosa_test::check(ok, "end after a dot query");
  mosa_test::check(rest == "bar\n", "end after a dot is cleared [" + rest + "]");
  rest = after_end({"X = 1.5.", "", "z"}, "read(T), T = (_ = F), F == 1.5.", ok);
  mosa_test::check(ok, "end after a float query");
  mosa_test::check(rest == "z", "end after a float is cleared [" + rest + "]");
  rest = after_end({"a. b.", "", "z"}, "read(A), A == a, read(B), B == b.", ok);
  mosa_test::check(ok, "end after two terms query");
  mosa_test::check(rest == "z", "end after two terms is cleared [" + rest + "]");
  rest = after_end({"", "z"}, "read(E), E == end_of_file.", ok);
  mosa_test::check(ok, "plain end query");
  mosa_test::check(rest.empty(), "plain end stays [" + rest + "]");
  rest = after_end({"foo", "", "z"}, "catch(read(_), error(syntax_error(_), _), true).", ok);
  mosa_test::check(ok, "end inside a term query");
  mosa_test::check(rest.empty(), "end inside a term stays [" + rest + "]");
}

void check_japanese() {
  check("X = '親'.\n", "read(T), T = (_ = A), A == '親'.", "japanese atom");
  check("親(1.5).\n", "read(T), T == 親(1.5).", "japanese functor with a float");
}

// 足した字ごとには読み直さないので、終止符を見落とすと次の終止符まで読み進む。写像した終止符でも 1 つずつ読めること。
void check_mapped_ends() {
  const std::string_view kuten = "set_prolog_flag(japanese_punctuation, true), read(A), A == 親(x), read(B), B == foo.";
  check("親(x)。\nfoo.\n", kuten, "kuten then newline");
  check_left("親(x)。\nfoo.\nz", kuten, "\nz", "newline after a kuten goes back");
  const std::string_view bang =
      "set_prolog_flag(char_conversion, on), char_conversion('!', '.'), read(A), A == a, read(B), B == b.";
  check("a!\nb.\n", bang, "converted dot");
  check("a.\u3000b.\n", "read(A), A == a, read(B), B == b.", "ideographic space after the end");
  check("a.\r\nb.\r\n", "read(A), A == a, read(B), B == b.", "carriage return after the end");
  check("'a. b'.\n", "read(A), A == 'a. b'.", "dot and space inside quotes");
  check("/* a. */ b.\n", "read(B), B == b.", "dot and space inside a comment");
  check("/* a. */ b. c.\n", "read(B), B == b, read(C), C == c.", "two terms after a comment");
  check("% a. b.\nx.\n", "read(X), X == x.", "dots inside a line comment");
  check("% a. b.\rx.\r", "read(X), X == x.", "a line comment closed by a carriage return");
  check("f(a, % x. y.\n b).\n", "read(T), T == f(a, b).", "a line comment inside a term");
  check("f('a. b', 'c. d').\n", "read(T), T == f('a. b', 'c. d').", "two quoted atoms with dots");
  check("\"a. b\".\n", "set_prolog_flag(double_quotes, atom), read(T), T == 'a. b'.", "dots inside a string");
  check("\u300Ca\u3002 b\u300D\u3002\n", "set_prolog_flag(japanese_punctuation, true), read(T), T == 'a\u3002 b'.",
        "kuten inside corner brackets");
}

// 標準入力から取った字の数。終止符を見落とすと次の終止符か終わりまで取るが、終わりで読み直すので項も返す字も
// 変わらず、見落としは取った字の数にしか出ない（端末では次の行を待って止まる）。返された字は空の入力元で捨てる。
std::size_t pulled(std::string_view input, std::string_view goal, bool& ok) {
  std::stringstream feed;
  feed << input;
  StdinScope scope(*feed.rdbuf());
  auto machine = mosa::Machine::create();
  ok = machine->query(std::string{goal}).kind == mosa::StopKind::Success;
  return static_cast<std::size_t>(feed.rdbuf()->pubseekoff(0, std::ios::cur, std::ios::in));
}

// term は終止符の後ろの字まで。その先の z. は取らない。
void check_pulled(std::string_view term, std::string_view goal, std::string_view label) {
  bool ok = false;
  const std::size_t taken = pulled(std::string{term} + "z. ", goal, ok);
  mosa_test::check(ok, std::string{label} + " query");
  mosa_test::check(taken == term.size(),
                   std::string{label} + " took " + std::to_string(taken) + " of " + std::to_string(term.size()));
}

// 引用や注釈の中の終止符らしい並びは、下見が字句で見分けて読み直さない（Lexer::scout）。閉じる字を見落とすと、
// 本当の終止符で止まらない。
void check_scouted_ends() {
  check_pulled("'a. b'.\n", "read(T), T == 'a. b'.", "quotes");
  check_pulled("/* a. */ b.\n", "read(T), T == b.", "block comment");
  check_pulled("% a. b.\nx.\n", "read(T), T == x.", "line comment");
  check_pulled("% a. b.\rx.\r", "read(T), T == x.", "line comment closed by a carriage return");
  check_pulled("f('a. b', % c. d.\n 'e. f').\n", "read(T), T == f('a. b', 'e. f').", "quotes and a comment");
  check_pulled("\u300Ca\u3002 b\u300D\u3002\n",
               "set_prolog_flag(japanese_punctuation, true), read(T), T == 'a\u3002 b'.", "corner brackets");
  check_pulled("!a. b'.\n", "set_prolog_flag(char_conversion, on), char_conversion('!', ''''), read(T), T == 'a. b'.",
               "a char converted to a quote");
  check_pulled("f(a b).\n", "catch(read(_), error(syntax_error(_), _), true).", "syntax error");
  check_pulled("'a\\zb'.\n", "catch(read(_), error(syntax_error(bad_escape), _), true).", "bad escape in quotes");
  check_pulled("'a\xff'.\n", "set_prolog_flag(invalid_utf8, replace), read('a\uFFFD').", "replace inside quotes");
  check_pulled("f('a\nb. ", "catch(read(_), error(syntax_error(_), _), true).", "newline inside quotes");
}

// レビュー H-20。続きから読んだ引用か注釈が、足した最後の字で閉じる。引用の中の字は写さないので、写すと空白に
// なる ' が引用を閉じる。前は下見の続きが閉じた引用か注釈の中身の所へ戻り、. % を行注釈の始まりと読んで、
// 本当の終止符で止まらなかった（端末では次の終止符か終わりまで待つ）。
void check_resumed_close() {
  check_pulled("X = q.%.'. ",
               "set_prolog_flag(char_conversion, on), char_conversion(q, ''''), char_conversion('''', ' '), "
               "read(T), T = (_ = A), A == '.%.'.",
               "a resumed quote closed by the last char");
  check_pulled("X = a ps.%*/. ",
               "set_prolog_flag(char_conversion, on), char_conversion(p, '/'), char_conversion(s, '*'), "
               "char_conversion('*', '.'), char_conversion('/', ' '), read(T), T = (_ = A), A == a.",
               "a resumed block comment closed by the last char");
  check_pulled("X = a ps.%\x80*/. ",
               "set_prolog_flag(char_conversion, on), char_conversion(p, '/'), char_conversion(s, '*'), "
               "char_conversion('*', '.'), char_conversion('/', ' '), set_prolog_flag(invalid_utf8, replace), "
               "read(T), T = (_ = A), A == a.",
               "a resumed block comment with invalid utf-8 closed by the last char");
  // 閉じた引用符が '' の半分のこともある。次の字が ' なら、引用は続く。
  check_pulled("X = q.%.''x'. ",
               "set_prolog_flag(char_conversion, on), char_conversion(q, ''''), char_conversion('''', ' '), "
               "read(T), T = (_ = A), A == '.%.''x'.",
               "a doubled quote after a resumed quote");
}

// 未閉鎖のパイプ / 端末を模す streambuf。未読が空のときに !closed_ で underflow が呼ばれたら、実機では永久ブロックする
// 箇所なので blocked_ を立てて即座に EOF を返し、ハングさせず決定的に検出する。
class LivePipeBuf : public std::streambuf {
 public:
  void push(std::string_view chunk) { pending_.append(chunk.data(), chunk.size()); }
  void close() { closed_ = true; }
  [[nodiscard]] bool blocked() const { return blocked_; }

 protected:
  int_type underflow() override {
    if (pos_ < pending_.size()) {
      current_ = pending_[pos_++];
      setg(&current_, &current_, &current_ + 1);
      return traits_type::to_int_type(current_);
    }
    if (!closed_) blocked_ = true;
    return traits_type::eof();
  }

 private:
  std::string pending_;
  std::size_t pos_ = 0;
  bool closed_ = false;
  bool blocked_ = false;
  char current_ = 0;
};

using LivePipeScope = StdinScope;

void check_open_pipe_case(std::string_view first_chunk, std::string_view first_goal, std::string_view label) {
  LivePipeBuf pipe;
  LivePipeScope scope(pipe);
  auto machine = mosa::Machine::create();
  pipe.push(first_chunk);
  const bool first_ok = machine->query(std::string{first_goal}).kind == mosa::StopKind::Success;
  mosa_test::check(first_ok, std::string{label} + " first query");
  mosa_test::check(!pipe.blocked(), std::string{label} + " must not block on open pipe");
  pipe.push("b.\n");
  const bool second_ok = machine->query("read(Y), Y == b.").kind == mosa::StopKind::Success;
  mosa_test::check(second_ok && !pipe.blocked(), std::string{label} + " second read b");
  pipe.close();
  const bool eof_ok = machine->query("read(E), E == end_of_file.").kind == mosa::StopKind::Success;
  mosa_test::check(eof_ok && !pipe.blocked(), std::string{label} + " eof after close");
}

void check_open_pipe_invalid_utf8() {
  const std::string_view err = "catch(read(_), error(representation_error(character), _), true).";
  const std::string_view rep = "set_prolog_flag(invalid_utf8, replace), read(X), X == a.";
  const std::string_view rep_mid = "set_prolog_flag(invalid_utf8, replace), read(X), X == f(a, b).";
  check_open_pipe_case("% \x80 /*\na.\n", err, "open pipe line comment /* (error)");
  check_open_pipe_case("% \x80 '\na.\n", err, "open pipe line comment quote (error)");
  check_open_pipe_case("/* \x80 ' */ a.\n", err, "open pipe block comment quote (error)");
  check_open_pipe_case("f(a, % \x80 /*\n b).\n", err, "open pipe mid-term line comment /* (error)");
  check_open_pipe_case("f(a, /* \x80 ' */ b).\n", err, "open pipe mid-term block comment quote (error)");
  check_open_pipe_case("% \x80 /*\na.\n", rep, "open pipe line comment /* (replace)");
  check_open_pipe_case("% \x80 '\na.\n", rep, "open pipe line comment quote (replace)");
  check_open_pipe_case("/* \x80 ' */ a.\n", rep, "open pipe block comment quote (replace)");
  check_open_pipe_case("f(a, % \x80 /*\n b).\n", rep_mid, "open pipe mid-term line comment /* (replace)");
  check_open_pipe_case("f(a, /* \x80 ' */ b).\n", rep_mid, "open pipe mid-term block comment quote (replace)");
}

void check_open_pipe_converted_invalid_utf8() {
  const std::string_view space = "set_prolog_flag(char_conversion, on), char_conversion('\\xFFFD\\', ' '), ";
  const std::string_view dot = "set_prolog_flag(char_conversion, on), char_conversion('\\xFFFD\\', '.'), ";
  const std::string_view rep_a = "set_prolog_flag(invalid_utf8, replace), read(X), X == a.";
  const std::string_view err_a = "read(X), X == a.";
  const std::string_view err_bad = "catch(read(_), error(representation_error(character), _), true).";
  // 未閉鎖パイプに a.\x80\n だけを送ったとき、char_conversion('\xFFFD\', ' ') 下でも永久ハングせず a が返ること。
  {
    LivePipeBuf pipe;
    LivePipeScope scope(pipe);
    auto machine = mosa::Machine::create();
    pipe.push("a.\x80\n");
    const bool first_ok = machine->query(std::string{space} + std::string{err_a}).kind == mosa::StopKind::Success;
    mosa_test::check(first_ok && !pipe.blocked(), "open pipe a.\\x80\\n (error Option A) does not block");
    pipe.push("b.\n");
    const bool second_ok = machine->query(std::string{err_bad}).kind == mosa::StopKind::Success;
    mosa_test::check(second_ok && !pipe.blocked(), "open pipe a.\\x80\\n second read faults once");
  }
  {
    LivePipeBuf pipe;
    LivePipeScope scope(pipe);
    auto machine = mosa::Machine::create();
    pipe.push("a.\x80");
    const bool first_ok = machine->query(std::string{space} + std::string{rep_a}).kind == mosa::StopKind::Success;
    mosa_test::check(first_ok && !pipe.blocked(), "open pipe a.\\x80 without newline (replace) does not block");
    pipe.push("\nb.\n");
    const bool second_ok = machine->query("read(Y), Y == b.").kind == mosa::StopKind::Success;
    mosa_test::check(second_ok && !pipe.blocked(), "open pipe a.\\x80 then b (replace)");
  }
  check_open_pipe_case("a.\xE3\n", std::string{space} + std::string{rep_a}, "open pipe a.\\xE3\\n (replace)");
  check_open_pipe_case("a.\xE3\x81\n", std::string{space} + std::string{rep_a}, "open pipe a.\\xE3\\x81\\n (replace)");
  check_open_pipe_case("a\x80\n", std::string{dot} + std::string{rep_a}, "open pipe a\\x80\\n mapped to dot (replace)");
  check_open_pipe_case("a\xE3\n", std::string{dot} + std::string{rep_a}, "open pipe a\\xE3\\n mapped to dot (replace)");
  // 正常な 3 バイト UTF-8 が終止符の直後に来ても、先頭バイトを不正と誤認せず項全体を正しく読むこと。
  check_open_pipe_case("a.\xE3\x81\x82.\n",
                       std::string{space} + "set_prolog_flag(invalid_utf8, replace), "
                                            "op(500, xfx, '.'), read(X), X == '.'(a, '\xE3\x81\x82').",
                       "open pipe valid multibyte after dot is not split");
}

void check_holds_isolation() {
  // 前の holds が標準入力の先読み返却バッファに非空白文字を残しても、次の holds へ漏れないこと（Low 2）。
  check("a.%stale\n", "read(A), A == a.", "holds leaves percent in returned buffer");
  check("b.\n", "read(B), B == b.", "next holds is not polluted by previous returned buffer");
}

void check_comment_invalid_utf8_and_watermark() {
  const std::string_view err = "catch(read(_), error(representation_error(character), _), true).";
  const std::string_view rep = "set_prolog_flag(invalid_utf8, replace), read(X), X == a.";
  check_pulled("% \x80 /*\na.\n", err, "bad utf8 in line comment with /*");
  check_pulled("% \x80 '\na.\n", rep, "bad utf8 in line comment with quote");
  check_pulled("/* \x80 ' */ a.\n", rep, "bad utf8 in block comment with quote");
  check_left("% \x80 '\na.\n'b'.\n", err, "\n'b'.\n", "line comment invalid utf8 keeps next line");
  check_left("% \x80 '\na.\n'b'.\n",
             "catch(read(_), error(representation_error(character), _), true), read(Y), Y == b.", "\n",
             "line comment invalid utf8 then read b (error)");
  check_left("% \x80 '\na.\n'b'.\n",
             "set_prolog_flag(invalid_utf8, replace), read(X), X == a, read(Y), Y == b.", "\n",
             "line comment invalid utf8 then read b (replace)");
  // 1 回目が b.\n まで先読みし、U+FFFD 置換後の 2 回目が a. で縮んで止まるケース。初期 had 水位と生バイト復元を検証。
  const std::string_view conv_rep =
      "set_prolog_flag(char_conversion, on), char_conversion('\\xFFFD\\', ' '), "
      "set_prolog_flag(invalid_utf8, replace), read(A), A == a.";
  check_pulled("a.\x80", conv_rep, "converted invalid follower stops without pulling past it");
  check_left("\x80 /*\na.\nb.\n",
             "set_prolog_flag(char_conversion, on), char_conversion('\\xFFFD\\', '%'), "
             "set_prolog_flag(invalid_utf8, replace), read(A), A == a.",
             "\nb.\n", "watermark returns raw bytes past multiline comment shrink");
  check_left("a.\x80\nb.\n", conv_rep, "\x80\nb.\n", "watermark returns raw bytes past shrunk splice");
  check_left("a.\x80\nb.\n",
             "set_prolog_flag(char_conversion, on), char_conversion('\\xFFFD\\', ' '), "
             "set_prolog_flag(invalid_utf8, replace), read(A), A == a, "
             "set_prolog_flag(invalid_utf8, error), "
             "catch(get_char(_), error(representation_error(character), _), true), read(B), B == b.",
             "\n", "raw bad byte stays error after shrunk splice");
  check_left("a\x80.\x81\nb.\n", conv_rep, "\x81\nb.\n", "multi-splice shrink restores raw bytes");
  check_left("% \x80 '\na.\nz",
             "peek_char(P), P == '%', set_prolog_flag(invalid_utf8, replace), read(A), A == a.", "\nz",
             "peek_char floor kept across splice");
  bool ok = false;
  std::string rest =
      after_end({"% \x80\nfoo.", "", "bar\n"}, "set_prolog_flag(invalid_utf8, replace), read(X), X == foo.", ok);
  mosa_test::check(ok && rest == "bar\n", "ctrl-d after invalid utf8 comment keeps next chunk [" + rest + "]");
  rest = after_end({"% \x80\nfoo.", "", "bar\n"}, err, ok);
  mosa_test::check(ok && rest == "bar\n", "ctrl-d after invalid utf8 comment (error) keeps next chunk [" + rest + "]");
  rest = after_end({"% \x80", "", "z"}, err, ok);
  mosa_test::check(ok && rest.empty(), "ctrl-d on comment-only invalid utf8 (error) keeps eof [" + rest + "]");
  rest = after_end({"% \x80", "", "z"}, "set_prolog_flag(invalid_utf8, replace), read(E), E == end_of_file.", ok);
  mosa_test::check(ok && rest.empty(), "ctrl-d on comment-only invalid utf8 (replace) keeps eof [" + rest + "]");
}

// 案 A（BUG-04 2次レビュー M2）: 終止符確認の先読みだけに掛かった未消費の不正 UTF-8 は今回の read を失敗させず、
// replace と同じ位置に留めて次の読み込みで 1 回だけ representation_error(character) にする。
void check_unconsumed_lookahead_splice() {
  const std::string_view conv_space =
      "set_prolog_flag(char_conversion, on), char_conversion('\\xFFFD\\', ' '), ";
  check_left("a.\x80\nb.\n", std::string{conv_space} + "read(T1), T1 == a.", "\x80\nb.\n",
             "error mode unconsumed lookahead returns a and keeps raw bad byte");
  check_left("a.\x80\nb.\n",
             std::string{conv_space} +
                 "read(T1), T1 == a, "
                 "catch(read(_), error(representation_error(character), _), true).",
             "\n", "error mode second read leaves newline after skipped b");
  check_left("a.\x80\nb.\n",
             std::string{conv_space} +
                 "read(T1), T1 == a, "
                 "catch(read(_), error(representation_error(character), _), true), "
                 "read(T3), T3 == end_of_file.",
             "", "error mode unconsumed lookahead faults once on second read");
  check_left("a.\x80\nb.\n",
             "set_prolog_flag(char_conversion, on), char_conversion('\\xFFFD\\', '%'), "
             "read(T1), T1 == a, "
             "catch(read(_), error(representation_error(character), _), true), "
             "read(T3), T3 == end_of_file.",
             "", "error mode unconsumed lookahead mapped to percent");
  check_left("(a.\x80\nb.\n",
             std::string{conv_space} +
                 "catch(read(_), error(syntax_error(_), _), true), "
                 "catch(read(_), error(representation_error(character), _), true), "
                 "read(T3), T3 == end_of_file.",
             "", "syntax error before unconsumed lookahead splice stays syntax_error");
  check_left("% \x80\na.\x81\nb.\n",
             std::string{conv_space} +
                 "catch(read(_), error(representation_error(character), _), true).",
             "\x81\nb.\n", "consumed bad byte still faults while keeping unconsumed lookahead");
}

// M-5 / L-5: char_conversion 下の行注釈終端改行と、2 項目目先頭 U+FEFF での scout 非ブロック検証。
void check_line_comment_conv_and_mid_bom() {
  const std::string_view conv_nl =
      "set_prolog_flag(char_conversion, on), char_conversion('\\n', x), ";
  check_pulled("% a.\r\nb. ", std::string{conv_nl} + "read(T), T == b.",
               "lf conv line comment crlf");
  check_pulled("%\na. ", std::string{conv_nl} + "read(T), T == a.",
               "lf conv empty line comment");
  LivePipeBuf pipe;
  LivePipeScope scope(pipe);
  auto machine = mosa::Machine::create();
  pipe.push("a. ");
  const bool first_ok = machine->query("read(A), A == a, get_char(_).").kind == mosa::StopKind::Success;
  mosa_test::check(first_ok && !pipe.blocked(), "mid-bom first read a");
  // 未閉鎖引用では absorb_full_stop が EOF まで読み飛ばすため、閉じた引用で終止符停止と illegal_character を検証する。
  pipe.push("\xEF\xBB\xBF'b'. ");
  const bool second_ok =
      machine->query("catch(read(_), error(syntax_error(illegal_character), _), true).").kind ==
      mosa::StopKind::Success;
  mosa_test::check(second_ok && !pipe.blocked(), "mid-bom second read stops without blocking");
}

// 0'\<不正文字> の失敗が終止符を飲み込んで標準入力をブロックしないことを検証する。
void check_bad_char_code_escape_nonblocking() {
  LivePipeBuf pipe;
  LivePipeScope scope(pipe);
  auto machine = mosa::Machine::create();
  pipe.push("X = 0'\\+.\n");
  const bool plus_ok =
      machine->query("catch(read(_), error(syntax_error(bad_escape), _), true).").kind == mosa::StopKind::Success;
  mosa_test::check(plus_ok && !pipe.blocked(), "char code bad + escape does not block stdin");
  pipe.push("X = 0'\\%.\n");
  const bool pct_ok =
      machine->query("catch(read(_), error(syntax_error(bad_escape), _), true).").kind == mosa::StopKind::Success;
  mosa_test::check(pct_ok && !pipe.blocked(), "char code bad % escape does not block stdin");
  pipe.push("b.\n");
  const bool next_ok = machine->query("read(B), B == b.").kind == mosa::StopKind::Success;
  mosa_test::check(next_ok && !pipe.blocked(), "read b after bad char code escapes succeeds");
  pipe.push("X = 'a\\xD800\\'.\n");
  const bool sur_ok =
      machine->query("catch(read(_), error(syntax_error(bad_escape), _), true).").kind == mosa::StopKind::Success;
  mosa_test::check(sur_ok && !pipe.blocked(), "quoted surrogate hex escape does not block stdin");
  pipe.push("X = 0'\\x110000\\.\n");
  const bool ovf_ok =
      machine->query("catch(read(_), error(syntax_error(bad_escape), _), true).").kind == mosa::StopKind::Success;
  mosa_test::check(ovf_ok && !pipe.blocked(), "char code overflow hex escape does not block stdin");
  pipe.push("c.\n");
  const bool after_ok = machine->query("read(C), C == c.").kind == mosa::StopKind::Success;
  mosa_test::check(after_ok && !pipe.blocked(), "read c after closed numeric escapes succeeds");
}

// library(json): 自己区切り値は未閉鎖パイプでも末尾空白を待たずに返り、位置無しストリームでは呼び出しごとに数える。
void check_json_open_pipe() {
  LivePipeBuf pipe;
  LivePipeScope scope(pipe);
  auto machine = mosa::Machine::create();
  const bool loaded = machine->query("use_module(library(json)).").kind == mosa::StopKind::Success;
  mosa_test::check(loaded, "load library(json) for pipe check");
  pipe.push("{\"a\":1}");
  const bool first_ok =
      machine->query("json_read(user_input, V), V == object([a-1]).").kind == mosa::StopKind::Success;
  mosa_test::check(first_ok && !pipe.blocked(), "json_read object does not block on open pipe");
  pipe.push("{\"b\":2}");
  const bool second_ok =
      machine->query("json_read(user_input, V), V == object([b-2]).").kind == mosa::StopKind::Success;
  mosa_test::check(second_ok && !pipe.blocked(), "json_read adjacent object does not block on open pipe");
  pipe.push("0\n [1,]");
  const bool spot_ok =
      machine
          ->query("json_read(user_input, 0), "
                  "catch(json_read(user_input, _), "
                  "error(syntax_error(json), context(PI, syntax(stream(user_input, L, P, C), T))), true), "
                  "[PI, L, P, C, T] == [json_read/2, 2, 5, 5, ']'].")
          .kind == mosa::StopKind::Success;
  mosa_test::check(spot_ok && !pipe.blocked(), "json_read user_input relative error spot");
}

}  // namespace

int main() {
  check_floats();
  check_ends();
  check_japanese();
  check_lookahead_returned();
  check_failure_returned();
  check_end_cleared();
  check_mapped_ends();
  check_scouted_ends();
  check_resumed_close();
  check_open_pipe_invalid_utf8();
  check_open_pipe_converted_invalid_utf8();
  check_holds_isolation();
  check_comment_invalid_utf8_and_watermark();
  check_unconsumed_lookahead_splice();
  check_line_comment_conv_and_mid_bom();
  check_bad_char_code_escape_nonblocking();
  check_json_open_pipe();
  return mosa_test::failures();
}
