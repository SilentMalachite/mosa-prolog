#include "harness.hpp"
#include "mosa/command_line.hpp"
#include "mosa/console.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

// SPEC 第4節。Windows のコンソールは UTF-16 で読む。その行を UTF-8 にする部分は OS に依らないので、どの OS でも試す。
void check_console_line_text() {
  const std::u16string oya = u"親(太郎).\r\n";
  mosa_test::check(mosa::console_line_text(oya) == std::optional<std::string>{"親(太郎).\n"}, "crlf to lf");
  const std::u16string yoshi = u"𠮷\n";
  mosa_test::check(mosa::console_line_text(yoshi) == std::optional<std::string>{"\xF0\xA0\xAE\xB7\n"}, "surrogate pair");
  const std::u16string lone{char16_t{0xD842}, u'a'};
  mosa_test::check(mosa::console_line_text(lone) == std::optional<std::string>{"\xEF\xBF\xBD" "a"}, "lone surrogate");
  const std::u16string ctrl_z{char16_t{0x1A}, u'\r', u'\n'};
  mosa_test::check(!mosa::console_line_text(ctrl_z).has_value(), "ctrl-z is end of input");
  const std::u16string bare_cr{u'a', u'\r', u'b'};
  mosa_test::check(mosa::console_line_text(bare_cr) == std::optional<std::string>{"a\rb"}, "lone cr kept");
}

// Windows の引数（GetCommandLineW を split_command_line で分けた物）も UTF-16。行の扱いを持たない素の変換（計画 Task 15b）。
void check_utf8_from_utf16() {
  mosa_test::check(mosa::utf8_from_utf16(u"日本語の引数.pl") == "日本語の引数.pl", "bmp");
  mosa_test::check(mosa::utf8_from_utf16(u"𠮷") == "\xF0\xA0\xAE\xB7", "surrogate pair");
  const std::u16string lone{u'a', char16_t{0xDC00}};
  mosa_test::check(mosa::utf8_from_utf16(lone) == "a\xEF\xBF\xBD", "lone low surrogate");
  mosa_test::check(mosa::utf8_from_utf16(u"a\r\n") == "a\r\n", "crlf kept");
  const std::u16string ctrl_z{char16_t{0x1A}};
  mosa_test::check(mosa::utf8_from_utf16(ctrl_z) == "\x1A", "ctrl-z is a character");
}

// ctest の標準入力はコンソールではない。どの OS でも呼び手は今の読み取りに戻る。
void check_not_console() {
  mosa::prepare_console();
  mosa::prepare_console();
  mosa_test::check(!mosa::read_console_line().has_value(), "stdin under ctest is not a console");
}

// L-10: GetCommandLineW が空または個数不一致のときは argv へ安全に戻る。
void check_command_line_from_wide() {
  using Args = std::vector<std::string>;
  std::string prog = "fallback_prog";
  std::string arg1 = "fallback_arg";
  std::array<char*, 2> argv{prog.data(), arg1.data()};
  mosa_test::check(mosa::split_command_line(u"").empty(), "empty command line splits to empty");
  mosa_test::check(mosa::command_line_from_wide(u"", 1, argv.data()) == Args{"fallback_prog"},
                   "empty wide command line falls back to argv");
  mosa_test::check(mosa::command_line_from_wide(u"only_one", 2, argv.data()) == Args{"fallback_prog", "fallback_arg"},
                   "mismatched wide command line falls back to argv");
  mosa_test::check(mosa::command_line_from_wide(u"prog \"日本語\"\"引\"", 2, argv.data()) == Args{"prog", "日本語\"引"},
                   "wide command line decodes UTF-16 and doubled quotes");
  mosa_test::check(mosa::command_line_from_wide(u"prog", 0, argv.data()).empty(), "argc == 0 returns empty");
}

// ctest が渡す引数は ASCII だけ。どの OS でも argv と同じ並びが返る。日本語の引数は mosa_japanese_arg で見る。
void check_command_line(int argc, char** argv) {
  const std::vector<std::string> args = mosa::command_line_utf8(argc, argv);
  bool same = args.size() == static_cast<std::size_t>(argc);
  for (std::size_t index = 0; same && index < args.size(); ++index) same = args[index] == argv[index];
  mosa_test::check(same, "command line matches argv");
}

// レビュー L-38 の 5。Windows のコマンドラインは CRT（2008 以降）と同じ規則で分ける。例は Microsoft の文書
// 「Parsing C++ command-line arguments」の表から取った。分け方は OS に依らないので、どの OS でも試す。
void check_split_command_line() {
  using Args = std::vector<std::u16string>;
  mosa_test::check(mosa::split_command_line(u"prog \"abc\" d e") == Args{u"prog", u"abc", u"d", u"e"}, "quoted");
  mosa_test::check(mosa::split_command_line(u"prog a\\\\b d\"e f\"g h") == Args{u"prog", u"a\\\\b", u"de fg", u"h"},
                   "backslashes before a letter");
  mosa_test::check(mosa::split_command_line(u"prog a\\\\\\\"b c d") == Args{u"prog", u"a\\\"b", u"c", u"d"},
                   "odd backslashes and a quote");
  mosa_test::check(mosa::split_command_line(u"prog a\\\\\\\\\"b c\" d e") == Args{u"prog", u"a\\\\b c", u"d", u"e"},
                   "even backslashes and a quote");
  mosa_test::check(mosa::split_command_line(u"prog a\"b\"\" c d") == Args{u"prog", u"ab\" c d"}, "doubled quote inside quotes");
  mosa_test::check(mosa::split_command_line(u"\"C:\\a b\\p.exe\" x") == Args{u"C:\\a b\\p.exe", u"x"},
                   "program name keeps backslashes");
  mosa_test::check(mosa::split_command_line(u"prog  \"\"  x ") == Args{u"prog", u"", u"x"}, "empty argument");
}

// BUG-04 2次レビュー M1: lookahead=false で戻した後続行は先読み行として捨てられず、後続の get で順に取り出せる。
void check_returned_lookahead() {
  mosa::standard_input_unget('\n', false);
  mosa::standard_input_unget(';', false);
  mosa_test::check(!mosa::standard_input_has_returned(), "plain unget is not lookahead");
  mosa::standard_input_unget('\n', true);
  mosa::standard_input_unget(' ', true);
  mosa_test::check(mosa::standard_input_has_returned(), "lookahead unget marks returned");
  mosa::standard_input_drop_returned_line();
  mosa_test::check(!mosa::standard_input_has_returned(), "drop_returned_line stops at lookahead boundary");
  mosa_test::check(mosa::standard_input_get() == ';', "plain unget semicolon preserved");
  mosa_test::check(mosa::standard_input_get() == '\n', "plain unget newline preserved");
  // 先読みの上に後続行を積んだ場合も、下に埋まった古い先読みは先読みではなくなる。
  mosa::standard_input_unget('x', true);
  mosa::standard_input_unget('y', false);
  mosa_test::check(!mosa::standard_input_has_returned(), "plain unget clears buried lookahead");
  mosa_test::check(mosa::standard_input_get() == 'y' && mosa::standard_input_get() == 'x',
                   "buried bytes still read in lifo order");
}

int main(int argc, char** argv) {
  check_command_line(argc, argv);
  check_console_line_text();
  check_utf8_from_utf16();
  check_not_console();
  check_split_command_line();
  check_command_line_from_wide();
  check_returned_lookahead();
  return mosa_test::failures();
}
