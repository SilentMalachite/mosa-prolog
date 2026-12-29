#include "mosa/reader.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa {
namespace {

struct Decoded {
  char32_t code = 0;
  std::size_t bytes = 0;
  bool valid = false;
};

int continuation(std::string_view text, std::size_t index) {
  if (index >= text.size()) return -1;
  const auto byte = static_cast<unsigned char>(text[index]);
  if ((byte & 0xC0U) != 0x80U) return -1;
  return static_cast<int>(byte & 0x3FU);
}

Decoded decode_utf8(std::string_view text, std::size_t index) {
  if (index >= text.size()) return {};
  const auto lead = static_cast<unsigned char>(text[index]);
  if (lead <= 0x7FU) return Decoded{lead, 1, true};
  const int first = continuation(text, index + 1);
  if (first < 0) return {};
  if (lead >= 0xC2U && lead <= 0xDFU) {
    const auto code = static_cast<char32_t>(((lead & 0x1FU) << 6) | first);
    return Decoded{code, 2, true};
  }
  const int second = continuation(text, index + 2);
  if (second < 0) return {};
  if (lead >= 0xE0U && lead <= 0xEFU) {
    // 過剰な 3 バイト列とサロゲートは Unicode スカラー値ではない（字句側の decode とそろえる）。
    if (lead == 0xE0U && first < 0x20) return {};
    if (lead == 0xEDU && first >= 0x20) return {};
    const auto code = static_cast<char32_t>(((lead & 0x0FU) << 12) | (first << 6) | second);
    return Decoded{code, 3, true};
  }
  const int third = continuation(text, index + 3);
  if (third < 0 || lead < 0xF0U || lead > 0xF4U) return {};
  if (lead == 0xF0U && first < 0x10) return {};
  if (lead == 0xF4U && first >= 0x10) return {};
  const auto code = static_cast<char32_t>(((lead & 0x07U) << 18) | (first << 12) | (second << 6) | third);
  if (code > 0x10FFFFU) return {};
  return Decoded{code, 4, true};
}

bool is_prefix(Specifier specifier) {
  return specifier == Specifier::Fx || specifier == Specifier::Fy;
}

bool is_infix(Specifier specifier) {
  return specifier == Specifier::Xfx || specifier == Specifier::Xfy || specifier == Specifier::Yfx;
}

bool is_postfix(Specifier specifier) {
  return specifier == Specifier::Xf || specifier == Specifier::Yf;
}

bool y_on_left(Specifier specifier) {
  return specifier == Specifier::Yfx || specifier == Specifier::Yf;
}

}  // namespace

Reader::Reader(std::string_view source, Heap& heap, OperatorView operators, DoubleQuotes quotes,
               const CharConv* conv)
    : lexer_(source, conv), heap_(heap), operators_(operators), quotes_(quotes) {}

Scan Reader::peek() {
  if (!has_pending_) {
    pending_ = lexer_.next();
    has_pending_ = true;
  }
  return pending_;
}

Scan Reader::consume() {
  Scan scan = peek();
  has_pending_ = false;
  return scan;
}

bool Reader::is_closer(std::string_view text) {
  return text == ")" || text == "]" || text == "}";
}

Reader::Parsed Reader::failure_of(const Scan& scan) const {
  Parsed parsed;
  parsed.failure = scan.failure;
  return parsed;
}

Reader::Parsed Reader::bad_token(const Token& token) const {
  Parsed parsed;
  const auto reason = token.kind == TokenKind::End ? SyntaxReason::IncompleteTerm : SyntaxReason::UnexpectedToken;
  parsed.failure = SyntaxFailure{token.line, token.column, token.text, reason, token.byte};
  return parsed;
}

Reader::Parsed Reader::max_arity(const Token& token) const {
  Parsed parsed;
  parsed.failure = SyntaxFailure{token.line, token.column, token.text, SyntaxReason::MaxArity, token.byte};
  return parsed;
}

Reader::Parsed Reader::atom_named(std::string_view name) {
  Parsed parsed;
  parsed.term = heap_.atom(heap_.atoms().intern(name));
  return parsed;
}

Cell Reader::intern_variable(std::string name) {
  // `_` だけは出現ごとに別の REF とし、名前表にもシングルトンにも入れない。
  if (name == "_") {
    const Cell cell = heap_.fresh_ref();
    occurrences_.push_back(cell);
    return cell;
  }
  if (const auto found = var_index_.find(name); found != var_index_.end()) {
    VarRec& var = vars_[found->second];
    var.count += 1;
    return var.cell;
  }
  // fresh_ref が投げても、vars_ の外を指す添字が表に残らないよう、表へは push_back の後で入れる（L8）。
  const std::size_t slot = vars_.size();
  VarRec created{name, heap_.fresh_ref(), 1};
  const Cell cell = created.cell;
  vars_.push_back(std::move(created));
  var_index_.emplace(std::move(name), slot);
  occurrences_.push_back(cell);
  return cell;
}

Cell Reader::make_string(std::string_view text) {
  if (quotes_ == DoubleQuotes::Atom) return heap_.atom(heap_.atoms().intern(text));
  const auto nil = heap_.atom(heap_.atoms().intern("[]"));
  std::vector<Cell> items;
  for (std::size_t index = 0; index < text.size();) {
    const Decoded decoded = decode_utf8(text, index);
    if (!decoded.valid) break;
    if (quotes_ == DoubleQuotes::Chars) items.push_back(heap_.atom(heap_.atoms().intern_char(decoded.code)));
    else items.push_back(heap_.integer(static_cast<std::int64_t>(decoded.code)));
    index += decoded.bytes;
  }
  Cell list = nil;
  for (auto item = items.rbegin(); item != items.rend(); ++item) list = heap_.list(*item, list);
  if (items.empty()) return nil;
  return list;
}

bool Reader::can_start(const Token& token, int max_priority) const {
  switch (token.kind) {
    case TokenKind::Integer:
    case TokenKind::Float:
    case TokenKind::Variable:
    case TokenKind::String:
    case TokenKind::Name:
      return true;
    case TokenKind::Solo:
      if (token.text == "(" || token.text == "[" || token.text == "{") return true;
      // カットはアトム（6.3.1.3）。始められないと前置が引数を取らず、\+ ! が項にならない。
      if (token.text == "!") return true;
      return token.text == ";" && find_prefix(token.text, max_priority).has_value();
    default:
      return false;
  }
}

std::optional<OpDef> Reader::find_prefix(std::string_view name, int max_priority) const {
  std::optional<OpDef> best;
  for (const OpDef& op : operators_.lookup(name)) {
    if (!is_prefix(op.specifier) || op.priority > max_priority) continue;
    if (!best || op.priority > best->priority) best = op;
  }
  return best;
}

std::optional<OpDef> Reader::find_follower(std::string_view name, int left_priority,
                                           int max_priority) const {
  std::optional<OpDef> best;
  for (const OpDef& op : operators_.lookup(name)) {
    if (!is_infix(op.specifier) && !is_postfix(op.specifier)) continue;
    if (op.priority > max_priority) continue;
    const bool too_loose = y_on_left(op.specifier) ? left_priority > op.priority : left_priority >= op.priority;
    if (too_loose) continue;
    if (!best || op.priority > best->priority) best = op;
  }
  return best;
}

Reader::Parsed Reader::parse_literal() {
  const Token token = consume().token;
  Parsed parsed;
  if (token.kind == TokenKind::Integer && token.big) parsed.term = heap_.big(*token.big);
  else if (token.kind == TokenKind::Integer) parsed.term = heap_.integer(token.integer);
  else if (token.kind == TokenKind::Float) parsed.term = heap_.floating(token.floating);
  else if (token.kind == TokenKind::Variable) parsed.term = intern_variable(token.text);
  else parsed.term = make_string(token.text);
  return parsed;
}

Reader::Parsed Reader::parse_name(int max_priority) {
  const Token token = consume().token;
  const Scan next = peek();
  if (next.failure) return failure_of(next);
  // 空白を挟まない '(' だけが関数表記。`\+ (true, fail)` は前置の引数である。関数表記の名前は名前の字句だけで
  // （6.3.3）、裸の | は名前の字句ではない（6.4）。前は | を演算子に定めている間だけ |(a, b) を '|'(a,b) と読んだ
  // （レビュー H-18 の 3 つ目、持ち主の決定 B）。引用した '|'(a, b) は名前の字句なので関数表記になる。
  const bool bare_bar = token.kind == TokenKind::Solo && token.text == "|";
  if (!bare_bar && next.token.kind == TokenKind::Solo && next.token.text == "(" && !next.token.after_layout) {
    consume();
    return parse_arguments(token.text, max_priority);
  }
  // 6.3.4.1: 名前 - の次の数は、空白を挟んでも負の定数。前置演算子の -(1) は関数表記で上が取る。
  if (token.kind == TokenKind::Name && token.text == "-" &&
      (next.token.kind == TokenKind::Integer || next.token.kind == TokenKind::Float)) {
    const Token number = consume().token;
    Parsed parsed;
    // 大きさ 2^63 は Big で来るので、反転して正規化すると IntBox の min_integer になる。int64 の大きさは
    // 反転しても溢れない。
    if (number.kind == TokenKind::Integer && number.big) parsed.term = heap_.big(-*number.big);
    else if (number.kind == TokenKind::Integer) parsed.term = heap_.integer(-number.integer);
    else parsed.term = heap_.floating(-number.floating);
    return parsed;
  }
  if (const std::optional<OpDef> prefix = find_prefix(token.text, max_priority)) {
    const int arg_max = prefix->specifier == Specifier::Fy ? prefix->priority : prefix->priority - 1;
    if (can_start(next.token, arg_max) || semicolon_call(next.token)) {
      frames_.push_back(Frame{FrameKind::Prefix, max_priority, arg_max, *prefix, Cell{}, {}, {}});
      return pushed_mark();
    }
  }
  return atom_named(token.text);
}

// 6.4.2: ; は名前の字句なので、直後に空白なく ( が続けば関数表記の項を始め（6.3.3）、前置演算子の被演算子になる。
// 前は始められず、\+ ;(a, b) の \+ をアトムにして ;(\+, (a, b)) と読んだ（レビュー H-17）。単独の ; は今までどおり
// 前置をアトムにして中置で読む。裸の演算子のアトムを被演算子に取る緩い読みはレビュー H-18 の 1 つ目で残す。
bool Reader::semicolon_call(const Token& token) {
  if (token.kind != TokenKind::Solo || token.text != ";") return false;
  // ( は ; の次の字句なので、読み手の状態ごと写して先読みし、戻す（reject_headless_bar と同じ）。
  const Lexer saved = lexer_;
  const Scan saved_pending = pending_;
  const bool saved_has = has_pending_;
  consume();
  const Scan after = peek();
  lexer_ = saved;
  pending_ = saved_pending;
  has_pending_ = saved_has;
  return !after.failure && after.token.kind == TokenKind::Solo && after.token.text == "(" &&
         !after.token.after_layout;
}

Reader::Parsed Reader::parse_primary(int want) {
  const Scan scan = peek();
  if (scan.failure) return failure_of(scan);
  const Token& token = scan.token;
  if (token.kind == TokenKind::End || token.kind == TokenKind::EndFullStop) return bad_token(token);
  if (token.kind == TokenKind::Solo && token.text == "(") return parse_paren(want);
  if (token.kind == TokenKind::Solo && token.text == "[") return parse_list(want);
  if (token.kind == TokenKind::Solo && token.text == "{") return parse_curly(want);
  if (token.kind == TokenKind::Integer || token.kind == TokenKind::Float ||
      token.kind == TokenKind::Variable || token.kind == TokenKind::String) {
    return parse_literal();
  }
  if (token.kind == TokenKind::Solo && is_closer(token.text)) return bad_token(token);
  // 6.4: , と | は区切りの字句で、名前の字句ではないので項にならない。f((,)) も ,(a, b) も構文エラー。
  // | は演算子に定めたときだけ、ほかの演算子の名前と同じくアトム '|' として書ける（6.3.4.3、Cor.3）。
  if (token.kind == TokenKind::Solo &&
      (token.text == "," || (token.text == "|" && operators_.lookup(token.text).empty()))) {
    return bad_token(token);
  }
  if (token.kind == TokenKind::Name || token.kind == TokenKind::Solo) return parse_name(want);
  return bad_token(token);
}

Reader::Parsed Reader::follow(Parsed have, int current_max) {
  while (!have.failure) {
    const Scan scan = peek();
    if (scan.failure) return failure_of(scan);
    if (scan.token.kind != TokenKind::Name && scan.token.kind != TokenKind::Solo) return have;
    // 括弧と同じ綴りの演算子は引用した名前の字句にだけ適用する（6.4.2）。
    if (scan.token.kind == TokenKind::Solo && std::string_view{"()[]{}"}.find(scan.token.text) != std::string_view::npos) {
      return have;
    }
    const std::optional<OpDef> op = find_follower(scan.token.text, have.priority, current_max);
    if (!op) return have;
    consume();
    // 後置は次の字句を待たないので、その場で畳む。
    if (is_postfix(op->specifier)) {
      have.term = heap_.structure(heap_.atoms().intern(op->name), std::array<Cell, 1>{have.term});
      have.priority = op->priority;
      continue;
    }
    // 右の被演算子を再帰で読むと、xfy の右の入れ子 1 段が C++ の 1 フレームになる。枠に待たせ、項は reduce が作る。
    const int right_max = op->specifier == Specifier::Xfy ? op->priority : op->priority - 1;
    frames_.push_back(Frame{FrameKind::Infix, current_max, right_max, *op, have.term, {}, {}});
    return pushed_mark();
  }
  return have;
}

void Reader::absorb_full_stop(const Scan& offending) {
  // テキストの終わりは持ったままにし、次の読みが終わりを返す。
  if (!offending.failure && offending.token.kind == TokenKind::End) return;
  has_pending_ = false;
  // 終止符そのものが不正なら、字句はドットだけ消費し確認の空白を残してある。終止符を手放すだけで次の読みは
  // その先から始まる。前は持ったままにしたので、次の読みも同じ終止符で落ちて何も進まなかった（レビュー H-15）。
  if (!offending.failure && offending.token.kind == TokenKind::EndFullStop) return;
  // 数の失敗はドットの上で張り付く。外さないと、そのドットが次の項に残る。
  if (offending.failure && !lexer_.release_failure()) return;
  while (true) {
    const std::size_t before = lexer_.offset();
    const Scan scan = lexer_.next();
    if (scan.failure) {
      if (!lexer_.release_failure() || lexer_.offset() == before) return;
      continue;
    }
    if (scan.token.kind == TokenKind::End || scan.token.kind == TokenKind::EndFullStop) return;
    if (lexer_.offset() == before) return;
  }
}

ReadOutcome Reader::single() {
  ReadOutcome outcome = next();
  if (outcome.failure) return outcome;
  // 2 項目が深くても、最初の字句だけで余分な入力と判定できる。空入力では End が残っている。
  const Scan tail = peek();
  if (tail.failure) return ReadOutcome{std::nullopt, false, tail.failure};
  if (outcome.eof || tail.token.kind != TokenKind::End) {
    return ReadOutcome{std::nullopt, false, bad_token(tail.token).failure};
  }
  return outcome;
}

ReadOutcome Reader::next() {
  vars_.clear();
  var_index_.clear();
  occurrences_.clear();
  const Scan first = peek();
  if (first.failure) {
    ReadOutcome outcome;
    outcome.failure = first.failure;
    absorb_full_stop(first);
    return outcome;
  }
  if (first.token.kind == TokenKind::End) {
    ReadOutcome outcome;
    outcome.eof = true;
    return outcome;
  }
  Parsed parsed = parse_expr(1200);
  if (parsed.failure) {
    ReadOutcome outcome;
    outcome.failure = parsed.failure;
    if (has_pending_) absorb_full_stop(pending_);
    return outcome;
  }
  const Scan end = peek();
  if (end.failure) {
    ReadOutcome outcome;
    outcome.failure = end.failure;
    absorb_full_stop(end);
    return outcome;
  }
  if (end.token.kind != TokenKind::EndFullStop && !(allow_eof_end_ && end.token.kind == TokenKind::End)) {
    ReadOutcome outcome;
    outcome.failure = bad_token(end.token).failure;
    absorb_full_stop(end);
    return outcome;
  }
  consume();
  ReadTerm term;
  term.term = parsed.term;
  term.line = first.token.line;
  term.column = first.token.column;
  for (const VarRec& var : vars_) {
    term.names.push_back(VarName{var.name, var.cell});
    if (var.count == 1) term.singletons.push_back(VarName{var.name, var.cell});
  }
  term.variables = occurrences_;
  ReadOutcome outcome;
  outcome.term = std::move(term);
  return outcome;
}

}
