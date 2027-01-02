// 規格 8.12.1 get_char/1,2、get_code/1,2。8.12.2 peek_char/1,2、peek_code/1,2。
// 8.12.3 put_char/1,2、put_code/1,2、nl/0,1。
// get_char(+stream_or_alias, ?in_character) / get_char(?in_character)
// peek_char(+stream_or_alias, ?in_character) / peek_char(?in_character)
// get_code(+stream_or_alias, ?in_character_code) / get_code(?in_character_code)
// peek_code(+stream_or_alias, ?in_character_code) / peek_code(?in_character_code)
//   終端は -1。peek は位置を変えない。流れを先に調べ、コードの型は消費の前。
// put_char(+stream_or_alias, +character) / put_char(+character)
// put_code(+stream_or_alias, +character_code) / put_code(+character_code)
// nl(@stream_or_alias) / nl
//   改行は U+000A 一つ。コードの具体化は流れより先、型は書き込む前。
//   instantiation_error, domain_error(stream_or_alias), existence_error(stream),
//   type_error(in_character), type_error(integer), type_error(character),
//   permission_error(input, stream), permission_error(input, binary_stream),
//   permission_error(input, past_end_of_stream),
//   permission_error(output, stream), permission_error(output, binary_stream),
//   representation_error(character), representation_error(in_character_code),
//   representation_error(character_code), system_error
// 壊れた並び（最大の部分）は 1 文字として進む。invalid_utf8 が error なら representation_error(character)、
// replace なら U+FFFD。peek は進めない。
// tab(+evaluable) / tab(+stream_or_alias, +evaluable)。非 ISO（SPEC 第7節の段階 G、レビュー M11）。
//   SWI-Prolog の pl-file.c と同じく流れを先に調べ、次に N を is/2 と同じく評価し、0 以下なら何も書かない。
//   流れの誤りは nl/1 と同じ。加えて instantiation_error, type_error(evaluable, F/A),
//   type_error(integer_expression, N)（値が整数でない。N は評価する前の式）と評価の誤り、
//   resource_error(cyclic_term)（循環する式、iso-notes 7.3.3）
//   N が Big（フェーズ10、設計の 8）なら、負は何も書かず、正はどの予算にも収まらないため即座に ResourceLimit("heap_limit") で止める（BUG-11A）。
// コードの Big は範囲の外の int64 と同じく representation_error(in_character_code) か
// representation_error(character_code)、'$stream'(N) の N が Big なら existence_error(stream)（stream_number）。
// テスト: tests/pl/chars.pl, tests/pl/japanese.pl, tests/pl/utilities.pl, tests/pl/bigint.pl, tests/cpp/stream_test.cpp,
//   tests/cpp/stream_read_test.cpp, tests/cpp/stream_open_safety_test.cpp, tests/cpp/stream_budget_test.cpp

#include "../machine/internal.hpp"

#include "mosa/console.hpp"

#include <array>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>

namespace mosa {
namespace {

enum class Step { Char, Need, Eof, Bad, Error };

struct Got {
  Step step = Step::Bad;
  char32_t code = 0;
  std::size_t width = 0;
};

bool raise_inst(Impl& machine, const Goal& goal) {
  raise_formal(machine, formal_instantiation(machine), goal.name, goal.arity);
  return true;
}

bool raise_type(Impl& machine, const Goal& goal, std::string_view type, Cell culprit) {
  raise_formal(machine, formal_type(machine, type, culprit), goal.name, goal.arity);
  return true;
}

bool raise_domain(Impl& machine, const Goal& goal, Cell culprit) {
  raise_formal(machine, formal_domain(machine, "stream_or_alias", culprit), goal.name, goal.arity);
  return true;
}

bool raise_exists(Impl& machine, const Goal& goal, Cell culprit) {
  raise_formal(machine, formal_existence(machine, "stream", culprit), goal.name, goal.arity);
  return true;
}

bool raise_permit(Impl& machine, const Goal& goal, std::string_view action, std::string_view type, Cell culprit) {
  raise_formal(machine, formal_permission(machine, action, type, culprit), goal.name, goal.arity);
  return true;
}

std::string_view atom_text(const Impl& machine, Cell cell) {
  return machine.atoms.name(static_cast<std::uint32_t>(cell.raw() >> 3));
}

bool is_cont(unsigned char byte) { return (byte & 0xC0U) == 0x80U; }

Got classify(std::string_view bytes, std::size_t cursor) {
  Got got;
  if (cursor >= bytes.size()) {
    got.step = Step::Need;
    got.width = 1;
    return got;
  }
  const auto lead = static_cast<unsigned char>(bytes[cursor]);
  if (lead <= 0x7FU) {
    got.step = Step::Char;
    got.code = lead;
    got.width = 1;
    return got;
  }
  std::size_t width = 0;
  char32_t code = 0;
  if (lead >= 0xC2U && lead <= 0xDFU) {
    width = 2;
    code = lead & 0x1FU;
  } else if (lead >= 0xE0U && lead <= 0xEFU) {
    width = 3;
    code = lead & 0x0FU;
  } else if (lead >= 0xF0U && lead <= 0xF4U) {
    width = 4;
    code = lead & 0x07U;
  } else {
    return got;
  }
  if (cursor + width > bytes.size()) {
    got.step = Step::Need;
    got.width = width;
    return got;
  }
  for (std::size_t index = 1; index < width; ++index) {
    const auto unit = static_cast<unsigned char>(bytes[cursor + index]);
    if (!is_cont(unit)) return got;
    code = (code << 6) | (unit & 0x3FU);
  }
  const char32_t min = width == 2 ? 0x80U : width == 3 ? 0x800U : 0x10000U;
  if (code < min || code > 0x10FFFFU || (code >= 0xD800U && code <= 0xDFFFU)) return got;
  got.step = Step::Char;
  got.code = code;
  got.width = width;
  return got;
}

PullStatus pull_byte(Impl& machine, Stream& stream) { return pull_stream(machine, stream); }

Got next_scalar(Impl& machine, Stream& stream) {
  while (true) {
    Got got = classify(stream.bytes, stream.cursor);
    if (got.step != Step::Need) return got;
    const PullStatus pulled = pull_byte(machine, stream);
    if (pulled == PullStatus::More) continue;
    if (pulled == PullStatus::Error) {
      got.step = Step::Error;
      return got;
    }
    got.step = stream.cursor >= stream.bytes.size() ? Step::Eof : Step::Bad;
    return got;
  }
}

void advance(Stream& stream, char32_t code, std::size_t width) {
  stream.cursor += width;
  stream.char_no += 1;
  stream.past_end = false;
  if (code == U'\n') {
    stream.line += 1;
    stream.line_pos = 1;
  } else {
    stream.line_pos += 1;
  }
}

bool resolve_stream(Impl& machine, const Goal& goal, Cell term, ResolvedStream& out) {
  const Cell cell = machine.heap.deref(term);
  if (machine.heap.unbound(cell)) return raise_inst(machine, goal);
  if (cell.tag() == Tag::Atom) {
    const auto found = machine.streams.lookup_alias(atom_text(machine, cell));
    if (found.state == StreamTable::AliasState::Unknown) return raise_domain(machine, goal, cell);
    out = ResolvedStream{found.id, found.state == StreamTable::AliasState::Closed};
    return false;
  }
  const bool shaped = cell.tag() == Tag::Str && machine.heap.functor_arity(cell) == 1 &&
                      machine.atoms.name(machine.heap.functor_atom(cell)) == "$stream";
  if (!shaped) return raise_domain(machine, goal, cell);
  const Cell arg = machine.heap.deref(machine.heap.arg(cell, 0));
  if (!is_integer_tag(arg.tag())) return raise_domain(machine, goal, cell);
  const auto number = stream_number(machine, arg);
  if (!number) return raise_exists(machine, goal, cell);
  out = ResolvedStream{*number, !machine.streams.is_open(*number)};
  return false;
}

Cell stream_culprit(Impl& machine, const Goal& goal, std::size_t index) {
  if (goal.arity == 2) return goal.arg(machine, 0);
  if (const Stream* stream = machine.streams.find(index); stream && stream->alias) {
    return machine.heap.atom(machine.atoms.intern(*stream->alias));
  }
  const std::string text = "$stream";
  const auto name = machine.atoms.intern(text);
  return machine.heap.structure(name, std::array<Cell, 1>{machine.heap.integer(static_cast<std::int64_t>(index))});
}

bool reject_closed(Impl& machine, const Goal& goal, const ResolvedStream& resolved, Cell culprit) {
  if (!resolved.closed) return false;
  return raise_exists(machine, goal, culprit);
}

bool reject_input(Impl& machine, const Goal& goal, const Stream& stream, Cell culprit) {
  if (stream.mode != Stream::Mode::Read) return raise_permit(machine, goal, "input", "stream", culprit);
  if (stream.data == Stream::Data::Binary) return raise_permit(machine, goal, "input", "binary_stream", culprit);
  return false;
}

bool reject_output(Impl& machine, const Goal& goal, const Stream& stream, Cell culprit) {
  if (stream.mode == Stream::Mode::Read) return raise_permit(machine, goal, "output", "stream", culprit);
  if (stream.data == Stream::Data::Binary) return raise_permit(machine, goal, "output", "binary_stream", culprit);
  return false;
}

bool reject_in_code(Impl& machine, const Goal& goal, Cell cell) {
  cell = machine.heap.deref(cell);
  if (machine.heap.unbound(cell)) return false;
  if (!is_integer_tag(cell.tag())) return raise_type(machine, goal, "integer", cell);
  // Big はどの符号でも -1 でも Unicode の範囲でもない。終端の印 -1 だけを code_point_cell の外で足す。
  const bool code =
      code_point_cell(machine, cell) || (cell.tag() != Tag::Big && machine.heap.integer_value(cell) == -1);
  if (!code) {
    raise_formal(machine, formal_representation(machine, "in_character_code"), goal.name, goal.arity);
    return true;
  }
  return false;
}

bool reject_in_char(Impl& machine, const Goal& goal, Cell cell) {
  cell = machine.heap.deref(cell);
  if (machine.heap.unbound(cell)) return false;
  char32_t code = 0;
  if (cell.tag() == Tag::Atom && (atom_text(machine, cell) == "end_of_file" || one_char_atom(machine, cell, code))) {
    return false;
  }
  return raise_type(machine, goal, "in_character", cell);
}

bool reject_put_code(Impl& machine, const Goal& goal, Cell cell, char32_t& code) {
  cell = machine.heap.deref(cell);
  if (machine.heap.unbound(cell)) return raise_inst(machine, goal);
  if (!is_integer_tag(cell.tag())) return raise_type(machine, goal, "integer", cell);
  if (!code_point_cell(machine, cell)) {
    raise_formal(machine, formal_representation(machine, "character_code"), goal.name, goal.arity);
    return true;
  }
  code = static_cast<char32_t>(machine.heap.integer_value(cell));
  return false;
}

bool reject_put_char(Impl& machine, const Goal& goal, Cell cell, char32_t& code) {
  cell = machine.heap.deref(cell);
  if (machine.heap.unbound(cell)) return raise_inst(machine, goal);
  if (!one_char_atom(machine, cell, code)) return raise_type(machine, goal, "character", cell);
  return false;
}

bool take_char(Impl& machine, const Goal& goal, Stream& stream, Cell culprit, bool peek, bool& eof, char32_t& code) {
  if (stream.past_end && stream.eof_action == Stream::EofAction::Error) {
    return raise_permit(machine, goal, "input", "past_end_of_stream", culprit);
  }
  if (stream.past_end && stream.eof_action == Stream::EofAction::Reset) reset_at_end(machine, stream);
  if (stream.past_end) {
    eof = true;
    return false;
  }
  drop_consumed(stream);
  const Got got = next_scalar(machine, stream);
  if (got.step == Step::Error) {
    raise_formal(machine, formal_system(machine), goal.name, goal.arity);
    return true;
  }
  if (got.step == Step::Bad) {
    // 壊れた並びは 1 文字として進めてから、error なら誤りを出し、replace なら U+FFFD を返す。error で進めないと、
    // 誤りを捕えて読み続けるループが同じ誤りを出し続けた（レビュー L6）。peek は位置を変えない。
    if (!peek) advance(stream, U'\uFFFD', ill_formed_width(stream.bytes, stream.cursor));
    if (!machine.utf8_replace) {
      raise_formal(machine, formal_representation(machine, "character"), goal.name, goal.arity);
      return true;
    }
    eof = false;
    code = U'\uFFFD';
    return false;
  }
  if (got.step == Step::Eof) {
    eof = true;
    if (!peek) stream.past_end = true;
    return false;
  }
  eof = false;
  code = got.code;
  // peek は位置を変えない。get は読んだあとで、照合が失敗しても戻さない。
  if (!peek) advance(stream, got.code, got.width);
  return false;
}

void finish_get(Impl& machine, const Goal& goal, Cell slot, bool eof, char32_t code, bool as_code) {
  Cell value = machine.heap.integer(eof ? -1 : static_cast<std::int64_t>(code));
  if (!as_code) {
    value = eof ? machine.heap.atom(machine.atoms.intern("end_of_file"))
                : machine.heap.atom(machine.atoms.intern_char(code));
  }
  if (!do_unify(machine, slot, value)) machine.failed = true;
  else machine.ip = goal.cont;
}

void emit_os(Impl& machine, std::size_t index, std::string_view chunk) {
  if (index != 1 && index != 2) return;
  std::ostream& out = index == 2 ? standard_err(machine) : standard_out(machine);
  out.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
  // パイプは全バッファになる。標準ストリームは put のたびに出す。
  out.flush();
}

void place_bytes(Impl& machine, Stream& stream, std::string_view chunk) {
  if (!keeps_written(stream)) return;
  if (stream.mode == Stream::Mode::Append) {
    ensure_append_budget(machine, stream, chunk.size());
    if (stream.cursor > stream.bytes.size()) stream.cursor = stream.bytes.size();
    if (stream.cursor < stream.bytes.size()) seek_stream_end(stream);
    note_edit(stream);
    stream.bytes.append(chunk);
    return;
  }
  if (stream.cursor > stream.bytes.size()) stream.cursor = stream.bytes.size();
  if (stream.cursor == stream.bytes.size()) {
    ensure_stream_budget(machine, chunk.size());
    note_edit(stream);
    stream.bytes.append(chunk);
    return;
  }
  const Got got = classify(stream.bytes, stream.cursor);
  const std::size_t room = stream.bytes.size() - stream.cursor;
  const std::size_t old = got.step == Step::Char && got.width <= room ? got.width : 1;
  const std::size_t replace_len = old > room ? room : old;
  if (chunk.size() > replace_len) ensure_stream_budget(machine, chunk.size() - replace_len);
  note_edit(stream);
  stream.bytes.replace(stream.cursor, replace_len, chunk);
}

bool select_stream(Impl& machine, const Goal& goal, bool input, ResolvedStream& out) {
  if (goal.arity == 1) {
    const std::size_t id = input ? machine.current_in : machine.current_out;
    out = ResolvedStream{id, !machine.streams.is_open(id)};
    return false;
  }
  return resolve_stream(machine, goal, goal.arg(machine, 0), out);
}

void run_get(Impl& machine, const Goal& goal, bool peek, bool as_code) {
  ResolvedStream resolved;
  if (select_stream(machine, goal, true, resolved)) return;
  const Cell culprit = stream_culprit(machine, goal, resolved.id);
  if (reject_closed(machine, goal, resolved, culprit) ||
      reject_input(machine, goal, machine.streams.at(resolved.id), culprit)) {
    return;
  }
  const Cell slot = goal.arg(machine, goal.arity == 1 ? 0 : 1);
  if (as_code) {
    if (reject_in_code(machine, goal, slot)) return;
  } else if (reject_in_char(machine, goal, slot)) {
    return;
  }
  bool eof = false;
  char32_t code = 0;
  if (take_char(machine, goal, machine.streams.at(resolved.id), culprit, peek, eof, code)) return;
  finish_get(machine, goal, slot, eof, code, as_code);
}

void write_char(Impl& machine, const Goal& goal, std::size_t index, char32_t code) {
  std::string chunk;
  append_utf8_code(chunk, code);
  Stream& stream = machine.streams.at(index);
  if (stream.kind == Stream::Kind::Standard) emit_os(machine, index, chunk);
  place_bytes(machine, stream, chunk);
  advance(stream, code, chunk.size());
  machine.ip = goal.cont;
}

void run_put(Impl& machine, const Goal& goal, bool as_code) {
  if (goal.arity == 2 && machine.heap.unbound(machine.heap.deref(goal.arg(machine, 0)))) {
    raise_inst(machine, goal);
    return;
  }
  const Cell slot = goal.arg(machine, goal.arity == 1 ? 0 : 1);
  if (machine.heap.unbound(machine.heap.deref(slot))) {
    raise_inst(machine, goal);
    return;
  }
  ResolvedStream resolved;
  if (select_stream(machine, goal, false, resolved)) return;
  const Cell culprit = stream_culprit(machine, goal, resolved.id);
  if (reject_closed(machine, goal, resolved, culprit) ||
      reject_output(machine, goal, machine.streams.at(resolved.id), culprit)) {
    return;
  }
  char32_t code = 0;
  if (as_code) {
    if (reject_put_code(machine, goal, slot, code)) return;
  } else if (reject_put_char(machine, goal, slot, code)) {
    return;
  }
  write_char(machine, goal, resolved.id, code);
}

void run_nl(Impl& machine, const Goal& goal) {
  ResolvedStream resolved{machine.current_out, !machine.streams.is_open(machine.current_out)};
  Cell culprit = stream_culprit(machine, goal, resolved.id);
  if (goal.arity == 1) {
    culprit = goal.arg(machine, 0);
    if (resolve_stream(machine, goal, culprit, resolved)) return;
  }
  if (reject_closed(machine, goal, resolved, culprit) ||
      reject_output(machine, goal, machine.streams.at(resolved.id), culprit)) {
    return;
  }
  write_char(machine, goal, resolved.id, U'\n');
}

void emit_tab_spaces(Impl& machine, std::size_t index, Stream& stream, std::int64_t total) {
  if (!keeps_written(stream)) {
    constexpr std::int64_t kChunk = 256;
    const std::string spaces(static_cast<std::size_t>(kChunk), ' ');
    for (std::int64_t left = total; left > 0; left -= kChunk) {
      const auto size = static_cast<std::size_t>(left >= kChunk ? kChunk : left);
      if (stream.kind == Stream::Kind::Standard) emit_os(machine, index, std::string_view{spaces.data(), size});
      for (std::size_t at = 0; at < size; ++at) advance(stream, U' ', 1);
    }
    return;
  }
  if (static_cast<std::uint64_t>(total) > std::numeric_limits<std::size_t>::max()) throw ResourceLimit("heap_limit");
  const auto count = static_cast<std::size_t>(total);
  if (stream.mode == Stream::Mode::Append) {
    ensure_append_budget(machine, stream, count);
    if (stream.cursor > stream.bytes.size()) stream.cursor = stream.bytes.size();
    if (stream.cursor < stream.bytes.size()) seek_stream_end(stream);
    note_edit(stream);
    stream.bytes.append(count, ' ');
  } else {
    if (stream.cursor > stream.bytes.size()) stream.cursor = stream.bytes.size();
    // バッファを書き換える前に count 文字分の置換長を測り、純増分を原子的に検査する（BUG-11 レビュー M3b）。
    std::size_t src = stream.cursor;
    for (std::size_t step = 0; step < count && src < stream.bytes.size(); ++step) {
      const Got got = classify(stream.bytes, src);
      const std::size_t room = stream.bytes.size() - src;
      const std::size_t old = got.step == Step::Char && got.width <= room ? got.width : 1;
      src += old > room ? room : old;
    }
    const std::size_t replaced = src - stream.cursor;
    const std::size_t growth = count > replaced ? count - replaced : 0;
    ensure_stream_budget(machine, growth);
    note_edit(stream);
    stream.bytes.replace(stream.cursor, replaced, count, ' ');
  }
  stream.cursor += count;
  stream.char_no += count;
  stream.line_pos += count;
  stream.past_end = false;
}

void run_tab(Impl& machine, const Goal& goal) {
  ResolvedStream resolved{machine.current_out, !machine.streams.is_open(machine.current_out)};
  if (goal.arity == 2 && resolve_stream(machine, goal, goal.arg(machine, 0), resolved)) return;
  const Cell culprit = stream_culprit(machine, goal, resolved.id);
  if (reject_closed(machine, goal, resolved, culprit) ||
      reject_output(machine, goal, machine.streams.at(resolved.id), culprit)) {
    return;
  }
  const auto count = eval_int_expression(machine, goal, goal.arg(machine, goal.arity - 1));
  if (!count) return;
  // 正の Big はどの予算にも収まらないため即座に停止する（BUG-11A）。負の Big と 0 以下は何も書かない。
  if (count->big_sign > 0) throw ResourceLimit("heap_limit");
  if (count->big_sign < 0 || count->value <= 0) {
    machine.ip = goal.cont;
    return;
  }
  emit_tab_spaces(machine, resolved.id, machine.streams.at(resolved.id), count->value);
  machine.ip = goal.cont;
}

}  // namespace

// nl/1 と同じ順（流れの形と別名、閉じた流れ、出力の流れか）で調べる。'$stream_column'/2 が使う。検査の写しを
// 別のファイルにもう 1 つ作らないため、ここから出す。
bool select_output_stream(Impl& machine, const Goal& goal, Cell term, std::size_t& index) {
  ResolvedStream resolved;
  if (resolve_stream(machine, goal, term, resolved)) return true;
  if (reject_closed(machine, goal, resolved, term) ||
      reject_output(machine, goal, machine.streams.at(resolved.id), term)) {
    return true;
  }
  index = resolved.id;
  return false;
}

// 壊れた並びは、正しい並びの頭として通る最長の部分（maximal subpart）を 1 つの誤りとする（Unicode 15.0 の 3.9 節、
// 表 3-7）。前は先頭の 1 バイトだけを 1 つとし、末尾で切れた E3 81 が U+FFFD 2 つになった（レビュー L6）。
std::size_t ill_formed_width(std::string_view bytes, std::size_t index) {
  if (index >= bytes.size()) return 0;
  const auto lead = static_cast<unsigned char>(bytes[index]);
  std::size_t width = 0;
  unsigned char low = 0x80U;
  unsigned char high = 0xBFU;
  if (lead >= 0xC2U && lead <= 0xDFU) {
    width = 2;
  } else if (lead >= 0xE0U && lead <= 0xEFU) {
    width = 3;
    if (lead == 0xE0U) low = 0xA0U;
    if (lead == 0xEDU) high = 0x9FU;
  } else if (lead >= 0xF0U && lead <= 0xF4U) {
    width = 4;
    if (lead == 0xF0U) low = 0x90U;
    if (lead == 0xF4U) high = 0x8FU;
  } else {
    return 1;
  }
  std::size_t taken = 1;
  while (taken < width && index + taken < bytes.size()) {
    const auto unit = static_cast<unsigned char>(bytes[index + taken]);
    if (unit < low || unit > high) break;
    low = 0x80U;
    high = 0xBFU;
    ++taken;
  }
  return taken;
}

// get_char が 1 文字として進めるバイト数。正しい並びはその幅、壊れた並びは最大の部分。stream_property の位置と
// set_stream_position、追記で開いたときの位置もこれで数え、読んだ位置とずらさない（L6 の敵対的レビュー A2、A3）。
std::size_t text_char_width(std::string_view bytes, std::size_t index) {
  if (index >= bytes.size()) return 0;
  const Got got = classify(bytes, index);
  if (got.step == Step::Char) return got.width;
  return ill_formed_width(bytes, index);
}

bool text_needs_more(std::string_view bytes, std::size_t index) {
  return index < bytes.size() && classify(bytes, index).step == Step::Need;
}

// eof_action(reset)。ファイルと記憶の流れは先頭へ戻す。標準入力は読んだ分を巻き戻さず、
// 終わりの印を下ろして OS からの続きを待つ（iso-notes 8.11 の決定 B）。端末は Ctrl-D の後も読める。
void reset_at_end(const Impl& machine, Stream& stream) {
  stream.past_end = false;
  if (stream.kind == Stream::Kind::Standard) {
    // disable_stdin サンドボックス（mosa-mcp）ではホストの std::cin / stdin 状態へ干渉しない。
    if (!machine.disable_stdin) standard_input_clear();
    return;
  }
  stream.cursor = stream.bom_bytes;
  stream.char_no = 0;
  stream.line = 1;
  stream.line_pos = 1;
}

bool run_char_io(Impl& machine, const Goal& goal) {
  const auto name = machine.atoms.name(goal.name);
  if (name == "get_char" && (goal.arity == 1 || goal.arity == 2)) {
    run_get(machine, goal, false, false);
    return true;
  }
  if (name == "peek_char" && (goal.arity == 1 || goal.arity == 2)) {
    run_get(machine, goal, true, false);
    return true;
  }
  if (name == "get_code" && (goal.arity == 1 || goal.arity == 2)) {
    run_get(machine, goal, false, true);
    return true;
  }
  if (name == "peek_code" && (goal.arity == 1 || goal.arity == 2)) {
    run_get(machine, goal, true, true);
    return true;
  }
  if (name == "put_char" && (goal.arity == 1 || goal.arity == 2)) {
    run_put(machine, goal, false);
    return true;
  }
  if (name == "put_code" && (goal.arity == 1 || goal.arity == 2)) {
    run_put(machine, goal, true);
    return true;
  }
  if (name == "nl" && goal.arity <= 1) {
    run_nl(machine, goal);
    return true;
  }
  if (name == "tab" && (goal.arity == 1 || goal.arity == 2)) {
    run_tab(machine, goal);
    return true;
  }
  return false;
}

}  // namespace mosa
