// 規格 8.11.1 open/3,4。open_string/2 は ADR 0005。close/1,2 と flush_output/0,1 は stream_close.cpp。
// open(+source_sink, +io_mode, -stream)
// open(+source_sink, +io_mode, -stream, +stream_options)
//   instantiation_error, uninstantiation_error, type_error(atom), type_error(list),
//   domain_error(source_sink), domain_error(io_mode), domain_error(stream_option),
//   existence_error(source_sink), permission_error(open, source_sink)
// open_string(+source, -stream)
//   source はアトムかコードのリスト。文字のリストは受けない。
//   instantiation_error, type_error(atom), type_error(list), type_error(integer),
//   uninstantiation_error, representation_error(character_code)（コードの Big も。フェーズ10、設計の 8）
// 読みのファイルは開くときに全体を読まず、読み取り口から必要な分だけ足す（全体レビュー推奨2、持ち主の選択 B）。
// 追記は位置と保存の仕組みが元の中身を要するので、通常ファイルだけをヒープ上限のバイト予算の中で読む。
// '$stream'(N) の N が Big なら、流れの数を越える int64 と同じく existence_error(stream)（stream_number）。
// テスト: tests/pl/streams.pl, tests/pl/japanese.pl, tests/pl/bigint.pl, tests/cpp/stream_test.cpp,
//   tests/cpp/stream_read_test.cpp

#include "stream_internal.hpp"
#include "mosa/console.hpp"
#include "mosa/path_text.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace mosa {
namespace streams {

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

std::string_view atom_text(const Impl& machine, Cell cell) {
  return machine.atoms.name(static_cast<std::uint32_t>(cell.raw() >> 3));
}

bool item_unbound(const Impl& machine, const WalkedList& walked) {
  for (const Cell item : walked.items) {
    if (machine.heap.unbound(item)) return true;
  }
  return false;
}

}  // namespace streams

namespace {

using streams::atom_text;
using streams::item_unbound;
using streams::raise_domain;
using streams::raise_inst;
using streams::raise_type;

struct OpenChoice {
  Stream::Mode mode = Stream::Mode::Read;
  Stream::Data data = Stream::Data::Text;
  bool reposition = true;
  Stream::EofAction eof = Stream::EofAction::EofCode;
  std::optional<bool> bom;
  std::string alias;
  bool has_alias = false;
};

struct OptionScan {
  bool raised = false;
  WalkedList walked;
};

enum class FileLoad { Ok, Missing, Denied, TooBig };

struct FileLoadResult {
  FileLoad status = FileLoad::Missing;
  std::string bytes;
};

// 今のヒープ（バイト換算）と開いた流れの中身の合計。数えるときはあふれないよう飽和させる。
std::size_t stream_bytes_used(const Impl& machine) {
  std::size_t used = heap_byte_budget(machine.heap.size());
  for (const Stream& stream : machine.streams) {
    if (stream.closed) continue;
    const std::size_t room = std::numeric_limits<std::size_t>::max() - used;
    used += std::min(room, stream.bytes.size());
  }
  return used;
}

// ヒープ上限のバイト予算の残り。pull_stream と追記の全体読みが、呼ぶたびにこれで数える
// （全体レビュー推奨2。開いた時点で流れに固定すると、開いた直後の空の流れが互いに引かれず、
// 合わせて予算の何倍も保持できた。Claude のレビューの M1）。
std::size_t stream_byte_budget(const Impl& machine) {
  const std::size_t total = heap_byte_budget(machine.heap.limit());
  const std::size_t used = stream_bytes_used(machine);
  return used >= total ? 0 : total - used;
}

// 追記が元の中身を読むときだけの全体読み。通常ファイルでないもの（装置や名前付きパイプ）は終わりが無い
// ことがあるので、ディレクトリと同じく permission_error 側へ倒す。予算を超える大きさは TooBig。
FileLoadResult load_bytes(const std::filesystem::path& path, std::size_t byte_limit) {
  FileLoadResult result;
  // macOS と Linux の ifstream はディレクトリも開け、読むと空になる。ディレクトリは開けないソースとして
  // permission_error にする（8.11.5.3 f、レビュー L5）。書き込みの create_empty は前からそうなる。
  std::error_code kind;
  if (std::filesystem::is_directory(path, kind) && !kind) {
    result.status = FileLoad::Denied;
    return result;
  }
  std::error_code there_code;
  const bool there = std::filesystem::exists(path, there_code) && !there_code;
  if (there) {
    std::error_code regular_code;
    if (!std::filesystem::is_regular_file(path, regular_code) || regular_code) {
      result.status = FileLoad::Denied;
      return result;
    }
    std::error_code size_code;
    const auto size = std::filesystem::file_size(path, size_code);
    if (!size_code && size > byte_limit) {
      result.status = FileLoad::TooBig;
      return result;
    }
  }
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    result.status = there ? FileLoad::Denied : FileLoad::Missing;
    return result;
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  result.bytes = buffer.str();
  if (result.bytes.size() > byte_limit) {
    result.status = FileLoad::TooBig;
    result.bytes.clear();
    return result;
  }
  result.status = FileLoad::Ok;
  return result;
}

bool create_empty(const std::filesystem::path& path) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  return static_cast<bool>(output);
}

Stream standard_stream(Stream::Mode mode, std::string alias) {
  Stream stream;
  stream.kind = Stream::Kind::Standard;
  stream.mode = mode;
  stream.reposition = false;
  // iso-notes 8.11 の決定 B。標準入力は終わりの後も読み直せる。
  if (mode == Stream::Mode::Read) stream.eof_action = Stream::EofAction::Reset;
  stream.alias = std::move(alias);
  return stream;
}

bool output_bound(Impl& machine, const Goal& goal, Cell stream) {
  if (machine.heap.unbound(stream)) return false;
  // Cor.2 の 8.11.5.3 f。モードが - の引数は、具体値なら型誤りにしない。
  raise_formal(machine, formal_uninstantiation(machine, stream), goal.name, goal.arity);
  return true;
}

bool args_unbound(Impl& machine, const Goal& goal, Cell source, Cell mode, Cell options) {
  if (machine.heap.unbound(source) || machine.heap.unbound(mode)) return raise_inst(machine, goal);
  if (goal.arity == 4 && machine.heap.unbound(options)) return raise_inst(machine, goal);
  return false;
}

OptionScan scan_options(Impl& machine, const Goal& goal, Cell options) {
  OptionScan scan;
  if (goal.arity == 3) {
    scan.walked.shape = ListShape::Proper;
    return scan;
  }
  scan.walked = walk_list(machine, options);
  const bool open = scan.walked.shape == ListShape::Variable || scan.walked.shape == ListShape::Partial ||
                    item_unbound(machine, scan.walked);
  if (open) {
    raise_inst(machine, goal);
    scan.raised = true;
  }
  return scan;
}

bool reject_mode_type(Impl& machine, const Goal& goal, Cell mode) {
  if (mode.tag() == Tag::Atom) return false;
  return raise_type(machine, goal, "atom", mode);
}

bool reject_list_type(Impl& machine, const Goal& goal, Cell options, const WalkedList& walked) {
  if (goal.arity == 3 || walked.shape == ListShape::Proper) return false;
  return raise_type(machine, goal, "list", options);
}

bool known_mode(const Impl& machine, Cell mode, Stream::Mode& out) {
  const auto text = atom_text(machine, mode);
  if (text == "read") out = Stream::Mode::Read;
  else if (text == "write") out = Stream::Mode::Write;
  else if (text == "append") out = Stream::Mode::Append;
  else return false;
  return true;
}

bool set_atom_option(OpenChoice& choice, std::string_view name, std::string_view text) {
  if (name == "type" && text == "text") choice.data = Stream::Data::Text;
  else if (name == "type" && text == "binary") choice.data = Stream::Data::Binary;
  else if (name == "reposition" && text == "true") choice.reposition = true;
  else if (name == "reposition" && text == "false") choice.reposition = false;
  else if (name == "eof_action" && text == "error") choice.eof = Stream::EofAction::Error;
  else if (name == "eof_action" && text == "eof_code") choice.eof = Stream::EofAction::EofCode;
  else if (name == "eof_action" && text == "reset") choice.eof = Stream::EofAction::Reset;
  else if (name == "encoding" && is_utf8_encoding(text)) return true;
  else if (name == "bom" && text == "true") choice.bom = true;
  else if (name == "bom" && text == "false") choice.bom = false;
  else return false;
  return true;
}

bool take_option(Impl& machine, const Goal& goal, Cell option, OpenChoice& choice) {
  option = machine.heap.deref(option);
  if (option.tag() != Tag::Str || machine.heap.functor_arity(option) != 1) {
    return raise_domain(machine, goal, "stream_option", option);
  }
  const auto name = machine.atoms.name(machine.heap.functor_atom(option));
  const bool known = name == "type" || name == "reposition" || name == "alias" || name == "eof_action" ||
                     name == "encoding" || name == "bom";
  if (!known) return raise_domain(machine, goal, "stream_option", option);
  const Cell arg = machine.heap.deref(machine.heap.arg(option, 0));
  if (machine.heap.unbound(arg)) return raise_inst(machine, goal);
  // 8.11.5.3 i と Cor.3 の 5.5.12。具体化した不正な選択肢は、引数の型ではなく項全体が領域外。
  // encoding のみ既存の type_error(atom, _) 互換を残す。
  if (arg.tag() != Tag::Atom && name != "encoding") return raise_domain(machine, goal, "stream_option", option);
  if (arg.tag() != Tag::Atom) return raise_type(machine, goal, "atom", arg);
  if (name == "alias") {
    if (choice.has_alias) return raise_domain(machine, goal, "stream_option", option);
    choice.has_alias = true;
    choice.alias = std::string{atom_text(machine, arg)};
    return false;
  }
  if (!set_atom_option(choice, name, atom_text(machine, arg))) {
    return raise_domain(machine, goal, "stream_option", option);
  }
  return false;
}

bool fill_choice(Impl& machine, const Goal& goal, const WalkedList& walked, OpenChoice& choice) {
  if (goal.arity == 3) return false;
  for (const Cell item : walked.items) {
    if (take_option(machine, goal, item, choice)) return true;
  }
  return false;
}

Cell make_stream_term(Impl& machine, std::size_t index) {
  const std::array<Cell, 1> args{machine.heap.integer(static_cast<std::int64_t>(index))};
  return machine.heap.structure(machine.atoms.intern("$stream"), args);
}

void commit_open(Impl& machine, const Goal& goal, Cell slot, Cell term, const OpenChoice& choice, Stream stream) {
  // 閉じた流れが同じ別名を持ったままだと、新しい流れに届かない。消すのは開けると決まってから。
  // 失敗した open が消すと、その別名の誤りが existence_error から domain_error に変わる。
  if (choice.has_alias) {
    for (Stream& old : machine.streams) {
      if (old.closed && old.alias == choice.alias) old.alias.reset();
    }
  }
  machine.streams.push_back(std::move(stream));
  if (!do_unify(machine, slot, term)) machine.failed = true;
  else machine.ip = goal.cont;
}

bool alias_open(const Impl& machine, std::string_view alias) {
  for (const Stream& stream : machine.streams) {
    if (!stream.closed && stream.alias == alias) return true;
  }
  return false;
}

bool take_alias(Impl& machine, const Goal& goal, const OpenChoice& choice) {
  if (!choice.has_alias || !alias_open(machine, choice.alias)) return false;
  const std::array<Cell, 1> args{machine.heap.atom(machine.atoms.intern(choice.alias))};
  const Cell culprit = machine.heap.structure(machine.atoms.intern("alias"), args);
  raise_formal(machine, formal_permission(machine, "open", "source_sink", culprit), goal.name, goal.arity);
  return true;
}

bool refuse_file(Impl& machine, const Goal& goal, Cell source) {
  raise_formal(machine, formal_permission(machine, "open", "source_sink", source), goal.name, goal.arity);
  return true;
}

// 読みは読み取り口を開くだけで、中身は読む述語が pull_stream で必要な分だけ足す。開けない理由の出し方は
// 全体を読んでいたときと同じ（ディレクトリは permission_error、無ければ existence_error）。
bool fill_read(Impl& machine, const Goal& goal, Cell source, const std::filesystem::path& path, Stream& made) {
  std::error_code kind;
  if (std::filesystem::is_directory(path, kind) && !kind) return refuse_file(machine, goal, source);
  auto input = std::make_unique<std::ifstream>(path, std::ios::binary);
  if (!*input) {
    std::error_code code;
    const bool there = std::filesystem::exists(path, code) && !code;
    if (there) return refuse_file(machine, goal, source);
    raise_formal(machine, formal_existence(machine, "source_sink", source), goal.name, goal.arity);
    return true;
  }
  made.source = std::move(input);
  made.file_id = regular_file_identity(path);
  return false;
}

bool same_open_reader(const Stream& stream, const FileIdentity& target) {
  if (stream.closed || stream.kind != Stream::Kind::File || stream.mode != Stream::Mode::Read || !stream.source) {
    return false;
  }
  return stream.file_id.has_value() && *stream.file_id == target;
}

struct ReaderSnapshot {
  std::size_t index = 0;
  std::size_t bytes_size = 0;
  std::size_t pulled = 0;
};

// write の open が途中で失敗したとき、先読みした未読バッファとファイル位置を元へ戻す RAII ガード。
// すべての検査と create_empty が成功した後にだけ commit() で読み取り口を閉じる。
struct ReaderDrainGuard {
  Impl& machine;
  std::vector<ReaderSnapshot> saved;
  bool committed = false;

  ~ReaderDrainGuard() {
    if (committed) return;
    for (const ReaderSnapshot& snap : saved) {
      Stream& stream = machine.streams[snap.index];
      stream.bytes.resize(snap.bytes_size);
      if (stream.bytes.empty()) std::string{}.swap(stream.bytes);
      stream.pulled = snap.pulled;
      if (stream.source) {
        stream.source->clear();
        stream.source->seekg(static_cast<std::streamoff>(snap.pulled));
        if (!stream.source->good()) stream.source->clear();
      }
    }
  }

  void commit() {
    committed = true;
    for (const ReaderSnapshot& snap : saved) {
      machine.streams[snap.index].source.reset();
    }
  }
};

// write で既存ファイルを切り詰める前に、同じ通常ファイルを遅延読込中の開いた read ストリームがあれば
// 残りのバイトをメモリへ先読みする。失敗時は ReaderDrainGuard が全読み手を元の状態へ戻す。
bool prepare_open_readers(Impl& machine, const Goal& goal, Cell source, const std::filesystem::path& path,
                          std::size_t heap_mark, ReaderDrainGuard& guard) {
  std::error_code code;
  if (std::filesystem::is_directory(path, code) && !code) {
    machine.heap.truncate(heap_mark);
    return refuse_file(machine, goal, source);
  }
  // 切り詰め対象の通常ファイル以外（存在しないパス・FIFO・デバイス等）は先読みしない。
  const std::optional<FileIdentity> target = regular_file_identity(path);
  if (!target) return false;
  for (std::size_t index = 0; index < machine.streams.size(); ++index) {
    const Stream& stream = machine.streams[index];
    if (!same_open_reader(stream, *target)) continue;
    guard.saved.push_back(ReaderSnapshot{index, stream.bytes.size(), stream.pulled});
  }
  if (guard.saved.empty()) return false;
  // 書き込み権限が無いファイルでは create_empty が失敗して切り詰めないため、読み手も触らず拒否する。
  {
    std::ofstream probe(path, std::ios::binary | std::ios::app);
    if (!probe) {
      machine.heap.truncate(heap_mark);
      return refuse_file(machine, goal, source);
    }
  }
  for (const ReaderSnapshot& snap : guard.saved) {
    Stream& stream = machine.streams[snap.index];
    while (pull_stream(machine, stream)) {}
  }
  return false;
}

bool fill_write(Impl& machine, const Goal& goal, Cell source, const std::filesystem::path& path, Stream& made,
                std::size_t heap_mark) {
  if (made.mode == Stream::Mode::Write) {
    if (!create_empty(path)) {
      machine.heap.truncate(heap_mark);
      return refuse_file(machine, goal, source);
    }
    return false;
  }
  const FileLoadResult loaded = load_bytes(path, stream_byte_budget(machine));
  if (loaded.status == FileLoad::TooBig) throw ResourceLimit("heap_limit");
  if (loaded.status == FileLoad::Denied) {
    machine.heap.truncate(heap_mark);
    return refuse_file(machine, goal, source);
  }
  // 読んだ中身はファイルと同じなので、保存はその続きから書く。
  if (loaded.status == FileLoad::Ok) {
    made.bytes = loaded.bytes;
    made.on_disk = made.bytes.size();
  } else if (!create_empty(path)) {
    machine.heap.truncate(heap_mark);
    return refuse_file(machine, goal, source);
  }
  seek_stream_end(made);
  return false;
}

// テキスト読みの BOM 判定は先頭 3 バイトだけを読む。pull_stream（最大 64 KiB）を使うと、開いただけの
// テキスト流れが予算を消費し、パイプ等でも 64 KiB まで待ってしまう。
void pull_bom_bytes(const Impl& machine, Stream& made) {
  if (!made.source) return;
  while (made.bytes.size() < 3) {
    const std::size_t total = heap_byte_budget(machine.heap.limit());
    const std::size_t used = stream_bytes_used(machine);
    const std::size_t room = std::numeric_limits<std::size_t>::max() - used;
    const std::size_t spent = used + std::min(room, made.bytes.size());
    if (spent > total) throw ResourceLimit("heap_limit");
    const std::size_t remaining = total - spent;
    const std::size_t need = 3 - made.bytes.size();
    const std::size_t take = remaining >= need ? need : remaining + 1;
    std::array<char, 3> chunk{};
    made.source->read(chunk.data(), static_cast<std::streamsize>(take));
    const auto got = static_cast<std::size_t>(made.source->gcount());
    if (got == 0) return;
    made.pulled += got;
    made.bytes.append(chunk.data(), got);
    if (got > remaining) throw ResourceLimit("heap_limit");
    if (got < take) return;
  }
}

// ファイルのテキストストリームを開いた直後に BOM を処理する。Binary と Append は読み書きせず、
// Text + Read は既定 true で先頭 3 バイトをスキップし、Text + Write は既定 false で true 指定時のみ BOM を積む。
void prepare_bom(Impl& machine, const OpenChoice& choice, Stream& made) {
  if (choice.data != Stream::Data::Text) return;
  made.has_bom_prop = true;
  if (choice.mode == Stream::Mode::Read) {
    if (!choice.bom.value_or(true)) return;
    pull_bom_bytes(machine, made);
    if (!made.bytes.starts_with("\xEF\xBB\xBF")) return;
    made.bom = true;
    made.bom_bytes = 3;
    made.cursor = 3;
    return;
  }
  if (choice.mode != Stream::Mode::Write || !choice.bom.value_or(false)) return;
  if (stream_byte_budget(machine) < 3) throw ResourceLimit("heap_limit");
  made.bom = true;
  made.bom_bytes = 3;
  made.bytes = "\xEF\xBB\xBF";
  made.cursor = 3;
  made.unsaved = true;
}

void finish_open(Impl& machine, const Goal& goal, Cell source, Cell slot, const OpenChoice& choice) {
  Stream made;
  made.kind = Stream::Kind::File;
  made.data = choice.data;
  made.mode = choice.mode;
  made.eof_action = choice.eof;
  made.reposition = choice.reposition;
  made.path = std::string{atom_text(machine, source)};
  if (choice.has_alias) made.alias = choice.alias;
  const auto path = path_from_utf8(made.path);
  if (choice.mode == Stream::Mode::Read) {
    if (fill_read(machine, goal, source, path, made) || take_alias(machine, goal, choice)) return;
    prepare_bom(machine, choice, made);
    const Cell term = make_stream_term(machine, machine.streams.size());
    commit_open(machine, goal, slot, term, choice, std::move(made));
    return;
  }
  if (take_alias(machine, goal, choice)) return;
  // 既存ファイルを切り詰める（または新規作成する）前に '$stream'(N) の 2 語を先行確保する。
  // 上限到達時は create_empty より前に ResourceLimit で止まり、既存ファイルを 0 バイトに破壊しない。
  const std::size_t heap_mark = machine.heap.size();
  const Cell term = make_stream_term(machine, machine.streams.size());
  ReaderDrainGuard guard{machine, {}, false};
  if (choice.mode == Stream::Mode::Write && prepare_open_readers(machine, goal, source, path, heap_mark, guard)) {
    return;
  }
  // Write + bom(true) は既存ファイルを切り詰める前に 3 バイトの予算を確かめる。
  if (choice.data == Stream::Data::Text && choice.mode == Stream::Mode::Write &&
      choice.bom.value_or(false) && stream_byte_budget(machine) < 3) {
    throw ResourceLimit("heap_limit");
  }
  if (fill_write(machine, goal, source, path, made, heap_mark)) return;
  guard.commit();
  prepare_bom(machine, choice, made);
  commit_open(machine, goal, slot, term, choice, std::move(made));
}

void run_open(Impl& machine, const Goal& goal) {
  const Cell source = machine.heap.deref(goal.arg(machine, 0));
  const Cell mode = machine.heap.deref(goal.arg(machine, 1));
  const Cell stream = machine.heap.deref(goal.arg(machine, 2));
  const Cell options = goal.arity == 4 ? machine.heap.deref(goal.arg(machine, 3)) : Cell{};
  if (args_unbound(machine, goal, source, mode, options)) return;
  const OptionScan scan = scan_options(machine, goal, options);
  if (scan.raised || reject_mode_type(machine, goal, mode)) return;
  if (reject_list_type(machine, goal, options, scan.walked) || output_bound(machine, goal, stream)) return;
  // OS のパスに渡すと NUL 以降が失われ、別のファイルを開いたり切り詰めたりする。
  if (source.tag() != Tag::Atom || atom_text(machine, source).find('\0') != std::string_view::npos) {
    raise_domain(machine, goal, "source_sink", source);
    return;
  }
  OpenChoice choice;
  if (!known_mode(machine, mode, choice.mode)) {
    raise_domain(machine, goal, "io_mode", mode);
    return;
  }
  if (fill_choice(machine, goal, scan.walked, choice)) return;
  finish_open(machine, goal, source, goal.arg(machine, 2), choice);
}

bool codes_of(Impl& machine, const Goal& goal, const WalkedList& walked, std::string& bytes) {
  for (const Cell item : walked.items) {
    if (machine.heap.unbound(item)) return raise_inst(machine, goal);
    if (!is_integer_tag(item.tag())) return raise_type(machine, goal, "integer", item);
    if (!code_point_cell(machine, item)) {
      raise_formal(machine, formal_representation(machine, "character_code"), goal.name, goal.arity);
      return true;
    }
    append_utf8_code(bytes, static_cast<char32_t>(machine.heap.integer_value(item)));
  }
  return false;
}

void run_open_string(Impl& machine, const Goal& goal) {
  const Cell source = machine.heap.deref(goal.arg(machine, 0));
  const Cell stream = machine.heap.deref(goal.arg(machine, 1));
  if (machine.heap.unbound(source)) {
    raise_inst(machine, goal);
    return;
  }
  if (output_bound(machine, goal, stream)) return;
  std::string bytes;
  if (source.tag() == Tag::Atom && atom_text(machine, source) != "[]") {
    bytes = std::string{atom_text(machine, source)};
  } else {
    const WalkedList walked = walk_list(machine, source);
    if (walked.shape == ListShape::Partial || item_unbound(machine, walked)) {
      raise_inst(machine, goal);
      return;
    }
    if (walked.shape != ListShape::Proper) {
      const bool list = source.tag() == Tag::Lis || (source.tag() == Tag::Atom && atom_text(machine, source) == "[]");
      raise_type(machine, goal, list ? "list" : "atom", source);
      return;
    }
    if (codes_of(machine, goal, walked, bytes)) return;
  }
  Stream made;
  made.kind = Stream::Kind::Memory;
  made.data = Stream::Data::Text;
  made.mode = Stream::Mode::Read;
  made.reposition = true;
  made.bytes = std::move(bytes);
  const Cell term = make_stream_term(machine, machine.streams.size());
  commit_open(machine, goal, goal.arg(machine, 1), term, OpenChoice{}, std::move(made));
}

}  // namespace

// 追記の初期位置と、set_stream_position 後の追記書き込み時の末尾復帰。再計算のため行・文字番号を頭から数え直す。
void seek_stream_end(Stream& stream) {
  stream.cursor = stream.bytes.size();
  stream.past_end = false;
  stream.line = 1;
  stream.line_pos = 1;
  if (stream.data == Stream::Data::Binary) {
    stream.char_no = stream.bytes.size();
    return;
  }
  stream.char_no = 0;
  std::size_t index = stream.bom_bytes;
  while (index < stream.bytes.size()) {
    const std::size_t width = text_char_width(stream.bytes, index);
    const bool newline = width == 1 && stream.bytes[index] == '\n';
    index += width;
    stream.char_no += 1;
    if (newline) {
      stream.line += 1;
      stream.line_pos = 1;
    } else {
      stream.line_pos += 1;
    }
  }
}

bool pull_stream(const Impl& machine, Stream& stream) {
  if (stream.mode != Stream::Mode::Read) return false;
  // 予算は呼ぶたびに全体から数える（M1）。すでに超えているなら、読まずに止める。ちょうど上限のときは
  // 1 バイトだけ試して終わりかどうかを見る。読んだ分は足してから超えたら投げるので、止まった後で
  // 読み直しても中身は抜けない（Claude のレビューの L2）。
  const std::size_t total = heap_byte_budget(machine.heap.limit());
  const std::size_t used = stream_bytes_used(machine);
  if (used > total) throw ResourceLimit("heap_limit");
  const std::size_t remaining = total - used;
  if (stream.kind == Stream::Kind::Standard) {
    const bool returned = standard_input_has_returned();
    const int byte = standard_input_get();
    if (byte == std::char_traits<char>::eof()) return false;
    stream.bytes.push_back(static_cast<char>(static_cast<unsigned char>(byte)));
    if (returned) stream.returned_end = stream.bytes.size();
    if (remaining == 0) throw ResourceLimit("heap_limit");
    return true;
  }
  if (stream.kind != Stream::Kind::File || !stream.source) return false;
  // 塊は持っている分に合わせて倍に伸ばす。大きな項を読み直す read_term が、塊のたびに頭から読んでも
  // 全体の仕事が長さの 2 倍ほどで済むため。短く読めたときは終わりと決めず、印を下ろして次で確かめる。
  // 外で足された分もその次に見える。読み取り口は終わりでも残し、後で足された分も読めるようにする（L3）。
  const std::size_t want = std::min<std::size_t>(std::max<std::size_t>(65536, stream.bytes.size()), 8 * 1024 * 1024);
  const std::size_t take = remaining >= want ? want : remaining + 1;
  std::string chunk(take, '\0');
  if (!stream.source->good()) {
    // 短く読めて終わりの印が立った後は、読んだ分だけの位置へ置き直さないと、外で足された分を読み直さない
    // 実装がある。置く位置は bytes ではなく pulled（splice で bytes の長さが変わるため）。
    // 置けない相手（パイプ）は印だけ下ろしてそのまま読む。
    stream.source->clear();
    stream.source->seekg(static_cast<std::streamoff>(stream.pulled));
    if (!stream.source->good()) stream.source->clear();
  }
  stream.source->read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
  const auto got = static_cast<std::size_t>(stream.source->gcount());
  if (got == 0) return false;
  stream.pulled += got;
  stream.bytes.append(chunk.data(), got);
  if (got > remaining) throw ResourceLimit("heap_limit");
  return true;
}

std::optional<std::size_t> stream_number(const Impl& machine, Cell number) {
  // Big は int64 の外にあり、流れの数（int64 に収まる）より大きいか負なので、どちらの側でも無い流れである。
  if (number.tag() == Tag::Big) return std::nullopt;
  const auto value = machine.heap.integer_value(number);
  if (value < 0 || static_cast<std::uint64_t>(value) >= machine.streams.size()) return std::nullopt;
  return static_cast<std::size_t>(value);
}

void init_streams(Impl& machine) {
  machine.streams.push_back(standard_stream(Stream::Mode::Read, "user_input"));
  // 標準の出力は他のプロセスと共有して末尾へ足していくので append（iso-notes 8.11 の決定 B）。
  machine.streams.push_back(standard_stream(Stream::Mode::Append, "user_output"));
  machine.streams.push_back(standard_stream(Stream::Mode::Append, "user_error"));
  machine.current_in = 0;
  machine.current_out = 1;
}

bool run_streams(Impl& machine, const Goal& goal) {
  const auto name = machine.atoms.name(goal.name);
  if (name == "open" && (goal.arity == 3 || goal.arity == 4)) {
    run_open(machine, goal);
    return true;
  }
  if (name == "open_string" && goal.arity == 2) {
    run_open_string(machine, goal);
    return true;
  }
  if (name == "close" && (goal.arity == 1 || goal.arity == 2)) {
    streams::run_close(machine, goal);
    return true;
  }
  if (name == "flush_output" && goal.arity <= 1) {
    streams::run_flush(machine, goal);
    return true;
  }
  if (name == "current_input" && goal.arity == 1) {
    run_current_input(machine, goal);
    return true;
  }
  if (name == "current_output" && goal.arity == 1) {
    run_current_output(machine, goal);
    return true;
  }
  if (name == "set_input" && goal.arity == 1) {
    run_set_input(machine, goal);
    return true;
  }
  if (name == "set_output" && goal.arity == 1) {
    run_set_output(machine, goal);
    return true;
  }
  if (name == "at_end_of_stream" && goal.arity <= 1) {
    run_at_end(machine, goal);
    return true;
  }
  if (name == "set_stream_position" && goal.arity == 2) {
    run_set_position(machine, goal);
    return true;
  }
  if (name == "stream_property" && goal.arity == 2) {
    run_stream_property(machine, goal);
    return true;
  }
  return false;
}

}  // namespace mosa
