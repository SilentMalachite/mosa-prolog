#include "mosa/lexer.hpp"

#include "../core/utf8.hpp"
#include "mosa/char_class.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace mosa {
namespace {

struct Decoded {
  char32_t code = 0;
  std::size_t bytes = 0;
  bool valid = false;
};

int utf8_continuation(std::string_view source, std::size_t index) {
  if (index >= source.size()) return -1;
  const auto byte = static_cast<unsigned char>(source[index]);
  if ((byte & 0xC0U) != 0x80U) return -1;
  return static_cast<int>(byte & 0x3FU);
}

Decoded decoded_ok(char32_t code, std::size_t bytes) { return Decoded{code, bytes, true}; }

Decoded decode_two(unsigned char lead, std::string_view source, std::size_t index) {
  const int next = utf8_continuation(source, index + 1);
  if (next < 0) return {};
  const auto code = static_cast<char32_t>((lead & 0x1FU) << 6) | static_cast<char32_t>(next);
  return decoded_ok(code, 2);
}

// 過剰な 3 バイト列とサロゲートは Unicode スカラー値ではない。
Decoded decode_three(unsigned char lead, std::string_view source, std::size_t index) {
  const int c1 = utf8_continuation(source, index + 1);
  const int c2 = utf8_continuation(source, index + 2);
  if (c1 < 0 || c2 < 0) return {};
  if (lead == 0xE0U && c1 < 0x20) return {};
  if (lead == 0xEDU && c1 >= 0x20) return {};
  const auto code = static_cast<char32_t>((lead & 0x0FU) << 12) | (static_cast<char32_t>(c1) << 6) |
                    static_cast<char32_t>(c2);
  return decoded_ok(code, 3);
}

Decoded decode_four(unsigned char lead, std::string_view source, std::size_t index) {
  const int c1 = utf8_continuation(source, index + 1);
  const int c2 = utf8_continuation(source, index + 2);
  const int c3 = utf8_continuation(source, index + 3);
  if (c1 < 0 || c2 < 0 || c3 < 0) return {};
  if (lead == 0xF0U && c1 < 0x10) return {};
  if (lead == 0xF4U && c1 >= 0x10) return {};
  const auto code = (static_cast<char32_t>(lead & 0x07U) << 18) | (static_cast<char32_t>(c1) << 12) |
                    (static_cast<char32_t>(c2) << 6) | static_cast<char32_t>(c3);
  if (code > 0x10FFFFU) return {};
  return decoded_ok(code, 4);
}

// end の直前の字の先頭。継続バイトを 3 つまで戻る。壊れた並びでは先頭を取り違えるが、そのときは decode が失敗する。
std::size_t scalar_start(std::string_view source, std::size_t end) {
  std::size_t at = end;
  for (int step = 0; step < 4 && at > 0; ++step) {
    --at;
    if ((static_cast<unsigned char>(source[at]) & 0xC0U) != 0x80U) return at;
  }
  return at;
}

Decoded decode_utf8(std::string_view source, std::size_t index) {
  if (index >= source.size()) return {};
  const auto lead = static_cast<unsigned char>(source[index]);
  if (lead <= 0x7FU) return decoded_ok(lead, 1);
  if (lead >= 0xC2U && lead <= 0xDFU) return decode_two(lead, source, index);
  if (lead >= 0xE0U && lead <= 0xEFU) return decode_three(lead, source, index);
  if (lead >= 0xF0U && lead <= 0xF4U) return decode_four(lead, source, index);
  return {};
}

// 末尾で切れた未完結の有効 UTF-8 プレフィックスは次バイト到着で正常文字になり得るため valid = false のまま待つ。
// 既に不正が確定した並び（RFC 3629 表 3-7 の maximal subpart）は U+FFFD とし、確定に要した末尾位置を返す。
struct ConfirmedInvalid {
  std::size_t bytes = 0;
  std::size_t confirmed_end = 0;
  bool confirmed = false;
};

ConfirmedInvalid confirm_invalid_utf8(std::string_view source, std::size_t index) {
  const auto lead = static_cast<unsigned char>(source[index]);
  std::size_t need = 0;
  unsigned char low = 0x80U;
  unsigned char high = 0xBFU;
  if (lead >= 0xC2U && lead <= 0xDFU) {
    need = 2;
  } else if (lead >= 0xE0U && lead <= 0xEFU) {
    need = 3;
    if (lead == 0xE0U) low = 0xA0U;
    if (lead == 0xEDU) high = 0x9FU;
  } else if (lead >= 0xF0U && lead <= 0xF4U) {
    need = 4;
    if (lead == 0xF0U) low = 0x90U;
    if (lead == 0xF4U) high = 0x8FU;
  } else {
    return ConfirmedInvalid{1, index + 1, true};
  }
  std::size_t taken = 1;
  while (taken < need && index + taken < source.size()) {
    const auto unit = static_cast<unsigned char>(source[index + taken]);
    if (unit < low || unit > high) break;
    low = 0x80U;
    high = 0xBFU;
    ++taken;
  }
  if (index + taken >= source.size()) return {};
  return ConfirmedInvalid{taken, index + taken + 1, true};
}

}  // namespace

Lexer::Lexer(std::string_view source, const CharConv* conv) : source_(source), conv_(conv) {}

Scan Lexer::next() {
  // 失敗を残す。不正バイトを消費した次の next も同じ失敗を返すため。
  if (failure_) return *failure_;
  skip_bom();
  attempt_ = index_;
  const std::size_t before = index_;
  if (const std::optional<Scan> stopped = skip_ignorable()) return *stopped;
  // 空白や注釈の直後の不正文字／不正 UTF-8 でも 1 字捨てられるよう、トークン開始位置で attempt_ を更新する（L-5）。
  attempt_ = index_;
  // 名前と '(' の間の空白は、関数表記と前置演算子の引数を分ける。
  layout_before_ = index_ != before;
  if (index_ >= source_.size()) return token_at(TokenKind::End, here());
  const SourceChar ch = peek_char();
  if (!ch.valid) return fail_at(SyntaxReason::InvalidUtf8, {}, here());
  if (fullwidth_ && ch.code == U'「') return scan_quoted();
  switch (classify(ch.code)) {
    case CharClass::Small:
      return scan_word(TokenKind::Name);
    case CharClass::Capital:
    case CharClass::Underline:
      return scan_word(TokenKind::Variable);
    case CharClass::Digit:
      return scan_number();
    case CharClass::Graphic:
      return scan_graphic();
    case CharClass::Solo:
      return scan_solo();
    case CharClass::Quote:
      return scan_quoted();
    case CharClass::Layout:
    case CharClass::Mark:
    case CharClass::Illegal:
      break;
  }
  return fail_at(SyntaxReason::IllegalCharacter, std::string(source_.substr(index_, ch.bytes)), here());
}

Lexer::Place Lexer::here() const { return Place{line_, column_, index_}; }

Lexer::SourceChar Lexer::peek_char() const { return peek_char_at(index_); }

Lexer::SourceChar Lexer::peek_raw_at(std::size_t byte) const {
  const Decoded decoded = decode_utf8(source_, byte);
  return SourceChar{decoded.code, decoded.bytes, decoded.valid};
}

Lexer::SourceChar Lexer::peek_char_at(std::size_t byte) const {
  SourceChar ch = peek_raw_at(byte);
  // 引用と注釈の中は元の文字。外は写像した符号点で分類する。
  // バイト数は元の文字のままにして、消費位置をソースに合わせる。
  if (!ch.valid || raw_) return ch;
  if (conv_ != nullptr && byte < conv_end_) ch.code = conv_->apply(ch.code);
  if (!fullwidth_) return ch;
  if (const std::optional<char32_t> half = halfwidth_punctuation(ch.code)) ch.code = *half;
  return ch;
}

Lexer::MarkChar Lexer::peek_mark_at(std::size_t byte) const {
  if (byte >= source_.size()) return {};
  MarkChar ch;
  if (const Decoded decoded = decode_utf8(source_, byte); decoded.valid) {
    ch = MarkChar{decoded.code, decoded.bytes, byte + decoded.bytes, true};
  } else {
    const ConfirmedInvalid bad = confirm_invalid_utf8(source_, byte);
    if (!bad.confirmed) return {};
    ch = MarkChar{U'\uFFFD', bad.bytes, bad.confirmed_end, true};
  }
  if (conv_ != nullptr && byte < conv_end_) ch.code = conv_->apply(ch.code);
  if (fullwidth_) {
    if (const std::optional<char32_t> half = halfwidth_punctuation(ch.code)) ch.code = *half;
  }
  return ch;
}

bool Lexer::ends_mark(MarkChar end, MarkChar follower) const {
  const bool is_end = end.code == U'.' || (fullwidth_ && end.code == U'。');
  return is_end && (classify(follower.code) == CharClass::Layout || follower.code == U'%');
}

void Lexer::advance(char32_t code, std::size_t bytes) {
  index_ += bytes;
  // CR LF は 2 バイトでも改行 1 つ。列は表示幅ではなくスカラー値の個数。LF は写した字で見る。char_conversion が
  // LF を別の字にするなら、それは改行の半分でなく、LF だけのときと同じく次の字として読む。前は生のバイトで見て
  // 写さずに飲み、[a,\r\nb] が [a,b] になった（LF だけなら [a,xb]、レビュー L-10）。
  if (code == U'\r') {
    const SourceChar next = peek_char_at(index_);
    if (next.valid && next.code == U'\n') index_ += next.bytes;
    ++line_;
    column_ = 1;
    return;
  }
  if (code == U'\n') {
    ++line_;
    column_ = 1;
    return;
  }
  ++column_;
}

// 流れの途中から読む read は set_skip_bom(false) で切り、U+FEFF を項の中と同じく illegal_character にする（レビュー L-13）。
void Lexer::skip_bom() {
  if (bom_checked_) return;
  bom_checked_ = true;
  const SourceChar ch = peek_raw_at(0);
  // 先頭の BOM だけ捨てる。列 1 は最初の本文の文字に残す。
  if (index_ == 0 && ch.valid && ch.code == U'\uFEFF') index_ = ch.bytes;
}

std::optional<Scan> Lexer::skip_ignorable() {
  while (index_ < source_.size()) {
    item_ = index_;
    const SourceChar ch = peek_char();
    if (!ch.valid) return std::nullopt;
    if (ch.code == U'/') {
      const SourceChar next = peek_char_at(index_ + ch.bytes);
      if (next.valid && next.code == U'*') {
        if (const std::optional<Scan> error = skip_block_comment(here())) return error;
        item_ = index_;
        continue;
      }
    }
    if (ch.code == U'%') {
      if (const std::optional<Scan> error = skip_line_comment()) return error;
      item_ = index_;
      continue;
    }
    if (classify(ch.code) != CharClass::Layout) return std::nullopt;
    advance(ch.code, ch.bytes);
  }
  return std::nullopt;
}

std::optional<Scan> Lexer::skip_block_comment(Place start) {
  const SourceChar slash = peek_char();
  advance(slash.code, slash.bytes);
  const SourceChar star = peek_char();
  advance(star.code, star.bytes);
  return block_body(start);
}

std::optional<Scan> Lexer::block_body(Place start) {
  const FlagScope raw(raw_, true);
  // 注釈内の不正 UTF-8 で途中脱出すると、残りの ' や /* が注釈外の字句に化けて終止符を飲み込む。
  // quoted_body と同じく最初の誤りだけ記録し、閉じる */ まで注釈として読み切る。
  std::optional<Scan> first_error;
  unit_ = index_;
  while (index_ < source_.size()) {
    unit_ = index_;
    // ネストしない。最初の */ で閉じ、中の /* は文字のまま捨てる。
    if (source_[index_] == '*' && index_ + 1 < source_.size() && source_[index_ + 1] == '/') {
      advance(U'*', 1);
      advance(U'/', 1);
      if (first_error) {
        failure_ = first_error;
        return first_error;
      }
      return std::nullopt;
    }
    const SourceChar ch = peek_char();
    if (!ch.valid) {
      if (!first_error) first_error = fail_at(SyntaxReason::InvalidUtf8, {}, here());
      static_cast<void>(skip_one());
      continue;
    }
    advance(ch.code, ch.bytes);
  }
  cut_ = Inside::Block;
  if (first_error) {
    failure_ = first_error;
    return first_error;
  }
  return fail_at(SyntaxReason::UnterminatedComment, "/*", start);
}

std::optional<Scan> Lexer::skip_line_comment() {
  const SourceChar mark = peek_char();
  advance(mark.code, mark.bytes);
  return line_body();
}

std::optional<Scan> Lexer::line_body() {
  const FlagScope raw(raw_, true);
  std::optional<Scan> first_error;
  unit_ = index_;
  while (index_ < source_.size()) {
    unit_ = index_;
    const auto byte = static_cast<unsigned char>(source_[index_]);
    if (byte == '\n' || byte == '\r') {
      // 6.4.1: 行注釈の終端改行（CRLF を含む）は注釈の一部として char_conversion をかけずに消費する（M-5）。
      // 末尾の単独 CR は次バイトの LF と CRLF になり得るため、scout の続き読み用に cut_ = Inside::Line を残す。
      const bool trailing_cr = byte == '\r' && index_ + 1 == source_.size();
      advance(static_cast<char32_t>(byte), 1);
      if (trailing_cr) cut_ = Inside::Line;
      if (first_error) {
        failure_ = first_error;
        return first_error;
      }
      return std::nullopt;
    }
    const SourceChar ch = peek_char();
    if (!ch.valid) {
      if (!first_error) first_error = fail_at(SyntaxReason::InvalidUtf8, {}, here());
      static_cast<void>(skip_one());
      continue;
    }
    advance(ch.code, ch.bytes);
  }
  cut_ = Inside::Line;
  if (first_error) {
    failure_ = first_error;
    return first_error;
  }
  return std::nullopt;
}

// 6.4.8: end char の後ろは layout char か %。% は注釈の開始なので、次の読みが飛ばす。
bool Lexer::end_follows(std::size_t width) const {
  if (index_ + width >= source_.size()) return true;
  const SourceChar after = peek_char_at(index_ + width);
  return after.valid && (classify(after.code) == CharClass::Layout || after.code == U'%');
}

// 呼ぶのは図形トークンの先頭だけ。6.4.2 が図形トークンにしないのは、空白か % の前の . 1 字だけで、+. や =.. は
// 後ろに空白が来ても 1 つのトークンである（レビュー L17、iso-notes 6.4.2 の決定 A）。
bool Lexer::ends_clause(SourceChar ch) const {
  if (ch.code == U'.') return end_follows(ch.bytes);
  // 。は小数点にしないので半角に写さない。. と同じく、トークンの先頭で後ろが空白か % か終わりのときだけ終止符。
  return fullwidth_ && ch.code == U'。' && end_follows(ch.bytes);
}

// 終止符と直後の文字の組は、最大 4+4 バイト（または 4+3+確定 1 バイト）で末尾に現れる。
// char_conversion が U+FFFD を空白・%・終止符に写す場合も、確定済みの不正 UTF-8 で止まれるよう末尾 8 バイト内を見る。
bool Lexer::may_end_before_last(std::string_view source, const CharConv* conv, bool fullwidth) {
  if (source.size() < 2) return false;
  Lexer lexer(source, conv);
  lexer.fullwidth_ = fullwidth;
  std::size_t at = source.size() > 8 ? scalar_start(source, source.size() - 8) : 0;
  while (at < source.size()) {
    const MarkChar end = lexer.peek_mark_at(at);
    if (!end.valid) break;
    const std::size_t next = at + end.bytes;
    if (next < source.size()) {
      const MarkChar follower = lexer.peek_mark_at(next);
      if (follower.valid && follower.confirmed_end == source.size() && lexer.ends_mark(end, follower)) return true;
    }
    at = next;
  }
  return false;
}

// ファイルの塊は終止符の後ろの字の所で切れるとは限らないので、足した所の 2 字前から各字を終止符として試す。
// 後ろの字が届いていない終止符は数えない（may_end_before_last と同じ判定）。1 字前だけでは、終止符の後ろの多バイトの
// 字（U+3000）が切れ目を跨ぐと、その字の頭から試して終止符を飛ばした（レビュー R-M07）。from までの印は返し済みか
// 印になれないので、from より後ろの印だけを返す。返した印から呼び直すと、同じ終止符を試し直して同じ印を返し続ける。
std::optional<std::size_t> Lexer::next_mark(std::string_view source, std::size_t from, const CharConv* conv,
                                            bool fullwidth) {
  Lexer lexer(source, conv);
  lexer.fullwidth_ = fullwidth;
  std::size_t at = scalar_start(source, std::min(from, source.size()));
  if (at > 0) at = scalar_start(source, at);
  while (at < source.size()) {
    const MarkChar end = lexer.peek_mark_at(at);
    if (!end.valid) break;
    const std::size_t next = at + end.bytes;
    if (next < source.size()) {
      const MarkChar follower = lexer.peek_mark_at(next);
      if (follower.valid && follower.confirmed_end > from && lexer.ends_mark(end, follower)) {
        return follower.confirmed_end;
      }
    }
    at = next;
  }
  return std::nullopt;
}

// 読み手は止まるまで同じ字句を同じ順に読み、失敗は外して読み進める（Reader::absorb_full_stop）ので、字句だけで
// 止まる所が分かる。source は layout char か % で終わり、引用と注釈のほかはどのトークンの先読みもその字を越えない。
// 終わりで切れるのは引用か注釈か空白だけで、空白はその始まり item_ から、引用と注釈は中の unit_ から読み続ければ
// 同じ字句が続く。終わりで切れていない失敗では読み手が止まることがあるので、真を返して読み手に決めさせる。
bool Lexer::scout(std::string_view source, const CharConv* conv, bool fullwidth, Scout& state, bool skip_bom) {
  Lexer lexer(source, conv);
  lexer.fullwidth_ = fullwidth;
  lexer.set_skip_bom(skip_bom);
  lexer.index_ = state.from;
  lexer.item_ = state.from;
  // 引用や注釈の中の失敗はトークンの始まりより後ろなので、頭から読んだときと同じく、外すときに 1 字捨てない。
  lexer.attempt_ = std::string_view::npos;
  std::optional<Scan> scan = lexer.resume(state);
  if (closed_at_end(lexer, scan, state)) return false;
  while (true) {
    if (lexer.cut_ != Inside::None) {
      state = Scout{lexer.unit_, lexer.cut_, lexer.cut_quote_};
      return false;
    }
    if (scan) {
      if (scan->failure) return lexer.past_failure(state);
      if (scan->token.kind == TokenKind::End) {
        state = Scout{lexer.item_};
        return false;
      }
      if (scan->token.kind == TokenKind::EndFullStop) return true;
    }
    scan = lexer.next();
  }
}

// 続きから読んだ引用か注釈が source の最後の字で閉じると、次の next は空白を読まずに終わりを返し、item_ は
// 読み始めの state.from（中身の所）のままになる。前はそこから外の字句として読み直し、引用の中の % を行注釈と
// 読んで、本当の終止符で止まらなかった（レビュー H-20）。閉じた引用符は '' の半分のこともあるので、引用は
// その引用符から中身として読み直す。注釈は最初の */ で閉じ、後ろの字で変わらないので、終わりから読み続ける。
bool Lexer::closed_at_end(const Lexer& lexer, const std::optional<Scan>& scan, Scout& state) {
  if (state.inside == Inside::None || lexer.cut_ != Inside::None || lexer.index_ < lexer.source_.size()) {
    return false;
  }
  // ブロック注釈と行注釈が cut_ == None かつ末尾一致で戻るのは閉じ終えたときだけ。中の不正 UTF-8 で scan->failure が
  // 立っていても後ろの字で閉じ直しはないため、先に位置を進めて不要な再走を防ぐ。
  if (state.inside == Inside::Block || state.inside == Inside::Line) {
    state = Scout{lexer.index_};
    return true;
  }
  if (scan && scan->failure) return false;
  if (state.inside == Inside::Quote) {
    state = Scout{lexer.unit_, Inside::Quote, state.quote};
    return true;
  }
  return false;
}

std::optional<Scan> Lexer::resume(const Scout& state) {
  switch (state.inside) {
    case Inside::Quote:
      return quoted_body(state.quote, here(), {});
    case Inside::Block:
      return block_body(here());
    case Inside::Line:
      return line_body();
    case Inside::None:
      break;
  }
  return std::nullopt;
}

// 読み手が止まらなければ、読み手と同じく外した後から下見を続ける。終わりで当たった失敗は、字が足されると
// 起きないことがあるので、下見の位置を動かさない。
bool Lexer::past_failure(Scout& state) {
  if (index_ < source_.size() && release_failure()) state = Scout{index_};
  return true;
}

Scan Lexer::scan_word(TokenKind kind) {
  const Place start = here();
  std::string text;
  while (index_ < source_.size()) {
    const SourceChar ch = peek_char();
    if (!ch.valid) break;
    const CharClass cls = classify(ch.code);
    const bool continues = cls == CharClass::Small || cls == CharClass::Capital ||
                           cls == CharClass::Underline || cls == CharClass::Digit ||
                           cls == CharClass::Mark;
    if (!continues) break;
    append_utf8_code(text, ch.code);
    advance(ch.code, ch.bytes);
  }
  return token_at(kind, start, std::move(text));
}

Scan Lexer::scan_graphic() {
  const Place start = here();
  std::string text;
  while (index_ < source_.size()) {
    const SourceChar ch = peek_char();
    if (!ch.valid || classify(ch.code) != CharClass::Graphic) break;
    if (index_ == start.byte && ends_clause(ch)) break;
    append_utf8_code(text, ch.code);
    advance(ch.code, ch.bytes);
  }
  if (index_ == start.byte) {
    const SourceChar stop = peek_char();
    advance(stop.code, stop.bytes);
    // 8.14.1.4 は終止符の直後の空白を次の項の先頭に残す。確認は先読みだけで足りる。
    return token_at(TokenKind::EndFullStop, start);
  }
  return token_at(TokenKind::Name, start, std::move(text));
}

Scan Lexer::scan_solo() {
  const Place start = here();
  const SourceChar ch = peek_char();
  std::string text;
  append_utf8_code(text, ch.code);
  advance(ch.code, ch.bytes);
  return token_at(TokenKind::Solo, start, std::move(text));
}

Scan Lexer::fail_at(SyntaxReason reason, std::string token, Place place) {
  Scan scan;
  scan.failure = SyntaxFailure{place.line, place.column, std::move(token), reason, place.byte};
  // 桁などは失敗の前に進む。1 字も動いていない失敗は、同じ場所で繰り返す。
  failure_stuck_ = index_ == attempt_;
  failure_ = scan;
  return scan;
}

bool Lexer::skip_one() {
  if (index_ >= source_.size()) return false;
  const SourceChar ch = peek_char();
  if (!ch.valid || ch.bytes == 0) {
    ++index_;
    return true;
  }
  advance(ch.code, ch.bytes);
  return true;
}

bool Lexer::release_failure() {
  if (!failure_) return false;
  const bool stuck = failure_stuck_;
  failure_.reset();
  if (!stuck) return true;
  return skip_one();
}

Scan Lexer::token_at(TokenKind kind, Place place, std::string text) {
  Scan scan;
  scan.token.kind = kind;
  scan.token.text = std::move(text);
  scan.token.line = place.line;
  scan.token.column = place.column;
  scan.token.byte = place.byte;
  scan.token.after_layout = layout_before_;
  return scan;
}

}  // namespace mosa
