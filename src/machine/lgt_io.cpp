// ^^ は利用者述語にしない。未実装は名前とアリティで不合格にする。
// 一時ファイルは tests/tmp/suite だけ。tests.lgt が終わったら消す。

#include "lgt_io.hpp"
#include "lgt_io_priv.hpp"

#include "lgt_priv.hpp"

#include "internal.hpp"

#include "mosa/reader.hpp"
#include "mosa/unify.hpp"
#include "mosa/writer.hpp"

#include <array>
#include <cstdint>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace mosa {
namespace lgtio {

std::string_view atom_text(const Heap& heap, Cell cell) {
  return heap.atoms().name(static_cast<std::uint32_t>(cell.raw() >> 3));
}

bool functor_is(const Heap& heap, Cell cell, std::string_view name, std::uint16_t arity) {
  cell = heap.deref(cell);
  return cell.tag() == Tag::Str && heap.functor_arity(cell) == arity &&
         heap.atoms().name(heap.functor_atom(cell)) == name;
}

bool write_bytes(const std::filesystem::path& path, std::string_view bytes) {
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  if (error) return false;
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!bytes.empty()) output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  return static_cast<bool>(output);
}

std::filesystem::path tests_root(const std::filesystem::path& file) {
  auto cursor = file.parent_path();
  while (!cursor.empty()) {
    if (cursor.filename() == "tests") return cursor;
    const auto parent = cursor.parent_path();
    if (parent == cursor) break;
    cursor = parent;
  }
  return {};
}

void remove_empty_up(const std::filesystem::path& start, const std::filesystem::path& stop) {
  std::error_code error;
  auto dir = start;
  while (!dir.empty()) {
    if (!std::filesystem::exists(dir, error) || error) return;
    if (!std::filesystem::is_empty(dir, error) || error) return;
    std::filesystem::remove(dir, error);
    if (error || dir == stop) return;
    const auto parent = dir.parent_path();
    if (parent == dir) return;
    dir = parent;
  }
}

std::string file_text(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) return {};
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

struct PrologLoad {
  std::uint64_t variable = 0;
};

void scan_goal(const Heap& heap, Cell root, std::vector<PrologLoad>& loads,
               std::vector<std::pair<std::uint64_t, std::string>>& names) {
  std::vector<Cell> todo{root};
  while (!todo.empty()) {
    const Cell cell = heap.deref(todo.back());
    todo.pop_back();
    if (functor_is(heap, cell, ",", 2)) {
      todo.push_back(heap.arg(cell, 1));
      todo.push_back(heap.arg(cell, 0));
      continue;
    }
    if (functor_is(heap, cell, "atom_concat", 3)) {
      const Cell file = heap.deref(heap.arg(cell, 1));
      if (file.tag() != Tag::Atom) continue;
      names.emplace_back(heap.deref(heap.arg(cell, 2)).raw(), std::string{atom_text(heap, file)});
      continue;
    }
    if (!functor_is(heap, cell, "$lgt_load_prolog_file", 1)) continue;
    PrologLoad load;
    load.variable = heap.deref(heap.arg(cell, 0)).raw();
    loads.push_back(std::move(load));
  }
}

void take_initialization(const Heap& heap, Cell term, std::vector<std::string>& files) {
  if (!functor_is(heap, term, ":-", 1)) return;
  const Cell inner = heap.deref(heap.arg(term, 0));
  if (!functor_is(heap, inner, "initialization", 1)) return;
  std::vector<PrologLoad> loads;
  std::vector<std::pair<std::uint64_t, std::string>> names;
  scan_goal(heap, heap.arg(inner, 0), loads, names);
  for (const PrologLoad& load : loads) {
    for (const auto& [variable, file] : names) {
      if (variable == load.variable) files.push_back(file);
    }
  }
}

std::vector<std::string> prolog_files(std::string_view source) {
  std::vector<std::string> files;
  AtomTable atoms;
  Heap heap(atoms);
  OperatorTable operators = OperatorTable::iso_core();
  // tests::run は図形 ::。この読み手だけに足す。ゴール自体は実行しない。
  if (operators.define(600, Specifier::Xfy, "::") != OpResult::Ok) return files;
  Reader reader(source, heap, operators);
  while (true) {
    const ReadOutcome outcome = reader.next();
    if (outcome.failure || !outcome.term) break;
    take_initialization(heap, outcome.term->term, files);
  }
  return files;
}

// :- if から :- endif までの深さの増減。elif と else は深さを変えない。
int conditional_step(const Heap& heap, Cell term) {
  if (!functor_is(heap, term, ":-", 1)) return 0;
  const Cell inner = heap.deref(heap.arg(heap.deref(term), 0));
  if (functor_is(heap, inner, "if", 1)) return 1;
  return inner.tag() == Tag::Atom && atom_text(heap, inner) == "endif" ? -1 : 0;
}

// 節と dynamic・multifile の指令だけを読む。ほかの指令（initialization、use_module、条件の指令）は実行しない。
bool tester_keeps(const Heap& heap, Cell term) {
  if (functor_is(heap, term, "?-", 1)) return false;
  if (!functor_is(heap, term, ":-", 1)) return true;
  const Cell inner = heap.deref(heap.arg(heap.deref(term), 0));
  return functor_is(heap, inner, "dynamic", 1) || functor_is(heap, inner, "multifile", 1);
}

// 条件の枝は評価しないので、if の中の項は読まない（節を持つ tester.lgt は format_2 と format_3 だけで、どちらも
// 条件の外に書いている）。読めない項の後は読まない。
std::string tester_program(std::string_view source) {
  std::string program;
  AtomTable atoms;
  Heap heap(atoms);
  OperatorTable operators = OperatorTable::iso_core();
  if (operators.define(600, Specifier::Xfy, "::") != OpResult::Ok) return program;
  Reader reader(source, heap, operators);
  int depth = 0;
  while (true) {
    const ReadOutcome outcome = reader.next();
    if (outcome.failure || !outcome.term) break;
    const Cell term = heap.deref(outcome.term->term);
    const int step = conditional_step(heap, term);
    depth += step;
    if (step != 0 || depth > 0 || !tester_keeps(heap, term)) continue;
    const std::string text = write_term(heap, operators, term, WriteOptions{}, outcome.term->names);
    program += text + full_stop_after(text) + "\n";
  }
  return program;
}

std::string indicator(const Heap& heap, Cell goal) {
  goal = heap.deref(goal);
  if (goal.tag() == Tag::Atom) return std::string{atom_text(heap, goal)} + "/0";
  if (goal.tag() != Tag::Str) return "^^/1";
  return std::string{heap.atoms().name(heap.functor_atom(goal))} + "/" +
         std::to_string(heap.functor_arity(goal));
}

bool is_nil(const Heap& heap, Cell cell) {
  cell = heap.deref(cell);
  return cell.tag() == Tag::Atom && atom_text(heap, cell) == "[]";
}

bool is_int_cell(Cell cell) { return is_integer_tag(cell.tag()); }

void note_write_end(Stream& stream) {
  stream.cursor = stream.bytes.size();
  if (stream.data == Stream::Data::Binary) {
    stream.char_no = stream.bytes.size();
    return;
  }
  std::size_t index = 0;
  while (index < stream.bytes.size()) {
    const std::size_t width = text_char_width(stream.bytes, index);
    const bool newline = width == 1 && stream.bytes[index] == '\n';
    index += width == 0 ? 1 : width;
    stream.char_no += 1;
    if (newline) {
      stream.line += 1;
      stream.line_pos = 1;
    } else {
      stream.line_pos += 1;
    }
  }
}

bool text_contents(const Heap& heap, Cell cell, std::string& out) {
  cell = heap.deref(cell);
  if (cell.tag() == Tag::Atom) {
    out = std::string{atom_text(heap, cell)};
    return true;
  }
  std::string joined;
  int guard = 0;
  while (!is_nil(heap, cell)) {
    if (cell.tag() != Tag::Lis || ++guard > 100000) return false;
    const Cell item = heap.deref(heap.list_head(cell));
    if (item.tag() != Tag::Atom) return false;
    joined.append(atom_text(heap, item));
    cell = heap.deref(heap.list_tail(cell));
  }
  out = std::move(joined);
  return true;
}

bool byte_contents(const Heap& heap, Cell cell, std::string& out) {
  std::string bytes;
  int guard = 0;
  cell = heap.deref(cell);
  while (!is_nil(heap, cell)) {
    if (cell.tag() != Tag::Lis || ++guard > 100000) return false;
    const Cell item = heap.deref(heap.list_head(cell));
    // Big はバイトの範囲の外である。integer_value は Big を読めないので、値を読む前に退ける（ADR 0025）。
    if (!is_int_cell(item) || item.tag() == Tag::Big) return false;
    const auto value = heap.integer_value(item);
    if (value < 0 || value > 255) return false;
    bytes.push_back(static_cast<char>(static_cast<unsigned char>(value)));
    cell = heap.deref(heap.list_tail(cell));
  }
  out = std::move(bytes);
  return true;
}

bool take_opt(const Heap& heap, Cell item, IoOpt& opt) {
  item = heap.deref(item);
  if (item.tag() != Tag::Str || heap.functor_arity(item) != 1) return false;
  const auto name = heap.atoms().name(heap.functor_atom(item));
  const Cell arg = heap.deref(heap.arg(item, 0));
  if (arg.tag() != Tag::Atom) return false;
  const auto text = atom_text(heap, arg);
  if (name == "reposition" && (text == "true" || text == "false")) {
    opt.reposition = text == "true";
    return true;
  }
  if (name == "eof_action" && text == "error") {
    opt.eof = Stream::EofAction::Error;
    return true;
  }
  if (name == "eof_action" && text == "eof_code") {
    opt.eof = Stream::EofAction::EofCode;
    return true;
  }
  if (name == "eof_action" && text == "reset") {
    opt.eof = Stream::EofAction::Reset;
    return true;
  }
  if (name == "type" && text == "text") {
    opt.data = Stream::Data::Text;
    return true;
  }
  if (name == "type" && text == "binary") {
    opt.data = Stream::Data::Binary;
    return true;
  }
  if (name == "alias") return true;
  return name == "encoding" && is_utf8_encoding(text);
}

bool read_options(const Heap& heap, Cell list, IoOpt& opt) {
  list = heap.deref(list);
  int guard = 0;
  while (!is_nil(heap, list)) {
    if (list.tag() != Tag::Lis || ++guard > 32) return false;
    if (!take_opt(heap, heap.list_head(list), opt)) return false;
    list = heap.deref(heap.list_tail(list));
  }
  return true;
}

std::filesystem::path absolute_path(const std::filesystem::path& path) {
  std::error_code error;
  const auto full = std::filesystem::absolute(path, error);
  if (error) return {};
  return full.lexically_normal();
}

bool inside_root(const std::filesystem::path& root, const std::filesystem::path& full) {
  const auto base = absolute_path(root);
  if (base.empty() || full.empty()) return false;
  const auto relative = full.lexically_relative(base);
  if (relative.empty() || relative == ".") return false;
  for (const auto& part : relative) {
    if (part == "..") return false;
  }
  return true;
}

bool inside_suite(const LgtIo& io, const std::filesystem::path& full) { return inside_root(io.suite, full); }

std::filesystem::path sibling_source(const LgtIo& io, std::string_view name) {
  if (io.tests_dir.empty() || name.empty()) return {};
  const auto raw = path_from_utf8(name);
  // 絶対パスや tests.lgt の外は、同梱ディレクトリの正規ファイルではない。
  if (raw.empty() || raw.is_absolute()) return {};
  const auto full = absolute_path(io.tests_dir / raw);
  if (!inside_root(io.tests_dir, full)) return {};
  std::error_code error;
  if (!std::filesystem::is_regular_file(full, error) || error) return {};
  return full;
}

bool copy_absent_sibling(const LgtIo& io, std::string_view name, const std::filesystem::path& dest) {
  std::error_code error;
  // 既にあるスクラッチはテストが書いたものなので、同梱の中身で戻さない。
  if (std::filesystem::exists(dest, error) || error) return !error;
  const auto source = sibling_source(io, name);
  if (source.empty()) return true;
  std::filesystem::copy_file(source, dest, std::filesystem::copy_options::none, error);
  return !error;
}

std::filesystem::path locate_file(const LgtIo& io, std::string_view name) {
  if (io.scratch.empty()) return {};
  auto path = path_from_utf8(name);
  if (!path.is_absolute()) path = io.scratch / path;
  path = absolute_path(path);
  if (!inside_suite(io, path)) return {};
  return path;
}

void close_index(Impl& machine, std::size_t index) {
  Stream& stream = machine.streams[index];
  stream.closed = true;
  stream.source.reset();
  stream.sink.reset();
  if (machine.current_in == index) machine.current_in = 0;
  if (machine.current_out == index) machine.current_out = 1;
}

void close_path(Impl& machine, std::string_view path) {
  for (std::size_t index = 0; index < machine.streams.size(); ++index) {
    Stream& stream = machine.streams[index];
    if (stream.closed || stream.path != path) continue;
    close_index(machine, index);
  }
}

void close_alias(Impl& machine, std::string_view alias) {
  for (std::size_t index = 0; index < machine.streams.size(); ++index) {
    Stream& stream = machine.streams[index];
    if (stream.closed || stream.alias != alias) continue;
    close_index(machine, index);
  }
}

void release_closed_alias(Impl& machine, std::string_view alias) {
  // 閉じた流れが同じ別名を持ったままだと、新しい流れに届かない。
  for (Stream& old : machine.streams) {
    if (old.closed && old.alias == alias) old.alias.reset();
  }
}

std::optional<std::size_t> open_alias(const Impl& machine, std::string_view alias) {
  for (std::size_t index = 0; index < machine.streams.size(); ++index) {
    const Stream& stream = machine.streams[index];
    if (!stream.closed && stream.alias == alias) return index;
  }
  return std::nullopt;
}

LgtSuper bound_ok() {
  LgtSuper result;
  result.kind = LgtSuperKind::Ok;
  return result;
}

LgtSuper bound_no() {
  LgtSuper result;
  result.kind = LgtSuperKind::No;
  return result;
}

// lgtunit の補助は普通の述語なので、出力引数は返す値と単一化する。値の入った引数なら比べることになる。
// 前は名前の付いた未束縛の変数しか受けず、値の入った引数と _ では失敗した（レビュー M-54）。
LgtSuper bind_slot(Cell slot, Cell value) {
  LgtSuper result = bound_ok();
  result.output = true;
  result.slot = slot;
  result.value = value;
  return result;
}

bool load_place(const Heap& heap, Cell goal, int arity, int& alias, int& contents, int& options, bool& current,
                IoOpt& opt, Stream::Data data) {
  alias = -1;
  contents = 0;
  options = -1;
  current = arity == 1;
  opt = IoOpt{};
  opt.data = data;
  if (arity >= 2) {
    alias = 0;
    contents = 1;
  }
  if (arity == 3) options = 2;
  if (options >= 0 && !read_options(heap, heap.arg(goal, static_cast<std::uint16_t>(options)), opt)) return false;
  return true;
}

bool open_obs(Machine& machine, const LgtIo& io, Cell goal, int arity, std::string_view file, Stream::Mode mode,
              Stream::Data data, bool input_bytes) {
  if (io.scratch.empty()) return false;
  const Heap& heap = machine.heap();
  int alias = -1;
  int contents = 0;
  int options = -1;
  bool current = false;
  IoOpt opt;
  if (!load_place(heap, goal, arity, alias, contents, options, current, opt, data)) return false;
  std::string bytes;
  const Cell body = heap.arg(goal, static_cast<std::uint16_t>(contents));
  if (input_bytes) {
    if (!byte_contents(heap, body, bytes)) return false;
  } else if (!text_contents(heap, body, bytes)) {
    return false;
  }
  // 別名を渡さない開き方は別名の無い流れを作り、ほかの流れの別名に触らない。'' も別名なので、空かどうかでは
  // 分けない（レビュー 2026-11-20 の H-21）。
  std::optional<std::string> alias_name;
  if (alias >= 0) {
    const Cell alias_cell = heap.deref(heap.arg(goal, static_cast<std::uint16_t>(alias)));
    if (alias_cell.tag() != Tag::Atom) return false;
    alias_name = std::string{atom_text(heap, alias_cell)};
  }
  const auto path = locate_file(io, file);
  if (path.empty() || !write_bytes(path, bytes)) return false;
  Impl& impl = engine_impl(machine);
  const std::string key = utf8_from_path(path);
  if (alias_name) close_alias(impl, *alias_name);
  close_path(impl, key);
  if (alias_name) release_closed_alias(impl, *alias_name);
  Stream made;
  made.kind = Stream::Kind::File;
  made.data = opt.data;
  made.mode = mode;
  made.eof_action = opt.eof;
  made.reposition = opt.reposition;
  made.path = key;
  made.alias = std::move(alias_name);
  made.bytes = std::move(bytes);
  if (mode != Stream::Mode::Read) note_write_end(made);
  impl.streams.push_back(std::move(made));
  const auto index = impl.streams.size() - 1;
  if (current && mode == Stream::Mode::Read) impl.current_in = index;
  if (current && mode != Stream::Mode::Read) impl.current_out = index;
  return true;
}

void drop_file(Impl& machine, const std::filesystem::path& path) {
  close_path(machine, utf8_from_path(path));
  std::error_code error;
  std::filesystem::remove(path, error);
}

LgtSuper clean_named(Machine& machine, const LgtIo& io, std::string_view name) {
  const auto path = locate_file(io, name);
  if (path.empty()) return bound_no();
  drop_file(engine_impl(machine), path);
  return bound_ok();
}

LgtSuper clean_dir(Machine& machine, const LgtIo& io, Cell goal) {
  const Cell name = machine.heap().deref(machine.heap().arg(goal, 0));
  if (name.tag() != Tag::Atom) return bound_no();
  const auto path = locate_file(io, atom_text(machine.heap(), name));
  if (path.empty()) return bound_no();
  close_path(engine_impl(machine), utf8_from_path(path));
  std::error_code error;
  std::filesystem::remove_all(path, error);
  return bound_ok();
}

LgtSuper file_path_obs(Machine& machine, const LgtIo& io, Cell goal) {
  Heap& heap = machine.heap();
  const Cell file = heap.deref(heap.arg(goal, 0));
  if (file.tag() != Tag::Atom) return bound_no();
  const auto name = atom_text(heap, file);
  const auto path = locate_file(io, name);
  if (path.empty()) return bound_no();
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  if (error || !copy_absent_sibling(io, name, path)) return bound_no();
  return bind_slot(heap.arg(goal, 1), heap.atom(heap.atoms().intern(utf8_from_path(path))));
}

LgtSuper create_obs(Machine& machine, const LgtIo& io, Cell goal, bool binary) {
  const Heap& heap = machine.heap();
  const Cell file = heap.deref(heap.arg(goal, 0));
  if (file.tag() != Tag::Atom) return bound_no();
  std::string bytes;
  const Cell body = heap.arg(goal, 1);
  const bool read = binary ? byte_contents(heap, body, bytes) : text_contents(heap, body, bytes);
  if (!read) return bound_no();
  const auto path = locate_file(io, atom_text(heap, file));
  if (path.empty() || !write_bytes(path, bytes)) return bound_no();
  return bound_ok();
}

Cell stream_cell(Heap& heap, std::size_t index) {
  const std::array<Cell, 1> args{heap.integer(static_cast<std::int64_t>(index))};
  return heap.structure(heap.atoms().intern("$stream"), args);
}

LgtSuper closed_obs(Machine& machine, const LgtIo& io, Cell goal, Stream::Mode mode) {
  IoOpt opt;
  if (!read_options(machine.heap(), machine.heap().arg(goal, 1), opt)) return bound_no();
  const auto path = locate_file(io, "temporary_file");
  if (path.empty() || !write_bytes(path, {})) return bound_no();
  Impl& impl = engine_impl(machine);
  close_path(impl, utf8_from_path(path));
  Stream made;
  made.kind = Stream::Kind::File;
  made.data = opt.data;
  made.mode = mode;
  made.eof_action = opt.eof;
  made.reposition = opt.reposition;
  made.path = utf8_from_path(path);
  made.closed = true;
  impl.streams.push_back(std::move(made));
  std::error_code error;
  std::filesystem::remove(path, error);
  return bind_slot(machine.heap().arg(goal, 0), stream_cell(machine.heap(), impl.streams.size() - 1));
}

LgtSuper position_obs(Machine& machine, Cell goal) {
  Heap& heap = machine.heap();
  const std::array<Cell, 3> args{heap.integer(0), heap.integer(1), heap.integer(1)};
  const Cell position = heap.structure(heap.atoms().intern("stream_position"), args);
  return bind_slot(heap.arg(goal, 0), position);
}

bool named_goal(const Heap& heap, Cell cell, std::string_view name, int& arity) {
  cell = heap.deref(cell);
  if (cell.tag() == Tag::Atom) {
    arity = 0;
    return atom_text(heap, cell) == name;
  }
  if (cell.tag() != Tag::Str || heap.atoms().name(heap.functor_atom(cell)) != name) return false;
  arity = heap.functor_arity(cell);
  return true;
}

LgtSuper open_named(Machine& machine, const LgtIo& io, Cell term, int arity, std::string_view file, Stream::Mode mode,
                    Stream::Data data, bool bytes) {
  return open_obs(machine, io, term, arity, file, mode, data, bytes) ? bound_ok() : bound_no();
}

LgtSuper observe(Machine& machine, const LgtIo& io, Cell term) {
  const Heap& heap = machine.heap();
  int arity = 0;
  if (named_goal(heap, term, "set_text_output", arity) && arity >= 1 && arity <= 3) {
    return open_named(machine, io, term, arity, "test_output.text", Stream::Mode::Write, Stream::Data::Text, false);
  }
  if (named_goal(heap, term, "set_text_input", arity) && arity >= 1 && arity <= 3) {
    return open_named(machine, io, term, arity, "test_input.text", Stream::Mode::Read, Stream::Data::Text, false);
  }
  if (named_goal(heap, term, "set_binary_output", arity) && arity >= 1 && arity <= 3) {
    return open_named(machine, io, term, arity, "test_output.binary", Stream::Mode::Write, Stream::Data::Binary, true);
  }
  if (named_goal(heap, term, "set_binary_input", arity) && arity >= 1 && arity <= 3) {
    return open_named(machine, io, term, arity, "test_input.binary", Stream::Mode::Read, Stream::Data::Binary, true);
  }
  const LgtSuper contents = observe_contents(machine, io, term);
  if (contents.kind != LgtSuperKind::Unknown) return contents;
  if (named_goal(heap, term, "file_path", arity) && arity == 2) return file_path_obs(machine, io, term);
  if (named_goal(heap, term, "create_text_file", arity) && arity == 2) return create_obs(machine, io, term, false);
  if (named_goal(heap, term, "create_binary_file", arity) && arity == 2) return create_obs(machine, io, term, true);
  if (named_goal(heap, term, "clean_text_input", arity) && arity == 0) return clean_named(machine, io, "test_input.text");
  if (named_goal(heap, term, "clean_text_output", arity) && arity == 0) return clean_named(machine, io, "test_output.text");
  if (named_goal(heap, term, "clean_binary_input", arity) && arity == 0) return clean_named(machine, io, "test_input.binary");
  if (named_goal(heap, term, "clean_binary_output", arity) && arity == 0) return clean_named(machine, io, "test_output.binary");
  if (named_goal(heap, term, "clean_file", arity) && arity == 1) {
    const Cell name = heap.deref(heap.arg(term, 0));
    if (name.tag() != Tag::Atom) return bound_no();
    return clean_named(machine, io, atom_text(heap, name));
  }
  if (named_goal(heap, term, "clean_directory", arity) && arity == 1) return clean_dir(machine, io, term);
  if (named_goal(heap, term, "closed_input_stream", arity) && arity == 2) {
    return closed_obs(machine, io, term, Stream::Mode::Read);
  }
  if (named_goal(heap, term, "closed_output_stream", arity) && arity == 2) {
    return closed_obs(machine, io, term, Stream::Mode::Write);
  }
  if (named_goal(heap, term, "stream_position", arity) && arity == 1) return position_obs(machine, term);
  return {};
}

// 本体の ^^ は読み直した字面なので、ゴールの変数は次の query へ名前で渡す。単一化が束縛した名前付きの変数を
// すべて返す。値の入った引数の中の変数も束縛されうる（text_output_contents([C|_]) の C）。この字面は使い捨てなので、
// 手元の trail で単一化して戻さない。
bool settle_output(Machine& machine, const std::vector<VarName>& names, LgtSuper& ran) {
  Heap& heap = machine.heap();
  Trail trail;
  if (!unify(heap, trail, 0, heap.size(), ran.slot, ran.value)) return false;
  for (const VarName& var : names) {
    const Cell value = heap.deref(var.cell);
    if (heap.unbound(value)) continue;
    ran.bindings.push_back(LgtBound{var.name, value});
  }
  return true;
}

}  // namespace lgtio

LgtIo lgt_io_context(std::string_view tests_path, std::string_view relative_dir) {
  LgtIo io;
  if (tests_path.empty()) return io;
  // 実行中はカレントをスクラッチへ移すので、相対のままだと隣の Prolog とスクラッチを見失う。
  const std::filesystem::path file = lgtio::absolute_path(path_from_utf8(tests_path));
  if (file.empty()) return io;
  io.tests_dir = file.parent_path();
  const auto root = lgtio::tests_root(file);
  // 同梱ツリーの外。tests.lgt からの相対ディレクトリを、リポジトリの tests の下に置く。
  io.suite = lgtio::absolute_path((root.empty() ? std::filesystem::path{"tests"} : root) / "tmp" / "suite");
  if (io.suite.empty()) return io;
  if (!relative_dir.empty()) {
    const auto rel = path_from_utf8(relative_dir);
    // .. や絶対パス・ドライブ相対パスが混入すると io.suite の外を remove_all しうるため、真の配下のみ受け入れる。
    if (!rel.is_absolute() && !rel.has_root_path() && !rel.has_root_name()) {
      const auto candidate = lgtio::absolute_path(io.suite / rel);
      if (lgtio::inside_suite(io, candidate)) io.scratch = candidate;
    }
  }
  return io;
}

void lgt_io_cleanup(const LgtIo& io) {
  std::error_code error;
  const auto scratch = io.scratch.empty() ? std::filesystem::path{} : lgtio::absolute_path(io.scratch);
  const bool safe_scratch = !io.suite.empty() && !scratch.empty() && lgtio::inside_suite(io, scratch);
  if (safe_scratch) std::filesystem::remove_all(scratch, error);
  if (io.suite.empty()) return;
  const auto start = safe_scratch ? scratch.parent_path() : io.suite;
  lgtio::remove_empty_up(start, io.suite);
}

// 節の ^^ は生きたゴールをそのまま見て、出力引数を機械の単一化で束縛する。後戻りすれば外れる。前は名前の無い字面に
// 書いて読み直したので、出力の変数を見つけられずに失敗し、呼び手の変数にも届かなかった（レビュー M-54）。
static SuiteSuper suite_super_call(Machine& machine, const LgtIo& io, Cell goal) {
  const LgtSuper ran = lgtio::observe(machine, io, machine.heap().deref(goal));
  if (ran.kind == LgtSuperKind::Unknown) return SuiteSuper::Skip;
  if (ran.kind != LgtSuperKind::Ok) return SuiteSuper::No;
  if (ran.output && !do_unify(engine_impl(machine), ran.slot, ran.value)) return SuiteSuper::No;
  return SuiteSuper::Ok;
}

void lgt_arm_super(Machine& machine, const LgtIo& io) {
  Impl& impl = engine_impl(machine);
  impl.suite_super = suite_super_call;
  impl.suite_io = &io;
  impl.suite_self = &machine;
}

void lgt_disarm_super(Machine& machine) {
  Impl& impl = engine_impl(machine);
  impl.suite_super = nullptr;
  impl.suite_io = nullptr;
  impl.suite_self = nullptr;
}

void lgt_load_tester(Machine& machine, const LgtIo& io) {
  if (io.tests_dir.empty()) return;
  const auto tester = io.tests_dir / "tester.lgt";
  std::error_code error;
  if (!std::filesystem::is_regular_file(tester, error) || error) return;
  // Logtalk としては実行しない。logtalk_load はファイル名を作らないので無視する。
  const std::string source = lgtio::file_text(tester);
  for (const std::string& name : lgtio::prolog_files(source)) {
    // 読めなくてもファイル全体は落とさない。呼ぶテストが存在エラーになる。
    if (!machine.consult(utf8_from_path(io.tests_dir / name))) continue;
  }
  // lgtunit は tester.lgt を読んでからテストを流すので、直接書いた節（format_2 の portray/1）もテストから見える。
  const std::string program = lgtio::tester_program(source);
  if (program.empty()) return;
  // 読めなくてもファイル全体は落とさない。その節を見るテストが失敗する。
  if (!machine.load_program(program).ok) return;
}

LgtSuper lgt_run_super(Machine& machine, const LgtIo& io, std::string_view goal) {
  LgtSuper result;
  const LgtParsed parsed = lgt_parse_term(machine, goal);
  if (!parsed.ok) {
    result.note = "^^/1";
    return result;
  }
  const Cell term = machine.heap().deref(parsed.term);
  LgtSuper ran = lgtio::observe(machine, io, term);
  if (ran.kind == LgtSuperKind::Unknown) {
    result.note = lgtio::indicator(machine.heap(), term);
    return result;
  }
  if (ran.kind == LgtSuperKind::Ok && ran.output && !lgtio::settle_output(machine, parsed.names, ran)) {
    return lgtio::bound_no();
  }
  return ran;
}

}  // namespace mosa
