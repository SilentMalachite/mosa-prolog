// 規格 8.14.1 read_term/3, read_term/2, read/2, read/1。
// read_term(+stream_or_alias, ?term, +read_options_list)
// read_term(?term, +read_options_list) は現在の入力。
// read/2, read/1 はオプションが空の read_term。
//   終端の印は end_of_file。終止符の直後の空白は流れに残す。
//   構文エラーもその項の終止符まで進める。確認の空白は次の項に残す。壊れた UTF-8 は replace なら U+FFFD に置き換え、
//   error なら置き換えて読んだのと同じ所まで進めてから representation_error(character) を出す（iso-notes 第4節の決定 A）。
//   オプションは variables, variable_names, singletons と、仕様の quoted。
//   その三つの引数がリストでも変数でもなければ、読む前に domain_error(read_option, その選択肢)。
//   変数と真のリスト（空リストを含む）は読んだあとで束縛する。部分リストも同じ。
//   quoted(true) も quoted(false) も項は変えない。引用は字句の一部だから。
//   エラー順は、流れの変数、選択肢の具体化、流れのドメイン、リスト型、
//   read_option、存在、入力許可、past_end、それから構文。
//   instantiation_error, domain_error(stream_or_alias), domain_error(read_option),
//   type_error(list), existence_error(stream),
//   permission_error(input, stream), permission_error(input, binary_stream),
//   permission_error(input, past_end_of_stream),
//   representation_error(character), syntax_error(Key), system_error
// 構文エラーの Key と Extra syntax(stream(S, Line, LinePos, CharNo), Token) は ADR 0007。テストは Formal を比べる。
// テスト: tests/pl/read.pl, tests/pl/japanese.pl, tests/cpp/stream_test.cpp, tests/cpp/stream_read_test.cpp,
//   tests/cpp/stdin_read_test.cpp, tests/cpp/stdin_scale_test.cpp, tests/cpp/stream_budget_test.cpp, tests/cpp/lexer_test.cpp,
//   tests/pl/bigint.pl, tests/cpp/stream_open_safety_test.cpp

#include "../machine/internal.hpp"

#include "mosa/console.hpp"

#include "mosa/lexer.hpp"
#include "mosa/reader.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa {
namespace {

enum class ReadOpt { Vars, Names, Singles };
enum class OptShape { Ok, Inst, Type };

struct Chosen {
  ReadOpt kind = ReadOpt::Vars;
  Cell arg{};
};

struct Spec {
  bool has_stream = false;
  bool has_options = false;
  std::size_t term_at = 0;
  std::size_t options_at = 0;
};

struct Spot {
  std::size_t line = 1;
  std::size_t line_pos = 1;
  std::size_t char_no = 0;
};

struct Intake {
  ReadOutcome outcome;
  std::size_t consumed = 0;
  bool io_error = false;
  bool ended = false;
};

bool raise_inst(Impl& machine, const Goal& goal) {
  raise_formal(machine, formal_instantiation(machine), goal.name, goal.arity);
  return true;
}

bool raise_type(Impl& machine, const Goal& goal, std::string_view type, Cell culprit) {
  raise_formal(machine, formal_type(machine, type, culprit), goal.name, goal.arity);
  return true;
}

bool raise_domain(Impl& machine, const Goal& goal, std::string_view domain, Cell culprit) {
  raise_formal(machine, formal_domain(machine, domain, culprit), goal.name, goal.arity);
  return true;
}

bool raise_exists(Impl& machine, const Goal& goal, Cell culprit) {
  raise_formal(machine, formal_existence(machine, "stream", culprit), goal.name, goal.arity);
  return true;
}

bool raise_permit(Impl& machine, const Goal& goal, std::string_view type, Cell culprit) {
  raise_formal(machine, formal_permission(machine, "input", type, culprit), goal.name, goal.arity);
  return true;
}

std::string_view atom_text(const Impl& machine, Cell cell) {
  return machine.atoms.name(static_cast<std::uint32_t>(cell.raw() >> 3));
}

bool resolve_stream(Impl& machine, const Goal& goal, Cell term, ResolvedStream& out) {
  const Cell cell = machine.heap.deref(term);
  if (machine.heap.unbound(cell)) return raise_inst(machine, goal);
  if (cell.tag() == Tag::Atom) {
    const auto found = machine.streams.lookup_alias(atom_text(machine, cell));
    if (found.state == StreamTable::AliasState::Unknown) {
      return raise_domain(machine, goal, "stream_or_alias", cell);
    }
    out = ResolvedStream{found.id, found.state == StreamTable::AliasState::Closed};
    return false;
  }
  const bool shaped = cell.tag() == Tag::Str && machine.heap.functor_arity(cell) == 1 &&
                      machine.atoms.name(machine.heap.functor_atom(cell)) == "$stream";
  if (!shaped) return raise_domain(machine, goal, "stream_or_alias", cell);
  const Cell arg = machine.heap.deref(machine.heap.arg(cell, 0));
  if (!is_integer_tag(arg.tag())) return raise_domain(machine, goal, "stream_or_alias", cell);
  const auto number = stream_number(machine, arg);
  if (!number) return raise_exists(machine, goal, cell);
  out = ResolvedStream{*number, !machine.streams.is_open(*number)};
  return false;
}

Cell stream_named(Impl& machine, std::size_t index) {
  if (const Stream* stream = machine.streams.find(index); stream && stream->alias) {
    return machine.heap.atom(machine.atoms.intern(*stream->alias));
  }
  return machine.heap.structure(machine.atoms.intern("$stream"),
                                std::array<Cell, 1>{machine.heap.integer(static_cast<std::int64_t>(index))});
}

bool reject_closed(Impl& machine, const Goal& goal, const ResolvedStream& resolved, Cell culprit) {
  if (!resolved.closed) return false;
  return raise_exists(machine, goal, culprit);
}

bool reject_input(Impl& machine, const Goal& goal, const Stream& stream, Cell culprit) {
  if (stream.mode != Stream::Mode::Read) return raise_permit(machine, goal, "stream", culprit);
  if (stream.data == Stream::Data::Binary) return raise_permit(machine, goal, "binary_stream", culprit);
  return false;
}

PullStatus pull_byte(Impl& machine, Stream& stream) { return pull_stream(machine, stream); }

std::string_view rest(const Stream& stream) {
  if (stream.cursor > stream.bytes.size()) return {};
  return std::string_view{stream.bytes.data() + stream.cursor, stream.bytes.size() - stream.cursor};
}

bool decode_scalar(std::string_view bytes, std::size_t index, char32_t& code, std::size_t& width) {
  if (index >= bytes.size()) return false;
  const auto lead = static_cast<unsigned char>(bytes[index]);
  if (lead <= 0x7FU) {
    code = lead;
    width = 1;
    return true;
  }
  // F5..FF は先頭になれない。前は F8 90 80 80 を正しい字と取り、置き換えを拒んで進まなかった（L6 の Codex レビュー 2 回目）。
  const std::size_t need = lead >= 0xF5U ? 0 : lead >= 0xF0U ? 4 : lead >= 0xE0U ? 3 : lead >= 0xC2U ? 2 : 0;
  if (need == 0 || index + need > bytes.size()) return false;
  code = lead & (need == 2 ? 0x1FU : need == 3 ? 0x0FU : 0x07U);
  for (std::size_t unit = 1; unit < need; ++unit) {
    const auto next = static_cast<unsigned char>(bytes[index + unit]);
    if ((next & 0xC0U) != 0x80U) return false;
    code = (code << 6) | (next & 0x3FU);
  }
  const char32_t min = need == 2 ? 0x80U : need == 3 ? 0x800U : 0x10000U;
  if (code < min || code > 0x10FFFFU || (code >= 0xD800U && code <= 0xDFFFU)) return false;
  width = need;
  return true;
}

void step_spot(Spot& spot, char32_t code) {
  spot.char_no += 1;
  if (code == U'\n') {
    spot.line += 1;
    spot.line_pos = 1;
    return;
  }
  spot.line_pos += 1;
}

// 壊れた並びは get_char と同じく 1 字に数えて進む。構文の誤りの読み飛ばしは、置き換えていない壊れた並びを含みうる。
// そこで止めると項の途中に残り、次の read が注釈の中を項として読んだ（L6 の Codex レビュー）。
Spot walk_slice(const Stream& stream, std::string_view slice) {
  Spot spot{stream.line, stream.line_pos, stream.char_no};
  std::size_t index = 0;
  while (index < slice.size()) {
    char32_t code = U'\uFFFD';
    std::size_t width = 0;
    if (!decode_scalar(slice, index, code, width)) width = ill_formed_width(slice, index);
    index += width;
    step_spot(spot, code);
  }
  return spot;
}

void advance_slice(Stream& stream, std::string_view slice) {
  note_input(stream, slice);
  stream.cursor += slice.size();
}

// ファイルは開くときに BOM を処理済みなので、bom(false) 明示時や二重 BOM の 2 個目を飛ばさないよう
// 標準・メモリの流れの先頭（char_no == 0）だけで U+FEFF をスキップする。
bool at_stream_start(const Stream& stream) { return stream.kind != Stream::Kind::File && stream.char_no == 0; }

// 誤りの位置は失敗した所のバイト位置まで流れの数え方で進めて求める。字句解析器の行と列から戻すと、CR だけの改行を
// 解析器は数えて流れは数えないので行に届かず、切り出しの終わりまで進んだ（レビュー L-30）。バイト位置は BOM と
// char_conversion にも左右されない。流れの頭の BOM は get_char と同じく 1 字に数える。
Spot at_token(const Stream& stream, std::string_view slice, std::size_t byte) {
  return walk_slice(stream, slice.substr(0, std::min(byte, slice.size())));
}

// ADR 0007 の syntax(stream(S, Line, LinePos, CharNo), Token)。入力の終わりでは Token が ''。
Cell syntax_place(Impl& machine, Cell culprit, const Spot& spot, std::string_view token) {
  const std::array<Cell, 4> args{culprit, machine.heap.integer(static_cast<std::int64_t>(spot.line)),
                                 machine.heap.integer(static_cast<std::int64_t>(spot.line_pos)),
                                 machine.heap.integer(static_cast<std::int64_t>(spot.char_no))};
  const std::array<Cell, 2> both{machine.heap.structure(machine.atoms.intern("stream"), args),
                                 machine.heap.atom(machine.atoms.intern(token))};
  return machine.heap.structure(machine.atoms.intern("syntax"), both);
}

// U+FFFD に置き換えた壊れた並び。at は stream.bytes の中の位置、bytes は元のバイト。
struct Splice {
  std::size_t at = 0;
  std::string bytes;
};

// 次に置き換える壊れた並びの、読む字の中の位置。字句の誤りはその位置。構文の誤りは、読み飛ばした所の中の最初の
// 壊れた並び。読み飛ばしは注釈の中の壊れた並びを注釈の終わりと取り、注釈の中の終止符で止まって、次の read が
// 注釈の中を項として読んだ（L6 の Codex レビュー）。置き換えて読み直せば、注釈を最後まで飛ばす。
std::optional<std::size_t> next_fault(const Stream& stream, const SyntaxFailure& failure, std::size_t consumed) {
  if (failure.reason == SyntaxReason::InvalidUtf8) return failure.byte;
  const std::string_view slice = rest(stream);
  const std::size_t limit = std::min(consumed, slice.size());
  std::size_t index = 0;
  while (index < limit) {
    char32_t code = 0;
    std::size_t width = 0;
    if (!decode_scalar(slice, index, code, width)) return index;
    index += width;
  }
  return std::nullopt;
}

// 末尾で切れた有効な UTF-8 プレフィックスか。後続バイトの到着で正常文字になり得るため、まだ U+FFFD に確定しない。
bool pending_utf8_prefix(std::string_view bytes, std::size_t index) {
  if (index >= bytes.size()) return false;
  const auto lead = static_cast<unsigned char>(bytes[index]);
  const std::size_t need = lead >= 0xC2U && lead <= 0xDFU   ? 2
                           : lead >= 0xE0U && lead <= 0xEFU ? 3
                           : lead >= 0xF0U && lead <= 0xF4U ? 4
                                                            : 0;
  if (need == 0) return false;
  const std::size_t taken = ill_formed_width(bytes, index);
  return taken < need && index + taken == bytes.size();
}

// 壊れた並びの最大の部分を U+FFFD の UTF-8 1 つにし、その位置から読み直す（get_char と同じ幅、レビュー L6）。
// そこが正しい字なら置き換えない。置き換えると同じ所で失敗し続け、読み直しが止まらない。
bool splice_fffd(Stream& stream, std::size_t index, std::vector<Splice>& splices) {
  const std::string_view slice = rest(stream);
  char32_t code = 0;
  std::size_t valid = 0;
  if (index >= slice.size() || decode_scalar(slice, index, code, valid)) return false;
  const std::size_t width = ill_formed_width(slice, index);
  splices.push_back(Splice{stream.cursor + index, std::string{slice.substr(index, width)}});
  stream.bytes.replace(stream.cursor + index, width, "\xEF\xBF\xBD");
  return true;
}

// 読むための置き換えを元のバイトに戻す。後ろから戻すので、前の置き換えの位置はずれない。U+FFFD も壊れた並びも
// 1 文字に数えるので、行と列はそのまま。戻さないと、位置を戻して読み直したとき誤りでなく U+FFFD が返る。
// error のときだけでなく replace のときも戻す。流れはファイルのバイトを持ち、読むたびに今の旗で決める（レビュー M-32）。
void restore_splices(Stream& stream, const std::vector<Splice>& splices) {
  for (auto splice = splices.rbegin(); splice != splices.rend(); ++splice) {
    stream.bytes.replace(splice->at, 3, splice->bytes);
    if (splice->at < stream.cursor) stream.cursor = stream.cursor + splice->bytes.size() - 3;
  }
}

// 置き換えは関数を抜けるときに必ず戻す。読み直しや raise_syntax がヒープの上限（ResourceLimit）で抜けると、前は戻す
// 処理を飛ばし、後の get_char/2 が representation_error でなく U+FFFD を返した（レビュー R-M05）。戻すバイトは 3 バイト
// 以下で U+FFFD の 3 バイトより長くないので、戻すときに文字列は伸びない。
class SpliceGuard {
 public:
  explicit SpliceGuard(Stream& stream) : stream_(stream) {}
  SpliceGuard(const SpliceGuard&) = delete;
  SpliceGuard& operator=(const SpliceGuard&) = delete;
  ~SpliceGuard() { restore(); }
  std::vector<Splice>& splices() { return splices_; }
  void restore() {
    restore_splices(stream_, splices_);
    splices_.clear();
  }

 private:
  Stream& stream_;
  std::vector<Splice> splices_;
};

// 今回の消費範囲 [cursor, end) に一時置換が含まれるか。終止符確認の先読みだけに掛かった未消費の不正バイトは
// ストリームに残るため、今回は失敗させず次の読み込みで 1 回だけ representation_error にする（replace と同じ位置）。
bool spliced_before(const std::vector<Splice>& splices, std::size_t end) {
  for (const Splice& splice : splices) {
    if (splice.at < end) return true;
  }
  return false;
}

// 終止符確認の先読み 1 文字（と同じ行末の空白・改行 1 行分まで）だけを REPL 応答前で捨てる対象にする。
// 再読み込みで余分に引いた後続行や 2 行目の空行（CR の次の CRLF 等）まで先読み扱いにしない。
std::size_t lookahead_span(std::string_view tail) {
  if (tail.empty()) return 0;
  char32_t code = 0;
  std::size_t first = 0;
  if (!decode_scalar(tail, 0, code, first)) first = ill_formed_width(tail, 0);
  if (tail[0] == '\n') return first;
  if (tail[0] == '\r') return first < tail.size() && tail[first] == '\n' ? first + 1 : first;
  std::size_t pos = first;
  while (pos < tail.size() && (tail[pos] == ' ' || tail[pos] == '\t')) ++pos;
  if (pos < tail.size() && tail[pos] == '\n') return pos + 1;
  if (pos < tail.size() && tail[pos] == '\r') {
    return pos + 1 < tail.size() && tail[pos + 1] == '\n' ? pos + 2 : pos + 1;
  }
  return first;
}

// 項（または誤り）の後ろに標準入力から足した字（from から先）を、読み取り口へ返す。終止符を確かめるためだけに読んだ字で、
// 返さないと user_input に残り、REPL が次の行として読めない（レビュー M12）。peek_char が前に取り込んだ字は残す。
void give_back(const Impl& machine, Stream& stream, std::size_t from) {
  if (stream.kind != Stream::Kind::Standard || machine.disable_stdin || stream.bytes.size() <= from) return;
  const std::string_view tail = std::string_view{stream.bytes}.substr(from);
  const std::size_t lookahead_end = from + lookahead_span(tail);
  while (stream.bytes.size() > from) {
    const std::size_t index = stream.bytes.size() - 1;
    standard_input_unget(stream.bytes.back(), index < lookahead_end);
    stream.bytes.pop_back();
  }
  stream.returned_end = std::min(stream.returned_end, stream.bytes.size());
}

// user_input の読み取り途中で ResourceLimit 等が起きたら、今回の読み取りが積んだ未消費バイトを破棄する（M-4）。
class StdinReadGuard {
 public:
  StdinReadGuard(Stream& stream, std::size_t had) noexcept : stream_(stream), had_(had) {}
  StdinReadGuard(const StdinReadGuard&) = delete;
  StdinReadGuard& operator=(const StdinReadGuard&) = delete;
  ~StdinReadGuard() {
    if (!active_ || stream_.kind != Stream::Kind::Standard) return;
    const std::size_t floor = std::max(had_, stream_.cursor);
    if (stream_.bytes.size() > floor) {
      stream_.bytes.resize(floor);
      if (floor == 0) std::string{}.swap(stream_.bytes);
      else stream_.bytes.shrink_to_fit();
    }
    stream_.returned_end = std::min(stream_.returned_end, stream_.bytes.size());
  }
  void commit() noexcept { active_ = false; }

 private:
  Stream& stream_;
  std::size_t had_ = 0;
  bool active_ = true;
};

// 構文の誤りは、その項の終止符まで進めてから出す。ヒープ確保の前に一時置換の復元と先読み返却を済ませる。
void raise_syntax(Impl& machine, const Goal& goal, Stream& stream, SpliceGuard& guard, StdinReadGuard& stdin_guard,
                  std::size_t had, const SyntaxFailure& failure, std::size_t consumed, Cell culprit) {
  if (failure.reason == SyntaxReason::InvalidUtf8) {
    // 置き換える位置が見つからないときだけここに来る。進めずに出す。
    guard.restore();
    give_back(machine, stream, std::max(had, stream.cursor));
    drop_consumed(stream);
    stdin_guard.commit();
    raise_formal(machine, formal_representation(machine, "character"), goal.name, goal.arity);
    return;
  }
  const std::string_view slice = rest(stream);
  const Spot spot = at_token(stream, slice, failure.byte);
  const std::size_t take = consumed > slice.size() ? slice.size() : consumed;
  advance_slice(stream, slice.substr(0, take));
  guard.restore();
  give_back(machine, stream, std::max(had, stream.cursor));
  drop_consumed(stream);
  stdin_guard.commit();
  const Cell key = machine.heap.atom(machine.atoms.intern(syntax_key(failure.reason)));
  raise_formal_extra(machine, formal_syntax(machine, key), goal.name, goal.arity,
                     syntax_place(machine, culprit, spot, failure.token));
}

Spec spec_of(const Goal& goal, bool term_pred) {
  Spec spec;
  if (term_pred && goal.arity == 3) {
    spec.has_stream = true;
    spec.has_options = true;
    spec.term_at = 1;
    spec.options_at = 2;
    return spec;
  }
  if (term_pred) {
    spec.has_options = true;
    spec.options_at = 1;
    return spec;
  }
  if (goal.arity == 2) {
    spec.has_stream = true;
    spec.term_at = 1;
  }
  return spec;
}

OptShape scan_options(const Impl& machine, Cell options, std::vector<Cell>& items) {
  const WalkedList walked = walk_list(machine, options);
  if (walked.shape == ListShape::Variable || walked.shape == ListShape::Partial) return OptShape::Inst;
  if (walked.shape != ListShape::Proper) return OptShape::Type;
  for (Cell item : walked.items) {
    if (machine.heap.unbound(machine.heap.deref(item))) return OptShape::Inst;
  }
  items = walked.items;
  return OptShape::Ok;
}

bool compound_one(const Impl& machine, Cell cell, std::string_view& name, Cell& arg) {
  cell = machine.heap.deref(cell);
  if (cell.tag() != Tag::Str || machine.heap.functor_arity(cell) != 1) return false;
  name = machine.atoms.name(machine.heap.functor_atom(cell));
  arg = machine.heap.arg(cell, 0);
  return true;
}

bool reject_option(Impl& machine, const Goal& goal, Cell item, std::vector<Chosen>& chosen) {
  std::string_view name;
  Cell arg{};
  if (!compound_one(machine, item, name, arg)) return raise_domain(machine, goal, "read_option", item);
  if (name == "variables" || name == "variable_names" || name == "singletons") {
    // リストでない引数を単一化の失敗にすると、読む前の domain_error にならない。
    if (walk_list(machine, arg).shape == ListShape::Bad) return raise_domain(machine, goal, "read_option", item);
    const ReadOpt kind = name == "variables" ? ReadOpt::Vars : name == "variable_names" ? ReadOpt::Names : ReadOpt::Singles;
    chosen.push_back(Chosen{kind, arg});
    return false;
  }
  if (name != "quoted") return raise_domain(machine, goal, "read_option", item);
  const Cell flag = machine.heap.deref(arg);
  if (machine.heap.unbound(flag)) return raise_inst(machine, goal);
  if (flag.tag() == Tag::Atom) {
    const auto text = atom_text(machine, flag);
    if (text == "true" || text == "false") return false;
  }
  return raise_domain(machine, goal, "read_option", item);
}

Cell name_pair(Impl& machine, const VarName& var) {
  const std::array<Cell, 2> args{machine.heap.atom(machine.atoms.intern(var.name)), var.cell};
  return machine.heap.structure(machine.atoms.intern("="), args);
}

Cell name_list(Impl& machine, const std::vector<VarName>& vars) {
  std::vector<Cell> items;
  items.reserve(vars.size());
  for (const VarName& var : vars) items.push_back(name_pair(machine, var));
  return list_from_cells(machine, items);
}

void bind_read(Impl& machine, const Goal& goal, Cell term_cell, const std::vector<Chosen>& chosen, const ReadTerm& read) {
  if (!do_unify(machine, term_cell, read.term)) {
    machine.failed = true;
    return;
  }
  for (const Chosen& one : chosen) {
    Cell value = list_from_cells(machine, {});
    if (one.kind == ReadOpt::Vars) value = list_from_cells(machine, read.variables);
    else if (one.kind == ReadOpt::Names) value = name_list(machine, read.names);
    else value = name_list(machine, read.singletons);
    if (!do_unify(machine, one.arg, value)) {
      machine.failed = true;
      return;
    }
  }
  machine.ip = goal.cont;
}

ReadTerm eof_term(Impl& machine) {
  ReadTerm term;
  term.term = machine.heap.atom(machine.atoms.intern("end_of_file"));
  return term;
}

// 標準入力から、読み手が止まりうるところ（Lexer::scout）か終わりまで足す。足すたびに頭から読み直すと、時間が
// 項の長さの 2 乗で伸びた（19 KB のリストで 8 秒、stdin_scale_test）。読み手が終止符で止まるのは、その後ろの字が
// 届いたとき（Lexer::may_end_before_last）だけなので、間の字で読み直しても結果は変わらない。その字が引用や注釈の
// 中かは、下見が前の下見の切れた所（引用や注釈の中でも）から字句だけ読んで見分ける。終止符でない所で止まる誤りでも、
// 長い入力を読めば同じ所で止まり、余りは give_back が返す。戻り値は 1 字でも足したか。終わりに当たれば ended を
// 立て、もう読まない。
// ファイルは塊で足すので、塊の中で may_end_before_last が真になる長さ（Lexer::next_mark）ごとに同じ下見をする。
// 足した分の最後の 2 字だけを見ると、塊の切れ目がたまたま終止符の後ろに来るかファイルが終わるまで足し続け、最初の
// read がファイル全体を読み込んだ（レビュー 2026-11-20 の H-23）。下見を挟まず塊ごとに読み直すと、塊の上限 8 MiB を
// 越える項で頭から読む仕事が積もった（引用に . と空白の並ぶ 28 MB のリストで 2.0 秒から 4.0 秒）。
bool pull_to_mark(Impl& machine, Stream& stream, bool& ended, bool& io_error, Lexer::Scout& scout) {
  bool pulled = false;
  const CharConv* conv = &machine.char_conv;
  const bool skip_bom = at_stream_start(stream);
  if (stream.kind != Stream::Kind::Standard) {
    while (true) {
      std::size_t from = rest(stream).size();
      const PullStatus status = pull_byte(machine, stream);
      if (status == PullStatus::Error) {
        io_error = true;
        ended = true;
        return false;
      }
      if (status == PullStatus::Eof) break;
      pulled = true;
      const std::string_view source = rest(stream);
      while (const std::optional<std::size_t> mark = Lexer::next_mark(source, from, conv, machine.japanese_punct)) {
        if (Lexer::scout(source.substr(0, *mark), conv, machine.japanese_punct, scout, skip_bom)) return true;
        from = *mark;
      }
    }
    ended = true;
    return pulled;
  }
  while (true) {
    const PullStatus status = pull_byte(machine, stream);
    if (status == PullStatus::Error) {
      io_error = true;
      ended = true;
      return false;
    }
    if (status == PullStatus::Eof) break;
    pulled = true;
    const std::string_view source = rest(stream);
    if (Lexer::may_end_before_last(source, &machine.char_conv, machine.japanese_punct) &&
        Lexer::scout(source, &machine.char_conv, machine.japanese_punct, scout, skip_bom)) {
      return true;
    }
  }
  ended = true;
  return pulled;
}

// 演算子は呼び手の文脈モジュールの見え方で読む（ADR 0006）。
// 一時置換（U+FFFD）中に give_back すると置換バイトの返却や 2 回目以降の初期水位 had の上書きを招くため、
// 先読みの返却は deliver が restore_splices を終えた直後に初期水位 had を使って一括で行う。
Intake intake_term(Impl& machine, Stream& stream, std::uint32_t module, bool ended = false) {
  Lexer::Scout scout;
  const std::size_t mark = machine.heap.size();
  while (true) {
    const std::string_view slice = rest(stream);
    Reader reader(slice, machine.heap, op_view(machine, module), current_double_quotes(machine),
                  &machine.char_conv);
    reader.set_fullwidth(machine.japanese_punct);
    reader.set_skip_bom(at_stream_start(stream));
    ReadOutcome outcome = reader.next();
    const std::size_t consumed = reader.consumed();
    // 標準入力は、読んだ先に字が残るか本当の終端まで足す。項が閉じても終止符が切れ目の最後の字なら、
    // 次の字を見るまで終止符と決まらない（6.4.8、1. の次が 5 なら 1.5）。次の字が無ければ終端の前の終止符である。
    if (consumed < slice.size()) {
      return Intake{std::move(outcome), consumed, false, ended};
    }
    // 確定済みの不正 UTF-8 が既に入っているなら、追加読み取りでブロックする前に deliver へ戻して U+FFFD 置換を試し、
    // char_conversion('\xFFFD\', ...) で終止符・確認文字が成立している場合にその場で終えられるようにする。
    if (!ended && outcome.failure) {
      const std::optional<std::size_t> fault = next_fault(stream, *outcome.failure, consumed);
      if (fault && !pending_utf8_prefix(slice, *fault)) {
        return Intake{std::move(outcome), consumed, false, ended};
      }
    }
    // 失敗・不完全読みの死んだ部分項セルを pull_to_mark の予算判定前に解放する（M-3）。
    if (!outcome.term && machine.heap.size() > mark) machine.heap.truncate(mark);
    // 終わりに当たった後は読み直した結果を返す。もう一度読むと、端末の Ctrl-D 1 回で 2 回終わりを見る。
    bool io_error = false;
    if (ended || !pull_to_mark(machine, stream, ended, io_error, scout)) {
      if (io_error) {
        if (machine.heap.size() > mark) machine.heap.truncate(mark);
        return Intake{{}, 0, true, ended};
      }
      // 項が読めた後の終わりは終止符の区切りとしてだけ使う。印を残すと、端末で foo. の後の Ctrl-D が
      // REPL の次の行の読みまで終わらせる。パイプは下ろしても次の読みでまた終わりを見る。
      if (outcome.term && stream.kind == Stream::Kind::Standard && !machine.disable_stdin) standard_input_clear();
      return Intake{std::move(outcome), consumed, false, ended};
    }
    // 再試行前に前回試行が積んだ部分項セル（outcome.term がある場合も含む）を解放する（M-3）。
    if (machine.heap.size() > mark) machine.heap.truncate(mark);
  }
}

// error でも replace と同じく U+FFFD に置き換えて読み、項の終わり（構文の誤りなら、その読み飛ばしの後）まで進めてから、
// 元のバイトに戻して representation_error を出す。流れの位置は replace のときと同じになる（iso-notes 第4節の決定 A、
// レビュー L6）。壊れた並びの直後で止めると、注釈や引用の中の字を次の read が項として読んだ（L6 の敵対的レビュー A1）。
// 読み直す前に、失敗した読みが作った項をヒープから捨てる。捨てないと壊れた並びの数だけ前半の項が積もり、
// catch できる誤りの代わりに --heap-max で止まった（L6 の Codex レビュー）。読む間に GC は動かない。
void deliver(Impl& machine, const Goal& goal, Stream& stream, StdinReadGuard& stdin_guard, std::size_t heap_mark,
             std::size_t had, Intake intake, Cell term_cell, const std::vector<Chosen>& chosen, Cell culprit) {
  SpliceGuard guard(stream);
  std::vector<Splice>& splices = guard.splices();
  while (!intake.io_error && intake.outcome.failure) {
    const std::optional<std::size_t> fault = next_fault(stream, *intake.outcome.failure, intake.consumed);
    if (!fault || !splice_fffd(stream, *fault, splices)) break;
    if (machine.heap.size() >= heap_mark) machine.heap.truncate(heap_mark);
    intake = intake_term(machine, stream, goal.module, intake.ended);
  }
  if (intake.io_error) {
    guard.restore();
    if (machine.heap.size() >= heap_mark) machine.heap.truncate(heap_mark);
    raise_formal(machine, formal_system(machine), goal.name, goal.arity);
    return;
  }
  const std::string_view slice = rest(stream);
  const std::size_t take = intake.consumed > slice.size() ? slice.size() : intake.consumed;
  const bool refused = !machine.utf8_replace && spliced_before(splices, stream.cursor + take);
  if (intake.outcome.failure && !refused) {
    raise_syntax(machine, goal, stream, guard, stdin_guard, had, *intake.outcome.failure, intake.consumed, culprit);
    return;
  }
  advance_slice(stream, slice.substr(0, take));
  guard.restore();
  give_back(machine, stream, std::max(had, stream.cursor));
  drop_consumed(stream);
  stdin_guard.commit();
  if (refused) {
    raise_formal(machine, formal_representation(machine, "character"), goal.name, goal.arity);
    return;
  }
  if (!intake.outcome.term) {
    stream.past_end = true;
    bind_read(machine, goal, term_cell, chosen, eof_term(machine));
    return;
  }
  bind_read(machine, goal, term_cell, chosen, *intake.outcome.term);
}

bool prepare(Impl& machine, const Goal& goal, const Spec& spec, std::size_t& index, std::vector<Chosen>& chosen,
             Cell& culprit) {
  if (spec.has_stream && machine.heap.unbound(machine.heap.deref(goal.arg(machine, 0)))) return raise_inst(machine, goal);
  std::vector<Cell> items;
  OptShape shape = OptShape::Ok;
  if (spec.has_options) shape = scan_options(machine, goal.arg(machine, spec.options_at), items);
  if (shape == OptShape::Inst) return raise_inst(machine, goal);
  ResolvedStream resolved{machine.current_in, !machine.streams.is_open(machine.current_in)};
  if (spec.has_stream && resolve_stream(machine, goal, goal.arg(machine, 0), resolved)) return true;
  if (shape == OptShape::Type) return raise_type(machine, goal, "list", goal.arg(machine, spec.options_at));
  for (Cell item : items) {
    if (reject_option(machine, goal, item, chosen)) return true;
  }
  culprit = spec.has_stream ? goal.arg(machine, 0) : stream_named(machine, resolved.id);
  if (reject_closed(machine, goal, resolved, culprit) ||
      reject_input(machine, goal, machine.streams.at(resolved.id), culprit)) {
    return true;
  }
  index = resolved.id;
  return false;
}

void run_one(Impl& machine, const Goal& goal, bool term_pred) {
  const Spec spec = spec_of(goal, term_pred);
  std::size_t index = 0;
  std::vector<Chosen> chosen;
  Cell culprit{};
  if (prepare(machine, goal, spec, index, chosen, culprit)) return;
  Stream& stream = machine.streams.at(index);
  if (stream.past_end && stream.eof_action == Stream::EofAction::Error) {
    raise_permit(machine, goal, "past_end_of_stream", culprit);
    return;
  }
  if (stream.past_end && stream.eof_action == Stream::EofAction::Reset) reset_at_end(machine, stream);
  const Cell term_cell = goal.arg(machine, spec.term_at);
  if (stream.past_end) {
    bind_read(machine, goal, term_cell, chosen, eof_term(machine));
    return;
  }
  drop_consumed(stream);
  const std::size_t had = stream.bytes.size();
  // SpliceGuard（deliver 内）より外側に置き、例外時は必ず復元→切り詰めの順で破棄する（M-4）。
  StdinReadGuard stdin_guard(stream, had);
  const std::size_t heap_mark = machine.heap.size();
  deliver(machine, goal, stream, stdin_guard, heap_mark, had, intake_term(machine, stream, goal.module), term_cell,
          chosen, culprit);
}

}  // namespace

void note_input(Stream& stream, std::string_view slice) {
  const Spot spot = walk_slice(stream, slice);
  stream.line = spot.line;
  stream.line_pos = spot.line_pos;
  stream.char_no = spot.char_no;
  stream.past_end = false;
}

bool run_read(Impl& machine, const Goal& goal) {
  const auto name = machine.atoms.name(goal.name);
  if (name == "read_term" && (goal.arity == 2 || goal.arity == 3)) {
    run_one(machine, goal, true);
    return true;
  }
  if (name == "read" && (goal.arity == 1 || goal.arity == 2)) {
    run_one(machine, goal, false);
    return true;
  }
  return false;
}

}  // namespace mosa
