// レビュー L15。対話の答えの後の `;` の促しは 1 行で読み、行の最初の空白でない字で決める（`;` なら次の答え、他は止める）。
// read/1 が終止符を確かめるために読んで返した字（foo. の後の改行）は、先に捨てる。その先は読まない。
// 1 バイトずつ読むと、read/1 の残した改行や `;` の後の Enter が次の促しの答えになっていた。
// 標準入力から読む場面は std::cin の入力元を差し替え、パイプと同じく端末でない入力として読ませる（stdin_read_test と同じ）。
#include "harness.hpp"
#include "mosa/console.hpp"
#include "mosa/machine.hpp"
#include "mosa/repl.hpp"

#include <cstdio>
#include <iostream>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// 端末の対話。REPL の行は input から読み、ゴールの read/1 は std::cin から読む。
mosa::SessionResult talk(const std::vector<std::string>& words, std::string_view input) {
  std::vector<std::string_view> args{"mosa"};
  for (const auto& word : words) args.emplace_back(word);
  return mosa::run_session(args, input, true);
}

// console.cpp の先読み返却バッファはプロセス全体で共有されるため、各セッションの前後で必ず空にする。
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

// 端末の対話で、REPL の行もゴールの読みも同じ標準入力（std::cin）から読む。mosa を端末で動かしたときと同じ。
mosa::SessionResult talk_stdin(const std::vector<std::string>& words, std::string_view input) {
  std::stringstream feed;
  feed << input;
  StdinScope scope(*feed.rdbuf());
  return talk(words, "");
}

// parts を順に渡し、間で 1 度ずつ入力の終わりを返す。端末で行の途中を Ctrl+D で送り、もう 1 度 Ctrl+D を押してから
// 続きを打つのと同じ（終わりを見た read/1 は standard_input_clear で読み続ける）。
class PausedInput final : public std::streambuf {
 public:
  explicit PausedInput(std::vector<std::string> parts) : parts_(std::move(parts)) {}

 protected:
  int_type underflow() override {
    if (gptr() < egptr()) return traits_type::to_int_type(*gptr());
    if (next_ >= parts_.size()) return traits_type::eof();
    if (next_ > 0 && !paused_) {
      paused_ = true;
      return traits_type::eof();
    }
    paused_ = false;
    std::string& part = parts_[next_++];
    setg(part.data(), part.data(), part.data() + part.size());
    return traits_type::to_int_type(*gptr());
  }

 private:
  std::vector<std::string> parts_;
  std::size_t next_ = 0;
  bool paused_ = false;
};

mosa::SessionResult talk_paused(std::vector<std::string> parts) {
  PausedInput feed(std::move(parts));
  StdinScope scope(feed);
  return talk({}, "");
}

bool has(const mosa::SessionResult& result, std::string_view text) {
  return result.out.find(text) != std::string::npos;
}

void check_has(const mosa::SessionResult& result, std::string_view text, const std::string& label) {
  mosa_test::check(has(result, text), label + ": wants [" + std::string{text} + "] in [" + result.out + "]");
}

void check_lacks(const mosa::SessionResult& result, std::string_view text, const std::string& label) {
  mosa_test::check(!has(result, text), label + ": [" + std::string{text} + "] not wanted in [" + result.out + "]");
}

// `;` と Enter は 1 回の答え。1 バイトずつ読むと Enter が次の促しを止め、3 つめの答えに届かない。
void check_semicolon_enter() {
  const auto three = talk({}, "(X = 1 ; X = 2 ; X = 3).\n;\n;\n");
  check_has(three, "X = 3.", "third answer");
  check_lacks(three, "X = 2.", "third answer");
  // 行の最初の空白でない字で決める。前の空白は飛ばし、後ろの字は読み捨てる。
  const auto spaced = talk({}, "(X = 1 ; X = 2 ; X = 3).\n  ;\n; more\n");
  check_has(spaced, "X = 3.", "spaced answers");
  // 空の行（Enter だけ）と、; でない字は止める。次の行は次の問い合わせ。
  const auto stop = talk({}, "(X = 1 ; X = 2).\n\nY = 3.\n");
  check_has(stop, "X = 1.", "Enter stops");
  check_lacks(stop, "X = 2", "Enter stops");
  check_has(stop, "Y = 3.", "Enter stops, next query");
  const auto other = talk({}, "(X = 1 ; X = 2).\nx\nY = 3.\n");
  check_lacks(other, "X = 2", "other key stops");
  check_has(other, "Y = 3.", "other key stops, next query");
}

// 端末の -g が続くとき、前のゴールの最後の `;` の後の Enter が次のゴールの最初の答えを止めない（L10 の敵対的レビュー）。
void check_goals_in_a_row() {
  const auto goals = talk({"-g", "(X = 1 ; X = 2)", "-g", "(Y = a ; Y = b)"}, ";\n;\n");
  check_has(goals, "X = 2.", "goals in a row");
  check_has(goals, "Y = b.", "goals in a row");
  check_lacks(goals, "Y = a.", "goals in a row");
}

void check_after_peek() {
  const auto goal = talk_stdin({}, "peek_char(C).\ntrue.\nget_char(X).\nz\nhalt.\n");
  check_has(goal, "C = t.", "peek before prompt");
  check_has(goal, "true.", "whole goal after peek");
  check_has(goal, "X = z.", "prompt consumed the peeked byte");
  mosa_test::check(goal.err.empty(), "goal after peek: " + goal.err);
  const auto answer = talk_stdin({}, "peek_char(_), (X = 1; X = 2).\n;\nhalt.\n");
  check_has(answer, "X = 2.", "peek before answer prompt");
}

// レビューの再現。read/1 は foo. の後の改行を残す。促しはその行の残りを捨て、次の行を答えにする。
void check_after_read() {
  const auto read = talk_stdin({}, "read(X), (Y = 1 ; Y = 2).\nfoo.\n;\n");
  check_has(read, "X = foo, Y = 2.", "after read/1");
  check_lacks(read, "Y = 1.", "after read/1");
  // 捨てるのは read/1 が返した空白だけで、その先の行は答えになる（まだ打たれていない字を待って捨てない）。
  const auto rest = talk_stdin({}, "read(X), (Y = 1 ; Y = 2).\nfoo. ;\n");
  check_has(rest, "X = foo, Y = 2.", "rest of the read line");
  // ゴールが返された改行も読み終えていれば、次の行がそのまま答えになる（いつも 1 行捨てるのではない）。
  const auto whole = talk_stdin({}, "read(X), get_char(_), (Y = 1 ; Y = 2).\nfoo.\n;\n");
  check_has(whole, "X = foo, Y = 2.", "line read to its end");
  // 端末で foo. を Ctrl+D で送り、もう 1 度 Ctrl+D で終わりを見せてから ; を打つ。返された字は無いので、; の行を
  // 捨てずに答えにする（L15 の Codex レビュー、敵対的レビュー A1）。
  const auto paused = talk_paused({"read(X), (Y = 1 ; Y = 2).\nfoo.", ";\n"});
  check_has(paused, "X = foo, Y = 2.", "reply after an end of input");
  // 答えの行が無ければ（入力の終わり）止める。
  const auto ended = talk_stdin({}, "read(X), (Y = 1 ; Y = 2).\nfoo.");
  check_has(ended, "X = foo, Y = 1.", "end of input after read/1");
  // 端末の -g も同じ促しを使う。
  const auto goal = talk_stdin({"-g", "read(X), (Y = 1 ; Y = 2)"}, "foo.\n;\n");
  check_has(goal, "X = foo, Y = 2.", "-g after read/1");
  const auto peeked = talk_stdin({"-g", "read(X), peek_char(_), (Y = 1 ; Y = 2)"}, "foo.\n;\nhalt.\n");
  check_has(peeked, "X = foo, Y = 2.", "peek preserves the origin of the returned newline");
  mosa_test::check(peeked.err.empty(), "peek after read: " + peeked.err);
  const auto crlf = talk_stdin({"-g", "read(X), peek_char(_), (Y = 1 ; Y = 2)"}, "foo.\r\n;\r\nhalt.\r\n");
  check_has(crlf, "X = foo, Y = 2.", "CR and LF belong to one returned line ending");
  const auto enter = talk_stdin({"-g", "peek_char(_), (Y = 1 ; Y = 2)"}, "\nZ = 3.\nhalt.\n");
  check_has(enter, "Y = 1.", "an ordinary peeked newline still stops");
  check_has(enter, "Z = 3.", "query after a peeked Enter");
}

// 再読み込みで複数行を give_back したとき、先読み行として捨てるのは終止符直後の行末 1 行分までに限り、
// 後続の ; 応答・2 行目の空行 Enter 停止・次の問い合わせ行を先読み扱いして捨てない（BUG-04 2次/3次レビュー M1・M2）。
void check_after_multiline_give_back() {
  const std::string pct_goal =
      "set_prolog_flag(char_conversion, on), char_conversion('\\xFFFD\\', '%'), "
      "set_prolog_flag(invalid_utf8, replace), read(A), (X = 1 ; X = 2 ; X = 3)";
  const auto multi = talk_stdin({"-g", pct_goal}, "\x80 /*\na.\n;\n;\nY = ok.\nhalt.\n");
  check_has(multi, "A = a, X = 3.", "multiline give_back reaches third answer");
  check_lacks(multi, "A = a, X = 2.", "multiline give_back does not stop at second answer");
  check_has(multi, "Y = ok.", "multiline give_back preserves next query");
  const auto same_line = talk_stdin({"-g", pct_goal}, "\x80 /*\na. ;\n;\nhalt.\n");
  check_has(same_line, "A = a, X = 3.", "same-line semicolon after multiline shrink");
  const auto crlf = talk_stdin({"-g", pct_goal}, "\x80 /*\na.\r\n;\r\n;\r\nhalt.\r\n");
  check_has(crlf, "A = a, X = 3.", "crlf multiline give_back reaches third answer");
  const auto cr_stop = talk_stdin({"-g", pct_goal}, "\x80 /*\na.\r\r\nY = ok.\r\nhalt.\r\n");
  check_has(cr_stop, "A = a, X = 1.", "cr line then empty crlf stops at first answer");
  check_lacks(cr_stop, "X = 2", "cr line then empty crlf does not advance");
  check_has(cr_stop, "Y = ok.", "cr line then empty crlf keeps next query");
  const auto space_cr_stop = talk_stdin({"-g", pct_goal}, "\x80 /*\na. \r\r\nY = ok.\r\nhalt.\r\n");
  check_has(space_cr_stop, "A = a, X = 1.", "space-cr line then empty crlf stops at first answer");
  check_has(space_cr_stop, "Y = ok.", "space-cr line then empty crlf keeps next query");
  const auto cr_semi = talk_stdin({"-g", pct_goal}, "\x80 /*\na.\r;\r\n;\r\nhalt.\r\n");
  check_has(cr_semi, "A = a, X = 3.", "cr line then semicolon reaches third answer");
  const std::string peek_goal =
      "set_prolog_flag(char_conversion, on), char_conversion('\\xFFFD\\', '%'), "
      "set_prolog_flag(invalid_utf8, replace), read(A), peek_char(_), (X = 1 ; X = 2 ; X = 3)";
  const auto peeked = talk_stdin({"-g", peek_goal}, "\x80 /*\na.\n;\n;\nhalt.\n");
  check_has(peeked, "A = a, X = 3.", "peek after multiline give_back keeps next replies");
  mosa_test::check(peeked.err.empty(), "peek after multiline give_back err: " + peeked.err);
  const std::string space_goal =
      "set_prolog_flag(char_conversion, on), char_conversion('\\xFFFD\\', ' '), "
      "set_prolog_flag(invalid_utf8, replace), read(A), (X = 1 ; X = 2 ; X = 3)";
  const auto trunc_stop = talk_stdin({"-g", space_goal}, "a.\xE3\r\r\nY = ok.\r\nhalt.\r\n");
  check_has(trunc_stop, "A = a, X = 1.", "truncated utf8 cr then empty crlf stops");
  check_has(trunc_stop, "Y = ok.", "truncated utf8 cr then empty crlf keeps next query");
}

// mosac build --interactive の実行ファイルは run_prepared_session で同じ促しを使う。
void check_prepared_session() {
  std::stringstream feed;
  feed << "read(X), (Y = 1 ; Y = 2).\nfoo.\n;\n";
  std::ostringstream out;
  {
    StdinScope scope(*feed.rdbuf());
    auto machine = mosa::Machine::create();
    (void)mosa::run_prepared_session(*machine, &out, nullptr);
  }
  mosa_test::check(out.str().find("X = foo, Y = 2.") != std::string::npos,
                   "prepared session after read/1: [" + out.str() + "]");
}

}  // namespace

int main() {
  check_semicolon_enter();
  check_goals_in_a_row();
  check_after_read();
  check_after_multiline_give_back();
  check_after_peek();
  check_prepared_session();
  return mosa_test::failures();
}
