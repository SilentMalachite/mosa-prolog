// 規格 8.11.1 current_input/1。8.11.2 current_output/1。8.11.3 set_input/1。
// 8.11.4 set_output/1。8.11.8 stream_property/2、at_end_of_stream/0,1。
// 8.11.9 set_stream_position/2。
// current_input(?stream_or_alias) / current_output(?stream_or_alias)
//   変数は '$stream'(N)。別名は照合だけに使い、項の形は変えない。
//   domain_error(stream_or_alias), domain_error(stream)（閉じた流れ）, existence_error(stream)
// set_input(+stream_or_alias) / set_output(+stream_or_alias)
//   検査が済むまで current_in と current_out は変えない。
//   set_input は read だけ。set_output は write と append。
//   instantiation_error, domain_error(stream_or_alias), existence_error(stream),
//   permission_error(input または output, stream)
// at_end_of_stream / at_end_of_stream(+stream_or_alias)
//   8.11.8.5 は end_of_stream が at か past のとき成功する。
//   /0 の閉じた現在入力は existence_error(stream, '$stream'(N))。
//   /1 は instantiation_error, domain_error(stream_or_alias), existence_error(stream), system_error
// set_stream_position(+stream_or_alias, +stream_position)
//   検査の順は具体化、流れの項、開いていること、位置の項、reposition、三つ組が流れの上にあること。
//   カーソルを動かすのは、その後。past_end は下ろす。
//   instantiation_error, domain_error(stream_or_alias), existence_error(stream),
//   domain_error(stream_position), permission_error(reposition, stream), system_error
//   位置の Big（フェーズ10、設計の 8）は大きすぎる int64 と同じ順で断る。負なら位置の項の検査で、正なら
//   reposition の後に流れの上に無い位置として domain_error(stream_position)。
// stream_property(?stream_or_alias, ?stream_property)
//   domain_error(stream_or_alias), domain_error(stream_property), existence_error(stream), system_error
// 性質の順は file_name, mode, input または output, alias, position,
// end_of_stream, eof_action, reposition, type, encoding, bom。
// input と output は項ではなくアトム。read なら input、write と append なら output。
// 一つの流れはどちらか一つ。戻せない流れに position は出さない。
// '$stream'(N) の N が Big なら existence_error(stream)（stream_number）。
// テスト: tests/pl/stream_prop.pl, tests/pl/bigint.pl, tests/cpp/stream_test.cpp

#include "../machine/internal.hpp"

#include <array>
#include <cassert>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mosa {
namespace {

enum Prop { FileName, Mode, Input, Output, Alias, Position, End, Eof, Reposition, Type, Encoding, Bom, Count };

bool raise_domain(Impl& machine, const Goal& goal, std::string_view domain, Cell culprit) {
  raise_formal(machine, formal_domain(machine, domain, culprit), goal.name, goal.arity);
  return true;
}

std::string_view atom_text(const Impl& machine, Cell cell) {
  return machine.atoms.name(static_cast<std::uint32_t>(cell.raw() >> 3));
}

bool resolve_stream(Impl& machine, const Goal& goal, Cell term, ResolvedStream& out) {
  const Cell cell = machine.heap.deref(term);
  if (cell.tag() == Tag::Atom) {
    const auto found = machine.streams.lookup_alias(atom_text(machine, cell));
    if (found.state == StreamTable::AliasState::Unknown) return raise_domain(machine, goal, "stream_or_alias", cell);
    out = ResolvedStream{found.id, found.state == StreamTable::AliasState::Closed};
    return false;
  }
  const bool shaped = cell.tag() == Tag::Str && machine.heap.functor_arity(cell) == 1 &&
                      machine.atoms.name(machine.heap.functor_atom(cell)) == "$stream";
  if (!shaped) return raise_domain(machine, goal, "stream_or_alias", cell);
  const Cell arg = machine.heap.deref(machine.heap.arg(cell, 0));
  if (!is_integer_tag(arg.tag())) return raise_domain(machine, goal, "stream_or_alias", cell);
  const auto number = stream_number(machine, arg);
  if (!number) {
    raise_formal(machine, formal_existence(machine, "stream", cell), goal.name, goal.arity);
    return true;
  }
  out = ResolvedStream{*number, !machine.streams.is_open(*number)};
  return false;
}

Cell stream_term(Impl& machine, std::size_t index) {
  return machine.heap.structure(machine.atoms.intern("$stream"),
                                std::array<Cell, 1>{machine.heap.integer(static_cast<std::int64_t>(index))});
}

Cell one_arg(Impl& machine, std::string_view name, Cell arg) {
  return machine.heap.structure(machine.atoms.intern(name), std::array<Cell, 1>{arg});
}

Cell atom_arg(Impl& machine, std::string_view name, std::string_view text) {
  return one_arg(machine, name, machine.heap.atom(machine.atoms.intern(text)));
}

std::string_view mode_name(Stream::Mode mode) {
  if (mode == Stream::Mode::Read) return "read";
  if (mode == Stream::Mode::Write) return "write";
  return "append";
}

std::string_view end_name(Impl& machine, Stream& stream, bool& io_error) {
  io_error = false;
  if (stream.past_end) return "past";
  // 標準入力の長さは、まだ読んでいない先があるのでバッファでは決まらない。
  if (stream.mode != Stream::Mode::Read || stream.kind == Stream::Kind::Standard) return "not";
  if (stream.cursor < stream.bytes.size()) return "not";
  // ファイルは遅延読みなので、続きがあるか 1 塊だけ読み足して確かめる。足すだけでは位置は変わらない。
  const PullStatus pulled = pull_stream(machine, stream);
  if (pulled == PullStatus::Error) {
    io_error = true;
    return {};
  }
  return pulled == PullStatus::More ? "not" : "at";
}

std::string_view eof_name(Stream::EofAction action) {
  if (action == Stream::EofAction::Error) return "error";
  if (action == Stream::EofAction::Reset) return "reset";
  return "eof_code";
}

bool has_prop(const Stream& stream, int prop) {
  if (prop == FileName) return stream.kind == Stream::Kind::File && !stream.path.empty();
  if (prop == Alias) return stream.alias.has_value();
  if (prop == Position) return stream.reposition;
  // 閉じた流れは collect が除く。開いていればモードで一つだけ持つ。
  if (prop == Input) return stream.mode == Stream::Mode::Read;
  if (prop == Output) return stream.mode == Stream::Mode::Write || stream.mode == Stream::Mode::Append;
  if (prop == Encoding) return stream.data == Stream::Data::Text;
  if (prop == Bom) return stream.has_bom_prop;
  return true;
}

Cell prop_cell(Impl& machine, Stream& stream, int prop, bool& io_error) {
  io_error = false;
  switch (prop) {
    case FileName: return atom_arg(machine, "file_name", stream.path);
    case Mode: return atom_arg(machine, "mode", mode_name(stream.mode));
    case Input: return machine.heap.atom(machine.atoms.intern("input"));
    case Output: return machine.heap.atom(machine.atoms.intern("output"));
    case Alias: return atom_arg(machine, "alias", *stream.alias);
    case End: {
      const auto name = end_name(machine, stream, io_error);
      return io_error ? Cell{} : atom_arg(machine, "end_of_stream", name);
    }
    case Eof: return atom_arg(machine, "eof_action", eof_name(stream.eof_action));
    case Reposition: return atom_arg(machine, "reposition", stream.reposition ? "true" : "false");
    case Type: return atom_arg(machine, "type", stream.data == Stream::Data::Text ? "text" : "binary");
    case Encoding: return atom_arg(machine, "encoding", "UTF-8");
    case Bom: return atom_arg(machine, "bom", stream.bom ? "true" : "false");
    default: break;
  }
  const std::array<Cell, 3> args{machine.heap.integer(static_cast<std::int64_t>(stream.char_no)),
                                 machine.heap.integer(static_cast<std::int64_t>(stream.line)),
                                 machine.heap.integer(static_cast<std::int64_t>(stream.line_pos))};
  const Cell position = machine.heap.structure(machine.atoms.intern("stream_position"), args);
  return one_arg(machine, "position", position);
}

int atom_prop(std::string_view text) {
  if (text == "input") return Input;
  if (text == "output") return Output;
  return -1;
}

int prop_kind(std::string_view name) {
  if (name == "file_name") return FileName;
  if (name == "mode") return Mode;
  if (name == "alias") return Alias;
  if (name == "position") return Position;
  if (name == "end_of_stream") return End;
  if (name == "eof_action") return Eof;
  if (name == "reposition") return Reposition;
  if (name == "type") return Type;
  if (name == "encoding") return Encoding;
  if (name == "bom") return Bom;
  return -1;
}

bool atom_in(const Impl& machine, Cell cell, std::string_view a, std::string_view b = {}, std::string_view c = {}) {
  if (machine.heap.unbound(cell)) return true;
  if (cell.tag() != Tag::Atom) return false;
  const auto text = atom_text(machine, cell);
  return text == a || (!b.empty() && text == b) || (!c.empty() && text == c);
}

bool position_shape(const Impl& machine, Cell cell) {
  if (machine.heap.unbound(cell)) return true;
  if (cell.tag() != Tag::Str || machine.heap.functor_arity(cell) != 3) return false;
  if (machine.atoms.name(machine.heap.functor_atom(cell)) != "stream_position") return false;
  for (std::size_t index = 0; index < 3; ++index) {
    const Cell part = machine.heap.deref(machine.heap.arg(cell, index));
    if (!machine.heap.unbound(part) && !is_integer_tag(part.tag())) return false;
  }
  return true;
}

bool value_ok(const Impl& machine, int prop, Cell arg) {
  arg = machine.heap.deref(arg);
  switch (prop) {
    case FileName:
    case Alias: return machine.heap.unbound(arg) || arg.tag() == Tag::Atom;
    case Mode: return atom_in(machine, arg, "read", "write", "append");
    case End: return atom_in(machine, arg, "not", "at", "past");
    case Eof: return atom_in(machine, arg, "error", "eof_code", "reset");
    case Reposition: return atom_in(machine, arg, "true", "false");
    case Type: return atom_in(machine, arg, "text", "binary");
    case Encoding: return atom_in(machine, arg, "UTF-8", "utf8", "utf-8");
    case Bom: return atom_in(machine, arg, "true", "false");
    case Position: return position_shape(machine, arg);
    default: return false;
  }
}

bool reject_property(Impl& machine, const Goal& goal, Cell prop, int& kind) {
  if (machine.heap.unbound(prop)) {
    kind = -1;
    return false;
  }
  // foo は項でもアトムでも domain_error。input と output だけアトムを許す。
  if (prop.tag() == Tag::Atom) {
    kind = atom_prop(atom_text(machine, prop));
    if (kind < 0) return raise_domain(machine, goal, "stream_property", prop);
    return false;
  }
  if (prop.tag() != Tag::Str || machine.heap.functor_arity(prop) != 1) {
    return raise_domain(machine, goal, "stream_property", prop);
  }
  kind = prop_kind(machine.atoms.name(machine.heap.functor_atom(prop)));
  if (kind < 0 || !value_ok(machine, kind, machine.heap.arg(prop, 0))) {
    return raise_domain(machine, goal, "stream_property", prop);
  }
  return false;
}

std::size_t pack_hit(std::size_t stream, int prop) {
  return stream * static_cast<std::size_t>(Count) + static_cast<std::size_t>(prop);
}

enum class HitResult { Matched, Mismatch, IoError };

HitResult bind_hit(Impl& machine, const Goal& goal, std::size_t packed) {
  const auto id = packed / static_cast<std::size_t>(Count);
  const auto prop = static_cast<int>(packed % static_cast<std::size_t>(Count));
  // 集めた後で閉じた流れは表から消えるので、やり直しでどの性質も返さない（8.11.8、レビュー M-29）。
  Stream* stream = machine.streams.find(id);
  if (stream == nullptr || !has_prop(*stream, prop)) return HitResult::Mismatch;
  // 遅延 I/O を伴う性質の取得を先に済ませ、成功後にのみ第 1 引数・第 2 引数を束縛する（L-3）。
  bool io_error = false;
  const Cell value = prop_cell(machine, *stream, prop, io_error);
  if (io_error) return HitResult::IoError;
  const Cell spec = machine.heap.deref(goal.arg(machine, 0));
  // 別名は照合済み。変数のときだけ '$stream'(N) を束縛する。
  if (machine.heap.unbound(spec) && !do_unify(machine, goal.arg(machine, 0), stream_term(machine, id))) {
    return HitResult::Mismatch;
  }
  return do_unify(machine, goal.arg(machine, 1), value) ? HitResult::Matched : HitResult::Mismatch;
}

void push_gen(Impl& machine, const Goal& goal, std::span<const std::size_t> hits, std::size_t next,
              std::size_t heap_mark, std::size_t trail_mark) {
  Entry entry;
  entry.pick = Pick::StreamGen;
  entry.ensure_aux(machine.heap).candidates.assign(hits.begin(), hits.end());
  entry.next = next;
  entry.redo_goal = goal.at;
  entry.heap_mark = heap_mark;
  entry.trail_mark = trail_mark;
  push_frame(machine, std::move(entry));
}

bool prove_props(Impl& machine, const Goal& goal, std::span<const std::size_t> hits, std::size_t begin) {
  for (std::size_t index = begin; index < hits.size(); ++index) {
    const auto heap_mark = machine.heap.size();
    const auto trail_mark = machine.trail.slots.size();
    const auto extras_mark = machine.extras.size();
    const bool more = index + 1 < hits.size();
    if (more) push_gen(machine, goal, hits, index + 1, heap_mark, trail_mark);
    const HitResult result = bind_hit(machine, goal, hits[index]);
    if (result == HitResult::Matched) {
      machine.ip = goal.cont;
      return true;
    }
    if (more) machine.stack.pop_back();
    restore_state(machine, heap_mark, trail_mark, extras_mark);
    if (result == HitResult::IoError) {
      raise_formal(machine, formal_system(machine), goal.name, goal.arity);
      return true;
    }
  }
  return false;
}

std::vector<std::size_t> collect_hits(const Impl& machine, bool one, std::size_t only, int kind) {
  std::vector<std::size_t> hits;
  if (one) {
    const Stream* stream = machine.streams.find(only);
    if (stream == nullptr) return hits;
    for (int prop = 0; prop < Count; ++prop) {
      if (kind >= 0 && prop != kind) continue;
      if (!has_prop(*stream, prop)) continue;
      hits.push_back(pack_hit(only, prop));
    }
    return hits;
  }
  for (const auto& [index, stream] : machine.streams) {
    for (int prop = 0; prop < Count; ++prop) {
      if (kind >= 0 && prop != kind) continue;
      if (!has_prop(stream, prop)) continue;
      hits.push_back(pack_hit(index, prop));
    }
  }
  return hits;
}

void match_current(Impl& machine, const Goal& goal, std::size_t current) {
  const Cell spec = machine.heap.deref(goal.arg(machine, 0));
  if (machine.heap.unbound(spec)) {
    if (!do_unify(machine, goal.arg(machine, 0), stream_term(machine, current))) machine.failed = true;
    else machine.ip = goal.cont;
    return;
  }
  ResolvedStream resolved;
  if (resolve_stream(machine, goal, spec, resolved)) return;
  // 8.11.1.3 が挙げる誤りは domain_error(stream, S) だけ。閉じた流れもこれにする（iso-notes 8.11.1 の決定 B）。
  if (resolved.closed) {
    raise_formal(machine, formal_domain(machine, "stream", spec), goal.name, goal.arity);
    return;
  }
  if (resolved.id != current) {
    machine.failed = true;
    return;
  }
  machine.ip = goal.cont;
}

struct Triple {
  std::size_t cursor = 0;
  std::size_t char_no = 0;
  std::size_t line = 1;
  std::size_t line_pos = 1;
  // 正の Big の部分がある。どの流れの位置よりも先なので、locate は探さずに見つからないとする。
  bool beyond = false;
};

enum class PosKind { Ok, Inst, Domain };

PosKind read_position(Impl& machine, Cell cell, Triple& triple) {
  cell = machine.heap.deref(cell);
  if (cell.tag() != Tag::Str || machine.heap.functor_arity(cell) != 3 ||
      machine.atoms.name(machine.heap.functor_atom(cell)) != "stream_position") {
    return PosKind::Domain;
  }
  std::array<std::size_t, 3> parts{};
  // 行と行の中の位置の 0 は、3 つの部分の具体化と型を見た後で断る。
  bool zero_line = false;
  for (std::size_t index = 0; index < parts.size(); ++index) {
    const Cell part = machine.heap.deref(machine.heap.arg(cell, index));
    if (machine.heap.unbound(part)) return PosKind::Inst;
    if (!is_integer_tag(part.tag())) return PosKind::Domain;
    if (integer_negative(machine, part)) return PosKind::Domain;
    if (part.tag() == Tag::Big) {
      triple.beyond = true;
      continue;
    }
    const auto value = machine.heap.integer_value(part);
    zero_line = zero_line || (index > 0 && value == 0);
    parts[index] = static_cast<std::size_t>(value);
  }
  if (zero_line) return PosKind::Domain;
  triple.char_no = parts[0];
  triple.line = parts[1];
  triple.line_pos = parts[2];
  return PosKind::Ok;
}

void advance_spot(const Stream& stream, Triple& spot) {
  if (stream.data == Stream::Data::Binary) {
    spot.cursor += 1;
    spot.char_no += 1;
    return;
  }
  const std::size_t width = text_char_width(stream.bytes, spot.cursor);
  const bool newline = width == 1 && stream.bytes[spot.cursor] == '\n';
  spot.cursor += width;
  spot.char_no += 1;
  if (newline) {
    spot.line += 1;
    spot.line_pos = 1;
  } else {
    spot.line_pos += 1;
  }
}

bool locate(Impl& machine, Stream& stream, const Triple& want, std::size_t& cursor, bool& io_error) {
  io_error = false;
  if (want.beyond) return false;
  // 2 進の流れは行を数えないので、行と行の位置は 1 のまま。ほかの行の位置は、読まずに領域の外にする（レビュー M-33）。
  if (stream.data == Stream::Data::Binary && (want.line != 1 || want.line_pos != 1)) return false;
  // 文字の数は前の行の字（改行を含めて 1 行に 1 字以上）と今の行の字の和なので、C >= (L - 1) + (P - 1) で、1 行目なら
  // C = P - 1。着けないと分かる位置は読み足さずに断る（レビュー R-L11）。前は 1 行目の (3000000,1,1) で 300 万字目
  // まで読み足した。行と行の位置は 1 以上で、どれも int64 に収まるので足しても溢れない。2 進の流れは行を数えない。
  const bool text = stream.data != Stream::Data::Binary;
  if (text && (want.line == 1 ? want.char_no + 1 != want.line_pos : want.char_no + 2 < want.line + want.line_pos)) {
    return false;
  }
  // 回収済み先頭より前へ戻す要求は、同一実体から先頭を予算内で読み戻してから走査する（BUG-11 レビュー H1）。
  if (stream.disk_base > 0 && want.char_no < stream.base_char_no) {
    if (!restore_flushed_prefix(machine, stream)) {
      io_error = true;
      return false;
    }
  }
  Triple spot;
  spot.cursor = stream.bom_bytes;
  spot.char_no = stream.base_char_no;
  spot.line = stream.base_line;
  spot.line_pos = stream.base_line_pos;
  while (true) {
    if (spot.char_no == want.char_no && spot.line == want.line && spot.line_pos == want.line_pos) {
      cursor = spot.cursor;
      return true;
    }
    // 行と行の中の位置は増えるだけなので、越えたら先にも同じ位置は無い（レビュー R-L11）。
    if (spot.line > want.line || (spot.line == want.line && spot.line_pos > want.line_pos)) return false;
    // 文字の数は 1 字ごとに 1 つ増えるので、着いても行か行の位置が合わなければ、先にも同じ位置は無い。前は終わりまで
    // 読み足してから断り、大きなファイルではヒープの上限で止まった（レビュー M-33、8.11.9.3）。
    if (spot.char_no >= want.char_no) return false;
    // まだ読んでいない先の位置は、届くまで読み足して探す。終わりまで足しても無ければ領域の外。
    if (spot.cursor >= stream.bytes.size()) {
      const PullStatus pulled = pull_stream(machine, stream);
      if (pulled == PullStatus::Error) {
        io_error = true;
        return false;
      }
      if (pulled == PullStatus::Eof) return false;
    }
    // 塊の境目で字が切れていたら、幅を決める前に足してから数え直す（Claude のレビューの L5）。
    if (stream.data != Stream::Data::Binary && text_needs_more(stream.bytes, spot.cursor)) {
      const PullStatus pulled = pull_stream(machine, stream);
      if (pulled == PullStatus::Error) {
        io_error = true;
        return false;
      }
      if (pulled == PullStatus::More) continue;
    }
    advance_spot(stream, spot);
  }
}

}  // namespace

void run_current_input(Impl& machine, const Goal& goal) { match_current(machine, goal, machine.current_in); }

void run_current_output(Impl& machine, const Goal& goal) { match_current(machine, goal, machine.current_out); }

void run_set_input(Impl& machine, const Goal& goal) {
  const Cell spec = machine.heap.deref(goal.arg(machine, 0));
  if (machine.heap.unbound(spec)) {
    raise_formal(machine, formal_instantiation(machine), goal.name, goal.arity);
    return;
  }
  ResolvedStream resolved;
  if (resolve_stream(machine, goal, spec, resolved)) return;
  if (resolved.closed) {
    raise_formal(machine, formal_existence(machine, "stream", spec), goal.name, goal.arity);
    return;
  }
  if (machine.streams.at(resolved.id).mode != Stream::Mode::Read) {
    raise_formal(machine, formal_permission(machine, "input", "stream", spec), goal.name, goal.arity);
    return;
  }
  machine.current_in = resolved.id;
  machine.ip = goal.cont;
}

void run_set_output(Impl& machine, const Goal& goal) {
  const Cell spec = machine.heap.deref(goal.arg(machine, 0));
  if (machine.heap.unbound(spec)) {
    raise_formal(machine, formal_instantiation(machine), goal.name, goal.arity);
    return;
  }
  ResolvedStream resolved;
  if (resolve_stream(machine, goal, spec, resolved)) return;
  if (resolved.closed) {
    raise_formal(machine, formal_existence(machine, "stream", spec), goal.name, goal.arity);
    return;
  }
  if (machine.streams.at(resolved.id).mode == Stream::Mode::Read) {
    raise_formal(machine, formal_permission(machine, "output", "stream", spec), goal.name, goal.arity);
    return;
  }
  machine.current_out = resolved.id;
  machine.ip = goal.cont;
}

void run_set_position(Impl& machine, const Goal& goal) {
  const Cell spec = machine.heap.deref(goal.arg(machine, 0));
  const Cell position = machine.heap.deref(goal.arg(machine, 1));
  if (machine.heap.unbound(spec) || machine.heap.unbound(position)) {
    raise_formal(machine, formal_instantiation(machine), goal.name, goal.arity);
    return;
  }
  ResolvedStream resolved;
  if (resolve_stream(machine, goal, spec, resolved)) return;
  if (resolved.closed) {
    raise_formal(machine, formal_existence(machine, "stream", spec), goal.name, goal.arity);
    return;
  }
  Triple triple;
  const PosKind kind = read_position(machine, position, triple);
  if (kind == PosKind::Inst) {
    raise_formal(machine, formal_instantiation(machine), goal.name, goal.arity);
    return;
  }
  if (kind == PosKind::Domain) {
    raise_formal(machine, formal_domain(machine, "stream_position", position), goal.name, goal.arity);
    return;
  }
  Stream& stream = machine.streams.at(resolved.id);
  if (!stream.reposition) {
    raise_formal(machine, formal_permission(machine, "reposition", "stream", spec), goal.name, goal.arity);
    return;
  }
  std::size_t cursor = 0;
  bool io_error = false;
  if (!locate(machine, stream, triple, cursor, io_error)) {
    if (io_error) {
      raise_formal(machine, formal_system(machine), goal.name, goal.arity);
      return;
    }
    raise_formal(machine, formal_domain(machine, "stream_position", position), goal.name, goal.arity);
    return;
  }
  stream.cursor = cursor;
  stream.char_no = triple.char_no;
  stream.line = triple.line;
  stream.line_pos = triple.line_pos;
  stream.past_end = false;
  machine.ip = goal.cont;
}

void run_at_end(Impl& machine, const Goal& goal) {
  ResolvedStream resolved{machine.current_in, !machine.streams.is_open(machine.current_in)};
  Cell spec{};
  if (goal.arity == 1) {
    spec = machine.heap.deref(goal.arg(machine, 0));
    if (machine.heap.unbound(spec)) {
      raise_formal(machine, formal_instantiation(machine), goal.name, goal.arity);
      return;
    }
    if (resolve_stream(machine, goal, spec, resolved)) return;
  }
  if (resolved.closed) {
    // 8.11.8.5 は current_input の項を stream_property に渡す。
    if (goal.arity == 0) spec = stream_term(machine, resolved.id);
    raise_formal(machine, formal_existence(machine, "stream", spec), goal.name, goal.arity);
    return;
  }
  bool io_error = false;
  const auto end = end_name(machine, machine.streams.at(resolved.id), io_error);
  if (io_error) {
    raise_formal(machine, formal_system(machine), goal.name, goal.arity);
    return;
  }
  if (end != "at" && end != "past") {
    machine.failed = true;
    return;
  }
  machine.ip = goal.cont;
}

void run_stream_property(Impl& machine, const Goal& goal) {
  const Cell spec = machine.heap.deref(goal.arg(machine, 0));
  const Cell prop = machine.heap.deref(goal.arg(machine, 1));
  bool one = false;
  std::size_t only = 0;
  if (!machine.heap.unbound(spec)) {
    ResolvedStream resolved;
    if (resolve_stream(machine, goal, spec, resolved)) return;
    if (resolved.closed) {
      raise_formal(machine, formal_existence(machine, "stream", spec), goal.name, goal.arity);
      return;
    }
    only = resolved.id;
    one = true;
  }
  int kind = -1;
  if (reject_property(machine, goal, prop, kind)) return;
  const auto hits = collect_hits(machine, one, only, kind);
  if (!prove_props(machine, goal, hits, 0)) machine.failed = true;
}

bool redo_stream_prop(Impl& machine) {
  if (machine.stack.empty() || machine.stack.back().pick != Pick::StreamGen) return false;
  Entry& top = machine.stack.back();
  assert(top.aux != nullptr);
  apply_catches(machine, top);
  const Goal goal = read_goal(machine, top.redo_goal);
  const IdList candidates = std::move(top.aux->candidates);
  const auto next = top.next;
  machine.stack.pop_back();
  return prove_props(machine, goal, candidates, next);
}

}  // namespace mosa
