#include "mosa/lexer.hpp"

#include "../core/utf8.hpp"
#include "mosa/bigint.hpp"
#include "mosa/char_class.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace mosa {
namespace {

int digit_value(char32_t code, int base) {
  int value = -1;
  if (code >= U'0' && code <= U'9') value = static_cast<int>(code - U'0');
  else if (code >= U'a' && code <= U'f') value = static_cast<int>(code - U'a') + 10;
  else if (code >= U'A' && code <= U'F') value = static_cast<int>(code - U'A') + 10;
  if (value < 0 || value >= base) return -1;
  return value;
}

// 乗算の前に int64 の最大値を見る。越えた大きさは Big にし（ADR 0025）、浮動小数にはしない。2^63 も越えた側に入れ、
// - の後ろの min_integer は読む側が Big の符号を反転して正規化する（6.3.4.1）。
constexpr auto kMaxMagnitude = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());

bool push_digit(std::uint64_t& value, int base, int digit) {
  const auto add = static_cast<std::uint64_t>(digit);
  if (value > (kMaxMagnitude - add) / static_cast<std::uint64_t>(base)) return false;
  value = value * static_cast<std::uint64_t>(base) + add;
  return true;
}

bool code_point_ok(char32_t value) {
  return value <= 0x10FFFFU && (value < 0xD800U || value > 0xDFFFU);
}

std::optional<char32_t> symbolic_escape(char32_t code) {
  switch (code) {
    case U'a':
      return U'\u0007';
    case U'b':
      return U'\u0008';
    // 0'\e 0'\d 0'\s は Logtalk の名前。\n と \t の符号位置は変えない。
    case U'd':
      return U'\u007F';
    case U'e':
      return U'\u001B';
    case U'f':
      return U'\u000C';
    case U'n':
      return U'\n';
    case U'r':
      return U'\r';
    case U's':
      return U'\u0020';
    case U't':
      return U'\t';
    case U'v':
      return U'\u000B';
    case U'\\':
      return U'\\';
    case U'\'':
      return U'\'';
    case U'"':
      return U'"';
    case U'`':
      return U'`';
    default:
      return std::nullopt;
  }
}

// 拒むのは生の改行とタブだけ。垂直タブや改ページはここではない。
// CR LF は advance が 1 改行として両方消費する。LF だけ拒むと CR が改行を飲み込む。
bool raw_quote_break(char32_t code) {
  return code == U'\n' || code == U'\r' || code == U'\t';
}

// from_chars が範囲外と言った値の向きを、最初の 0 でない数字の桁と指数の和の符号で決める。指数の符号だけでは、
// 仮数部が 300 桁を超えると向きを誤る（M2 の敵対的レビュー A1/A2）。範囲外の値の桁は ±300 を超えるので、指数は
// 十億で頭打ちにしても符号は変わらない。clean は区切りの _ を除いた浮動小数点数の綴りである。
bool above_double(std::string_view clean) {
  const std::size_t mark = clean.find_first_of("eE");
  const std::string_view mantissa = clean.substr(0, mark);
  const std::size_t point = std::min(mantissa.find('.'), mantissa.size());
  const std::size_t first = mantissa.find_first_not_of("0.");
  if (first == std::string_view::npos) return false;
  const auto gap = [](std::size_t from, std::size_t to) { return static_cast<std::int64_t>(to - from); };
  std::int64_t place = first < point ? gap(first, point) - 1 : -gap(point, first);
  if (mark == std::string_view::npos) return place > 0;
  std::string_view exponent = clean.substr(mark + 1);
  const bool negative = exponent.starts_with('-');
  if (exponent.starts_with('-') || exponent.starts_with('+')) exponent.remove_prefix(1);
  constexpr std::int64_t cap = 1'000'000'000;
  std::int64_t value = 0;
  for (const char digit : exponent) value = std::min(cap, value * 10 + (digit - '0'));
  place += negative ? -value : value;
  return place > 0;
}

// scan_word が名前や変数を続ける字。数の後ろの Inf と NaN が長い名前の頭なら特別な字句にしない。
bool word_char(char32_t code) {
  const CharClass cls = classify(code);
  return cls == CharClass::Small || cls == CharClass::Capital || cls == CharClass::Underline ||
         cls == CharClass::Digit || cls == CharClass::Mark;
}

std::string without_separators(const std::string& spelling) {
  std::string clean;
  clean.reserve(spelling.size());
  for (const char ch : spelling) {
    if (ch != '_') clean.push_back(ch);
  }
  return clean;
}

// 指数の無い `<桁>.<桁>` の値が 1.0 以上 2.0 未満か。double に丸めると 1.99999999999999999 が 2.0 に、
// 0.99999999999999999 が 1.0 になって判定が逆になるので、整数部の桁で決める（L22 の Codex レビュー）。
bool one_point_mantissa(const std::string& spelling) {
  const std::string clean = without_separators(spelling);
  const std::string_view whole = std::string_view{clean}.substr(0, clean.find('.'));
  const std::size_t first = whole.find_first_not_of('0');
  return first != std::string_view::npos && whole.substr(first) == "1";
}

}  // namespace

Scan Lexer::scan_number() {
  const Place start = here();
  const SourceChar first = peek_char();
  if (first.code != U'0') return scan_decimal(start);
  // 0 と次の字は写した後の字で見て、写す前の字の幅で進む。char_conversion で ０ や ’ や ｘ を写すと、3 バイトの字が
  // 0 や ' や x になる。前は 1 バイトずつ見て、字の途中を読んだ（レビュー M-05、7.11）。
  const SourceChar second = peek_char_at(index_ + first.bytes);
  if (!second.valid) return scan_decimal(start);
  if (second.code == U'\'') return scan_char_code(first, second, start);
  // 0b 0o 0x は小文字だけ。0X10 は十進の 0 と変数 X10 に分かれる。
  int base = 0;
  if (second.code == U'b') base = 2;
  else if (second.code == U'o') base = 8;
  else if (second.code == U'x') base = 16;
  if (base == 0 || !radix_ready(base, first.bytes + second.bytes)) return scan_decimal(start);
  return scan_radix(base, first, second, start);
}

bool Lexer::radix_ready(int base, std::size_t prefix_bytes) const {
  const SourceChar digit = peek_char_at(index_ + prefix_bytes);
  return digit.valid && digit_value(digit.code, base) >= 0;
}

std::optional<bool> Lexer::fraction_follows() const {
  const SourceChar dot = peek_char();
  if (!dot.valid || dot.code != U'.') return false;
  const SourceChar after = peek_char_at(index_ + dot.bytes);
  // `_` は桁と桁の間だけ置く。小数点の隣は別トークンに分けず、数の失敗にする。
  if (after.valid && after.code == U'_') return std::nullopt;
  return after.valid && digit_value(after.code, 10) >= 0;
}

Scan Lexer::scan_decimal(Place start) {
  const Digits whole = read_digits(10);
  if (whole.bad_separator) return fail_at(SyntaxReason::UnexpectedToken, whole.spelling, start);
  const std::optional<bool> fraction = fraction_follows();
  if (!fraction.has_value()) {
    return fail_at(SyntaxReason::UnexpectedToken, whole.spelling + "._", start);
  }
  if (*fraction) return finish_float(whole.spelling, start);
  return integer_token(whole, 10, start);
}

// 溢れた桁の並びは、ここで綴り全体から Big に読み直す。read_digits で読むと、整数部が長い浮動小数点数でも Big を
// 作ってしまう。桁の検査は read_digits が base で済ませているので、parse_magnitude が拒むのは綴りの取り違えだけで、
// そのときも黙って 0 にせず構文の誤りにする（ADR 0025）。
Scan Lexer::integer_token(const Digits& digits, int base, Place start) {
  if (!digits.overflow) {
    Scan scan = token_at(TokenKind::Integer, start);
    scan.token.integer = static_cast<std::int64_t>(digits.value);
    return scan;
  }
  std::optional<BigInt> magnitude = parse_magnitude(without_separators(digits.spelling), static_cast<unsigned>(base));
  if (!magnitude) return fail_at(SyntaxReason::UnexpectedToken, digits.spelling, start);
  Scan scan = token_at(TokenKind::Integer, start);
  scan.token.big = std::move(magnitude);
  return scan;
}

Scan Lexer::scan_radix(int base, SourceChar zero, SourceChar mark, Place start) {
  advance(zero.code, zero.bytes);
  advance(mark.code, mark.bytes);
  const Digits digits = read_digits(base);
  std::string spelling;
  spelling.push_back('0');
  spelling.push_back(static_cast<char>(mark.code));
  spelling += digits.spelling;
  if (digits.bad_separator || !digits.any) {
    return fail_at(SyntaxReason::UnexpectedToken, std::move(spelling), start);
  }
  return integer_token(digits, base, start);
}

// 0'\<不正文字> の失敗後に不正文字を残すと、absorb_full_stop で '+.' が 1 トークン化したり
// '%' や '「' 等が終止符を飲み込んだりするため、改行と終止符本体を除いて 1 文字だけ消費する。
void Lexer::consume_bad_char_escape_tail() {
  if (index_ >= source_.size()) return;
  const SourceChar raw_ch = peek_char();
  if (!raw_ch.valid || raw_ch.code == U'\n' || raw_ch.code == U'\r') return;
  {
    const FlagScope unraw(raw_, false);
    const SourceChar out = peek_char();
    if (!out.valid || ends_clause(out)) return;
  }
  advance(raw_ch.code, raw_ch.bytes);
}

Scan Lexer::scan_char_code(SourceChar zero, SourceChar mark, Place start) {
  advance(zero.code, zero.bytes);
  advance(mark.code, mark.bytes);
  // 引用の中と同じく本体とエスケープには文字変換も全角記号の置き換えもかけない。
  const FlagScope raw(raw_, true);
  if (index_ >= source_.size()) return fail_at(SyntaxReason::UnexpectedToken, "0'", start);
  const SourceChar ch = peek_char();
  if (!ch.valid) return fail_at(SyntaxReason::InvalidUtf8, {}, here());
  char32_t value = 0;
  if (ch.code == U'\\') {
    bool closed = false;
    if (const std::optional<Scan> error = append_escape(nullptr, &value, &closed)) {
      if (!closed && error->failure && error->failure->reason == SyntaxReason::BadEscape) {
        consume_bad_char_escape_tail();
      }
      return *error;
    }
  } else if (raw_quote_break(ch.code)) {
    // 拒む字は引用の中と同じ（6.4.2.1 の single quoted character に空白より外の配置文字は無い）。理由は
    // number_codes/2 の 0'<TAB> と揃えて unexpected_token にする（レビュー L-09）。
    return fail_at(SyntaxReason::UnexpectedToken, "0'", start);
  } else if (ch.code == U'\'') {
    // 次も引用符なら ISO の二つ。そうでなければ一つ。どちらも 39 で、終止符は引用に入らない。
    advance(ch.code, ch.bytes);
    const SourceChar second = peek_char();
    if (second.valid && second.code == U'\'') advance(second.code, second.bytes);
    value = U'\'';
  } else {
    value = ch.code;
    advance(ch.code, ch.bytes);
  }
  Scan scan = token_at(TokenKind::Integer, start);
  scan.token.integer = static_cast<std::int64_t>(value);
  return scan;
}

Lexer::Digits Lexer::read_digits(int base) {
  Digits out;
  while (index_ < source_.size()) {
    const SourceChar ch = peek_char();
    if (!ch.valid) break;
    const int digit = digit_value(ch.code, base);
    if (digit >= 0) {
      out.any = true;
      out.spelling.push_back(static_cast<char>(ch.code));
      if (!out.overflow) out.overflow = !push_digit(out.value, base, digit);
      advance(ch.code, ch.bytes);
      continue;
    }
    // _ は同じ基数の桁と桁の間だけ。末尾や連続は、そこまで読んだ綴りで失敗する。
    if (ch.code != U'_') break;
    const SourceChar after = peek_char_at(index_ + ch.bytes);
    const int next = after.valid ? digit_value(after.code, base) : -1;
    out.spelling.push_back('_');
    advance(ch.code, ch.bytes);
    if (next < 0) {
      out.bad_separator = true;
      break;
    }
  }
  return out;
}

Scan Lexer::finish_float(std::string spelling, Place start) {
  const SourceChar dot = peek_char();
  advance(dot.code, dot.bytes);
  spelling.push_back('.');
  const Digits fraction = read_digits(10);
  spelling += fraction.spelling;
  if (fraction.bad_separator || !fraction.any) {
    return fail_at(SyntaxReason::UnexpectedToken, std::move(spelling), start);
  }
  if (std::optional<Scan> special = take_special(spelling, start)) return std::move(*special);
  if (const std::optional<Scan> error = take_exponent(spelling, start)) return *error;
  return make_float(spelling, start);
}

// 13211-1 に無い字句。SWI-Prolog と ECLiPSe（Schimpf の提案）の 1.0Inf と 1.5NaN を読み、writer の字面を読み戻す
// （レビュー L22、iso-notes 6.4.5）。ISO では数の直後に変数が来て必ず構文の誤りになる綴りなので、正しい ISO の
// テキストの意味は変わらない。Inf の前は SWI と同じくどの桁でもよく、NaN の前は SWI の書く 1.xxx だけを受ける。
// 名前が続く 1.0Info や 2.0NaN は今までどおり数と変数に分ける。
std::optional<Scan> Lexer::take_special(const std::string& spelling, Place start) {
  constexpr std::u32string_view kInf = U"Inf";
  constexpr std::u32string_view kNaN = U"NaN";
  std::u32string_view word;
  std::size_t look = index_;
  for (const std::u32string_view candidate : {kInf, kNaN}) {
    std::size_t at = index_;
    bool matches = true;
    for (const char32_t expected : candidate) {
      const SourceChar ch = peek_char_at(at);
      if (!ch.valid || ch.code != expected) {
        matches = false;
        break;
      }
      at += ch.bytes;
    }
    if (matches) {
      word = candidate;
      look = at;
      break;
    }
  }
  if (word.empty()) return std::nullopt;
  const SourceChar after = peek_char_at(look);
  if (after.valid && word_char(after.code)) return std::nullopt;
  double value = std::numeric_limits<double>::infinity();
  if (word == kNaN) {
    if (!one_point_mantissa(spelling)) return std::nullopt;
    value = std::numeric_limits<double>::quiet_NaN();
  }
  while (index_ < look) {
    const SourceChar ch = peek_char();
    advance(ch.code, ch.bytes);
  }
  Scan scan = token_at(TokenKind::Float, start);
  scan.token.floating = value;
  return scan;
}

std::optional<Scan> Lexer::take_exponent(std::string& spelling, Place start) {
  if (index_ >= source_.size()) return std::nullopt;
  const SourceChar mark = peek_char();
  if (!mark.valid || (mark.code != U'e' && mark.code != U'E')) return std::nullopt;
  std::size_t look = index_ + mark.bytes;
  char sign = 0;
  if (look < source_.size()) {
    const SourceChar maybe = peek_char_at(look);
    if (maybe.valid && (maybe.code == U'+' || maybe.code == U'-')) {
      sign = static_cast<char>(maybe.code);
      look += maybe.bytes;
    }
  }
  const SourceChar digit = peek_char_at(look);
  // 指数記号やその符号の隣の `_` も桁の間ではない。指数を捨てて名前にしない。
  if (digit.valid && digit.code == U'_') {
    spelling.push_back(static_cast<char>(mark.code));
    if (sign != 0) spelling.push_back(sign);
    spelling.push_back('_');
    return fail_at(SyntaxReason::UnexpectedToken, spelling, start);
  }
  if (!digit.valid || digit_value(digit.code, 10) < 0) return std::nullopt;
  advance(mark.code, mark.bytes);
  spelling.push_back(static_cast<char>(mark.code));
  if (sign != 0) {
    const SourceChar signed_mark = peek_char();
    advance(signed_mark.code, signed_mark.bytes);
    spelling.push_back(sign);
  }
  const Digits exp = read_digits(10);
  spelling += exp.spelling;
  if (exp.bad_separator || !exp.any) {
    return fail_at(SyntaxReason::UnexpectedToken, spelling, start);
  }
  return std::nullopt;
}

Scan Lexer::make_float(const std::string& spelling, Place start) {
  const std::string clean = without_separators(spelling);
  double value = 0;
  const char* const first = clean.data();
  const char* const last = first + clean.size();
  const std::from_chars_result parsed = std::from_chars(first, last, value);
  if (parsed.ec == std::errc::result_out_of_range) {
    // 上位の溢れを inf にすると float_overflow=error のもとで評価されずに残り、inf.0 は読み戻せない（レビュー M2、
    // iso-notes 6.4.5 の A）。下位の溢れは今までどおり 0.0 にする。
    if (above_double(clean)) return fail_at(SyntaxReason::FloatOverflow, spelling, start);
    value = 0;
  } else if (parsed.ec != std::errc{} || parsed.ptr != last) {
    return fail_at(SyntaxReason::UnexpectedToken, spelling, start);
  }
  Scan scan = token_at(TokenKind::Float, start);
  scan.token.floating = value;
  return scan;
}

Scan Lexer::scan_quoted() {
  const Place start = here();
  const SourceChar opener = peek_char();
  // 「 は 」で閉じ、中は ' と同じ規則（iso-notes 第4節「…」の決定 A）。
  const char32_t quote = opener.code == U'「' ? U'」' : opener.code;
  std::string opener_text;
  append_utf8_code(opener_text, opener.code);
  advance(opener.code, opener.bytes);
  return quoted_body(quote, start, opener_text);
}

Scan Lexer::quoted_body(char32_t quote, Place start, const std::string& opener_text) {
  const FlagScope raw(raw_, true);
  std::string text;
  // 閉じ引用符を次の引用の始まりと誤認すると、読み飛ばしが後続の項や入力待ちにまで及ぶ。
  // 最初の誤りを覚え、二重の引用符とエスケープは正常時と同じ規則で通る。
  std::optional<Scan> first_error;
  bool ended_quote = false;
  unit_ = index_;
  while (index_ < source_.size()) {
    unit_ = index_;
    const SourceChar ch = peek_char();
    if (!ch.valid) {
      if (!first_error) first_error = fail_at(SyntaxReason::InvalidUtf8, {}, here());
      static_cast<void>(skip_one());
      continue;
    }
    if (ch.code == quote) {
      const SourceChar doubled = peek_char_at(index_ + ch.bytes);
      if (doubled.valid && doubled.code == quote) {
        append_utf8_code(text, quote);
        advance(ch.code, ch.bytes);
        advance(doubled.code, doubled.bytes);
        continue;
      }
      advance(ch.code, ch.bytes);
      if (first_error) {
        ended_quote = true;
        break;
      }
      const TokenKind kind = quote == U'\'' || quote == U'」' ? TokenKind::Name : TokenKind::String;
      return token_at(kind, start, std::move(text));
    }
    if (ch.code == U'\\') {
      const auto error = append_escape(&text, nullptr);
      if (error && !first_error) first_error = error;
      continue;
    }
    // 行継続はバックスラッシュ側で消す。ここはバックスラッシュのない改行とタブだけ。
    if (raw_quote_break(ch.code)) {
      // トークンはその字そのもの。名前を付けるのは表示の側（messages_*.pl）。
      if (!first_error) first_error = fail_at(SyntaxReason::IllegalCharacter, ch.code == U'\t' ? "\t" : "\n", here());
      if (ch.code != U'\t') {
        ended_quote = true;
        break;
      }
    }
    if (!first_error) append_utf8_code(text, ch.code);
    advance(ch.code, ch.bytes);
  }
  if (!ended_quote) {
    cut_ = Inside::Quote;
    cut_quote_ = quote;
  }
  if (first_error) {
    failure_ = first_error;
    return *first_error;
  }
  return fail_at(SyntaxReason::UnterminatedQuote, opener_text, start);
}

std::optional<Scan> Lexer::append_escape(std::string* text, char32_t* code, bool* closed_escape) {
  const Place start = here();
  const SourceChar slash = peek_char();
  advance(slash.code, slash.bytes);
  if (index_ >= source_.size()) return fail_at(SyntaxReason::BadEscape, "\\", start);
  const SourceChar next = peek_char();
  if (!next.valid) return fail_at(SyntaxReason::InvalidUtf8, {}, here());
  if (next.code == U'\n' || next.code == U'\r') {
    // 0' は 1 文字が要る。行継続は文字を残さないので、文字コードでは不正。
    if (code != nullptr) return fail_at(SyntaxReason::BadEscape, "\\", start);
    return escape_continuation();
  }
  if (const std::optional<char32_t> simple = symbolic_escape(next.code)) {
    advance(next.code, next.bytes);
    emit_code(text, code, *simple);
    return std::nullopt;
  }
  if (next.code == U'x') return escape_hex_run(text, code, start, closed_escape);
  if (next.code == U'u') return escape_hex_exact(text, code, start, 4, closed_escape);
  if (next.code == U'U') return escape_hex_exact(text, code, start, 8, closed_escape);
  if (digit_value(next.code, 8) >= 0) return escape_octal(text, code, start, closed_escape);
  return fail_at(SyntaxReason::BadEscape, "\\", start);
}

std::optional<Scan> Lexer::escape_continuation() {
  const SourceChar br = peek_char();
  // 8.16.1.4 はバックスラッシュと改行だけを消す。直後の空白はアトムに残る。
  advance(br.code, br.bytes);
  return std::nullopt;
}

std::optional<Scan> Lexer::escape_hex_exact(std::string* text, char32_t* code, Place start, int count,
                                            bool* closed_escape) {
  const SourceChar marker = peek_char();
  advance(marker.code, marker.bytes);
  char32_t value = 0;
  bool overflow = false;
  for (int i = 0; i < count; ++i) {
    if (index_ >= source_.size()) return fail_at(SyntaxReason::BadEscape, "\\", start);
    const SourceChar ch = peek_char();
    if (!ch.valid) return fail_at(SyntaxReason::InvalidUtf8, {}, here());
    const int digit = digit_value(ch.code, 16);
    if (digit < 0) return fail_at(SyntaxReason::BadEscape, "\\", start);
    const auto unit = static_cast<char32_t>(digit);
    if (!overflow) {
      if (value > (char32_t{0x10FFFF} - unit) / 16) overflow = true;
      else value = static_cast<char32_t>(value * 16 + unit);
    }
    advance(ch.code, ch.bytes);
  }
  if (closed_escape != nullptr) *closed_escape = true;
  if (overflow || !code_point_ok(value)) return fail_at(SyntaxReason::BadEscape, "\\", start);
  emit_code(text, code, value);
  return std::nullopt;
}

std::optional<Scan> Lexer::escape_hex_run(std::string* text, char32_t* code, Place start, bool* closed_escape) {
  const SourceChar marker = peek_char();
  advance(marker.code, marker.bytes);
  char32_t value = 0;
  bool any = false;
  bool overflow = false;
  while (index_ < source_.size()) {
    const SourceChar ch = peek_char();
    if (!ch.valid) return fail_at(SyntaxReason::InvalidUtf8, {}, here());
    if (ch.code == U'\\') {
      // 不正値や桁あふれでも閉じ \ まで消費し、引用の閉じクォート消失や 0'\...\ の \. 結合を防ぐ。
      advance(ch.code, ch.bytes);
      if (closed_escape != nullptr) *closed_escape = true;
      if (!any || overflow || !code_point_ok(value)) return fail_at(SyntaxReason::BadEscape, "\\", start);
      emit_code(text, code, value);
      return std::nullopt;
    }
    const int digit = digit_value(ch.code, 16);
    if (digit < 0) return fail_at(SyntaxReason::BadEscape, "\\", start);
    const auto unit = static_cast<char32_t>(digit);
    if (!overflow) {
      if (value > (char32_t{0x10FFFF} - unit) / 16) overflow = true;
      else value = static_cast<char32_t>(value * 16 + unit);
    }
    advance(ch.code, ch.bytes);
    any = true;
  }
  return fail_at(SyntaxReason::BadEscape, "\\", start);
}

// 6.4.2.1 の 8 進のエスケープは \ で閉じるまでの桁をいくつでも取る（\x...\ と同じ）。前は 3 桁で止め、'\0101\' と
// あ の '\30102\' を bad_escape にした（レビュー M-07）。U+10FFFF を超える値も閉じ \ まで消費してから断る。
std::optional<Scan> Lexer::escape_octal(std::string* text, char32_t* code, Place start, bool* closed_escape) {
  char32_t value = 0;
  bool any = false;
  bool overflow = false;
  while (index_ < source_.size()) {
    const SourceChar ch = peek_char();
    if (!ch.valid) return fail_at(SyntaxReason::InvalidUtf8, {}, here());
    const int digit = digit_value(ch.code, 8);
    if (digit < 0) break;
    const auto unit = static_cast<char32_t>(digit);
    if (!overflow) {
      if (value > (char32_t{0x10FFFF} - unit) / 8) overflow = true;
      else value = static_cast<char32_t>(value * 8 + unit);
    }
    advance(ch.code, ch.bytes);
    any = true;
  }
  if (index_ >= source_.size()) return fail_at(SyntaxReason::BadEscape, "\\", start);
  const SourceChar tail = peek_char();
  if (!tail.valid) return fail_at(SyntaxReason::InvalidUtf8, {}, here());
  if (tail.code != U'\\') return fail_at(SyntaxReason::BadEscape, "\\", start);
  advance(tail.code, tail.bytes);
  if (closed_escape != nullptr) *closed_escape = true;
  if (!any || overflow || !code_point_ok(value)) return fail_at(SyntaxReason::BadEscape, "\\", start);
  emit_code(text, code, value);
  return std::nullopt;
}

void Lexer::emit_code(std::string* text, char32_t* code, char32_t value) {
  if (code != nullptr) *code = value;
  if (text != nullptr) append_utf8_code(*text, value);
}

}  // namespace mosa
