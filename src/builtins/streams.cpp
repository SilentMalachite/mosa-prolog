// 規格 8.11.1 open/3,4。open_string/2 は ADR 0005。close/1,2 と flush_output/0,1 は stream_close.cpp。
// open(+source_sink, +io_mode, -stream)
// open(+source_sink, +io_mode, -stream, +stream_options)
//   instantiation_error, uninstantiation_error, type_error(atom), type_error(list),
//   domain_error(source_sink), domain_error(io_mode), domain_error(stream_option),
//   existence_error(source_sink), permission_error(open, source_sink), system_error
// open_string(+source, -stream)
//   source はアトムかコードのリスト。文字のリストは受けない。
//   instantiation_error, type_error(atom), type_error(list), type_error(integer),
//   uninstantiation_error, representation_error(character_code)（コードの Big も。フェーズ10、設計の 8）
// 読みのファイルは開くときに全体を読まず、読み取り口から必要な分だけ足す（全体レビュー推奨2、持ち主の選択 B）。
// 追記は位置と保存の仕組みが元の中身を要するので、通常ファイルだけをヒープ上限のバイト予算の中で読む。
// '$stream'(N) の N が Big なら、流れの数を越える int64 と同じく existence_error(stream)（stream_number）。
// テスト: tests/pl/streams.pl, tests/pl/japanese.pl, tests/pl/bigint.pl, tests/cpp/stream_test.cpp,
//   tests/cpp/stream_read_test.cpp, tests/cpp/file_flush_test.cpp, tests/cpp/stream_open_safety_test.cpp

#include "stream_internal.hpp"
#include "mosa/console.hpp"
#include "mosa/path_text.hpp"

#include <array>
#include <filesystem>
#include <limits>
#include <optional>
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
  std::optional<bool> reposition;
  Stream::EofAction eof = Stream::EofAction::EofCode;
  std::optional<bool> bom;
  std::string alias;
  bool has_alias = false;
};

struct OptionScan {
  bool raised = false;
  WalkedList walked;
};

// push_back 前の事前確保で毎回 size + 1 へ縮退すると O(N^2) になるため、容量不足時だけ幾何級数的に拡張する（P2-03）。
template <typename T>
void ensure_one_more(std::vector<T>& vec) {
  if (vec.size() < vec.capacity()) return;
  const std::size_t cap = vec.capacity();
  const std::size_t max_size = vec.max_size();
  const std::size_t grown = cap == 0 ? std::size_t{8} : (cap > max_size / 2 ? max_size : cap * 2);
  vec.reserve(std::max(grown, vec.size() + 1));
}

// append モードの既存通常ファイルを同一ハンドルからヒープ予算内で読み切る（P1-08〜P1-13）。
bool read_all_handle(Impl& machine, const WriteTargetHandle& handle, std::string& bytes) {
  std::size_t budget = stream_byte_budget(machine);
  std::size_t offset = 0;
  while (true) {
    if (bytes.size() > budget) {
      if (reclaim_flushed_streams(machine) > 0) budget = stream_byte_budget(machine);
      if (bytes.size() > budget) throw ResourceLimit("heap_limit");
    }
    const std::size_t want = std::min<std::size_t>(std::max<std::size_t>(65536, bytes.size()), 8 * 1024 * 1024);
    if (budget - bytes.size() < want && reclaim_flushed_streams(machine) > 0) budget = stream_byte_budget(machine);
    const std::size_t remaining = budget - bytes.size();
    const std::size_t take = remaining >= want ? want : remaining + 1;
    std::string chunk(take, '\0');
    const ReadResult got = handle.read_at(offset, chunk);
    if (got.status == ReadStatus::Error) return false;
    if (got.status == ReadStatus::Eof || got.bytes == 0) return true;
    if (got.bytes > remaining) throw ResourceLimit("heap_limit");
    offset += got.bytes;
    bytes.append(chunk.data(), got.bytes);
  }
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

// slot は output_bound で未束縛の変数と確認済み。do_unify の一時ベクタ（Attempt::undo/keep）を使わずに
// 事前確保済みの trail.slots へ直接積むことで、切り詰め後のメモリ確保を完全にゼロにする（P1-05）。
void bind_stream_slot(Impl& machine, Cell slot, Cell term) noexcept {
  const Cell var = machine.heap.deref(slot);
  auto* word = const_cast<std::uint64_t*>(machine.heap.word(var));
  const std::uint64_t* boundary =
      machine.stack.empty() ? machine.heap.data() : machine.heap.data() + machine.stack.back().heap_mark;
  if (word < boundary) machine.trail.slots.push_back(word);
  machine.heap.bind(var, term);
}

void commit_open(Impl& machine, const Goal& goal, Cell slot, Cell term, StreamTable::ReservedSlot table_slot,
                 Stream stream) noexcept {
  // 閉鎖済み別名の解除は reserve() 済みのノードを挿入する commit() 内で行う（失敗した open は消さない）。
  machine.streams.commit(std::move(table_slot), std::move(stream));
  bind_stream_slot(machine, slot, term);
  machine.ip = goal.cont;
}

bool alias_open(const Impl& machine, std::string_view alias) {
  return machine.streams.find_open_alias(alias).has_value();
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

// 読みは OS ハンドルを開くだけで、中身は読む述語が pull_stream で必要な分だけ足す。
// 開いたハンドル自身の fstat / GetFileInformationByHandle でディレクトリ・実体 ID・識別失敗を判定する（P1-03・P1-09）。
bool fill_read(Impl& machine, const Goal& goal, Cell source, const std::filesystem::path& path,
               bool allow_non_regular, Stream& made) {
  ReadFileHandle::Opened opened = ReadFileHandle::open(path, allow_non_regular);
  if (opened.status == OpenReadStatus::Denied) return refuse_file(machine, goal, source);
  if (opened.status == OpenReadStatus::Missing) {
    raise_formal(machine, formal_existence(machine, "source_sink", source), goal.name, goal.arity);
    return true;
  }
  if (opened.status == OpenReadStatus::Error || !opened.handle) {
    raise_formal(machine, formal_system(machine), goal.name, goal.arity);
    return true;
  }
  made.file_id = opened.handle->identity();
  made.source = std::move(opened.handle);
  return false;
}

bool same_open_reader(const Stream& stream, const FileIdentity& target) {
  if (stream.kind != Stream::Kind::File || stream.mode != Stream::Mode::Read || !stream.source) return false;
  const auto& id = stream.source->identity();
  return id.has_value() && *id == target;
}

struct StagedReader {
  std::size_t index = 0;
  // 既存 bytes を先頭に持つ完成済みバッファ。切り詰め後に noexcept の swap だけで反映する（P1-05）。
  std::string full;
  std::size_t new_pulled = 0;
};

// 既存ストリームの bytes へ直接書き込まず一時バッファへ完成形を先読みする。失敗で例外が飛んでも
// 既存ストリームの bytes・capacity・読み取り口が一切変質せず、I/O 障害は false で切り詰めを中止する（P1-06・P2-02）。
bool stage_reader(Impl& machine, const Stream& stream, const FileIdentity& target, std::size_t& staged_bytes,
                  StagedReader& out) {
  out.full = stream.bytes;
  out.new_pulled = stream.pulled;
  while (true) {
    const std::size_t total = heap_byte_budget(machine.heap.limit());
    std::size_t base = stream_bytes_used(machine);
    std::size_t room = std::numeric_limits<std::size_t>::max() - base;
    std::size_t used = base + std::min(room, staged_bytes);
    const std::size_t want = std::min<std::size_t>(std::max<std::size_t>(65536, out.full.size()), 8 * 1024 * 1024);
    if (used > total || total - used < want) {
      if (reclaim_flushed_streams(machine, nullptr, &target) > 0) {
        base = stream_bytes_used(machine);
        room = std::numeric_limits<std::size_t>::max() - base;
        used = base + std::min(room, staged_bytes);
      }
      if (used > total) throw ResourceLimit("heap_limit");
    }
    const std::size_t remaining = total - used;
    const std::size_t take = remaining >= want ? want : remaining + 1;
    std::string chunk(take, '\0');
    const ReadResult got = stream.source->read_at(out.new_pulled, chunk);
    if (got.status == ReadStatus::Error) return false;
    if (got.status == ReadStatus::Eof || got.bytes == 0) return true;
    if (got.bytes > remaining) throw ResourceLimit("heap_limit");
    out.new_pulled += got.bytes;
    out.full.append(chunk.data(), got.bytes);
    staged_bytes += got.bytes;
  }
}

bool stage_open_readers(Impl& machine, const FileIdentity& target, std::vector<StagedReader>& staged,
                        std::size_t& staged_bytes) {
  for (const auto& [index, stream] : machine.streams) {
    if (!same_open_reader(stream, target)) continue;
    StagedReader item;
    item.index = index;
    if (!stage_reader(machine, stream, target, staged_bytes, item)) return false;
    staged.push_back(std::move(item));
  }
  return true;
}

void commit_staged_readers(Impl& machine, std::vector<StagedReader>& staged) noexcept {
  for (StagedReader& item : staged) {
    if (Stream* stream = machine.streams.find(item.index)) {
      stream->bytes.swap(item.full);
      stream->pulled = item.new_pulled;
      stream->source.reset();
    }
  }
}

// 0B 切り詰め直後に、同じ実体を開いている write（on_disk > 0 または disk_base > 0）と append の既保存基準位置を 0 へ精算する（P1-14）。
// unsaved は触らないため、未保存の書き込みや m5_idle 等の既存契約を崩さない。
void mark_truncated_writers(Impl& machine, const FileIdentity& target) noexcept {
  for (auto& [id, stream] : machine.streams) {
    (void)id;
    if (stream.kind != Stream::Kind::File || stream.mode == Stream::Mode::Read) continue;
    if (!stream.file_id || *stream.file_id != target) continue;
    if (stream.mode == Stream::Mode::Write && stream.on_disk == 0 && stream.disk_base == 0) continue;
    stream.disk_base = 0;
    stream.on_disk = 0;
    stream.overwrite = true;
    stream.append_disjoint = false;
    stream.reclaimed_disjoint = false;
  }
}

bool prepare_bom(Impl& machine, const OpenChoice& choice, Stream& made);

// open の途中で例外や失敗が起きたとき、新規作成した空ファイルだけを確実に削除する（P2-06）。
struct CreatedFileGuard {
  WriteTargetHandle* target = nullptr;
  const std::filesystem::path* path = nullptr;
  ~CreatedFileGuard() {
    if (target != nullptr) target->discard_created(*path);
  }
  void disarm() noexcept { target = nullptr; }
};

// write モードの BOM 確保と設定をファイルオープン・先読み後に 1 回だけ行う（BUG-11 レビュー M2）。
// 3 バイトの UTF-8 BOM は SSO 範囲に収まるため、切り詰め後のコミットでメモリ確保しない（P1-05）。
void apply_write_bom(Impl& machine, const OpenChoice& choice, const FileIdentity* target_id,
                     std::size_t staged_bytes, Stream& made) {
  if (choice.data != Stream::Data::Text) return;
  made.has_bom_prop = true;
  if (!choice.bom.value_or(false)) return;
  const std::size_t need = staged_bytes > std::numeric_limits<std::size_t>::max() - 3
                               ? std::numeric_limits<std::size_t>::max()
                               : staged_bytes + 3;
  ensure_stream_budget(machine, need, nullptr, target_id);
  made.bom = true;
  made.bom_bytes = 3;
  made.bytes = "\xEF\xBB\xBF";
  made.cursor = 3;
  made.unsaved = true;
}

bool reject_read_alias_conflict(Impl& machine, const Goal& goal, Cell source, const std::filesystem::path& path,
                               const OpenChoice& choice) {
  if (!choice.has_alias || !alias_open(machine, choice.alias)) return false;
  const OpenReadStatus exists = ReadFileHandle::probe_read_exists(path);
  if (exists == OpenReadStatus::Missing) {
    raise_formal(machine, formal_existence(machine, "source_sink", source), goal.name, goal.arity);
    return true;
  }
  if (exists == OpenReadStatus::Denied) return refuse_file(machine, goal, source);
  return take_alias(machine, goal, choice);
}

// 切り詰めずに開いた同一ハンドルで実体確認・一時先読み・回収済み同僚復元・0B 切り詰めを完結させる（P1-03〜P1-12・P2-06）。
// BOM とベクタ枠を切り詰め前に確保し、切り詰め後はメモリ確保を一切行わずに登録を完了する。
bool open_write_target(Impl& machine, const Goal& goal, Cell source, const std::filesystem::path& path,
                       const OpenChoice& choice, Stream& made, std::size_t heap_mark) {
  static_assert(std::is_nothrow_move_constructible_v<Stream>);
  static_assert(std::is_nothrow_move_assignable_v<Stream>);
  const bool allow_non_regular = !choice.reposition.value_or(false);
  WriteTargetHandle::Opened opened = WriteTargetHandle::open(path, allow_non_regular);
  if (opened.status == OpenWriteStatus::Error) {
    machine.heap.truncate(heap_mark);
    raise_formal(machine, formal_system(machine), goal.name, goal.arity);
    return true;
  }
  if (opened.status != OpenWriteStatus::Ok || !opened.handle) {
    machine.heap.truncate(heap_mark);
    return refuse_file(machine, goal, source);
  }
  WriteTargetHandle& target = *opened.handle;
  CreatedFileGuard created_guard{&target, &path};
  std::vector<StagedReader> staged_readers;
  std::vector<StagedWriter> staged_writers;
  std::size_t staged_bytes = 0;
  const FileIdentity* target_id = target.identity() ? &(*target.identity()) : nullptr;
  // 非通常ファイルは位置を持たないため、明示的な reposition(true) は ISO 8.11.5.3 k で拒否する。
  if (target_id == nullptr && choice.reposition.value_or(false)) {
    machine.heap.truncate(heap_mark);
    return refuse_file(machine, goal, source);
  }
  made.reposition = target_id != nullptr ? choice.reposition.value_or(true) : false;
  if (target_id != nullptr &&
      (!stage_open_readers(machine, *target_id, staged_readers, staged_bytes) ||
       !stage_reclaimed_writers(machine, machine.streams.next_id(), *target_id, false, staged_writers, staged_bytes))) {
    machine.heap.truncate(heap_mark);
    raise_formal(machine, formal_system(machine), goal.name, goal.arity);
    return true;
  }
  apply_write_bom(machine, choice, target_id, staged_bytes, made);
  if (!target.truncate_to_zero()) {
    machine.heap.truncate(heap_mark);
    return refuse_file(machine, goal, source);
  }
  created_guard.disarm();
  made.file_id = target.identity();
  if (target_id != nullptr) {
    commit_staged_writers(machine, staged_writers);
    mark_truncated_writers(machine, *target_id);
  }
  // 非通常ファイル（FIFO・/dev/null 等）も開いたハンドルを保持し、未保存差分だけを順次書き出す（H-2）。
  made.sink.emplace(std::move(target));
  commit_staged_readers(machine, staged_readers);
  return false;
}

bool fill_append(Impl& machine, const Goal& goal, Cell source, const std::filesystem::path& path, Stream& made,
                 std::size_t heap_mark) {
  WriteTargetHandle::Opened opened = WriteTargetHandle::open_append(path);
  if (opened.status == OpenWriteStatus::Error) {
    machine.heap.truncate(heap_mark);
    raise_formal(machine, formal_system(machine), goal.name, goal.arity);
    return true;
  }
  if (opened.status != OpenWriteStatus::Ok || !opened.handle || !opened.handle->identity()) {
    machine.heap.truncate(heap_mark);
    return refuse_file(machine, goal, source);
  }
  WriteTargetHandle& target = *opened.handle;
  CreatedFileGuard created_guard{&target, &path};
  if (!read_all_handle(machine, target, made.bytes)) {
    machine.heap.truncate(heap_mark);
    raise_formal(machine, formal_system(machine), goal.name, goal.arity);
    return true;
  }
  created_guard.disarm();
  target.finish_append_open();
  made.file_id = target.identity();
  made.sink.emplace(std::move(target));
  made.on_disk = made.bytes.size();
  seek_stream_end(made);
  return false;
}

// テキスト読みの BOM 判定は先頭 3 バイトだけを読む。pull_stream（最大 64 KiB）を使うと、開いただけの
// テキスト流れが予算を消費し、パイプ等でも 64 KiB まで待ってしまう。I/O 障害は false を返す（P2-04）。
bool pull_bom_bytes(Impl& machine, Stream& made) {
  if (!made.source) return true;
  while (made.bytes.size() < 3) {
    const std::size_t total = heap_byte_budget(machine.heap.limit());
    std::size_t used = stream_bytes_used(machine);
    std::size_t room = std::numeric_limits<std::size_t>::max() - used;
    std::size_t spent = used + std::min(room, made.bytes.size());
    const std::size_t need = 3 - made.bytes.size();
    if (spent > total || total - spent < need) {
      if (reclaim_flushed_streams(machine) > 0) {
        used = stream_bytes_used(machine);
        room = std::numeric_limits<std::size_t>::max() - used;
        spent = used + std::min(room, made.bytes.size());
      }
      if (spent > total) throw ResourceLimit("heap_limit");
    }
    const std::size_t remaining = total - spent;
    const std::size_t take = remaining >= need ? need : remaining + 1;
    std::array<char, 3> chunk{};
    const ReadResult got = made.source->read_at(made.pulled, std::span<char>{chunk.data(), take});
    if (got.status == ReadStatus::Error) return false;
    if (got.status == ReadStatus::Eof || got.bytes == 0) return true;
    made.pulled += got.bytes;
    made.bytes.append(chunk.data(), got.bytes);
    if (got.bytes > remaining) throw ResourceLimit("heap_limit");
    if (got.bytes < take) return true;
  }
  return true;
}

// ファイルのテキストストリーム（Read / Append）の BOM を処理する。Write は apply_write_bom が担当する。
bool prepare_bom(Impl& machine, const OpenChoice& choice, Stream& made) {
  if (choice.data != Stream::Data::Text) return true;
  made.has_bom_prop = true;
  if (choice.mode != Stream::Mode::Read || !choice.bom.value_or(true)) return true;
  if (!pull_bom_bytes(machine, made)) return false;
  if (!made.bytes.starts_with("\xEF\xBB\xBF")) return true;
  made.bom = true;
  made.bom_bytes = 3;
  made.cursor = 3;
  return true;
}

void finish_open(Impl& machine, const Goal& goal, Cell source, Cell slot, const OpenChoice& choice) {
  Stream made;
  made.kind = Stream::Kind::File;
  made.data = choice.data;
  made.mode = choice.mode;
  made.eof_action = choice.eof;
  made.reposition = choice.reposition.value_or(true);
  made.path = std::string{atom_text(machine, source)};
  if (choice.has_alias) made.alias = choice.alias;
  const auto path = path_from_utf8(made.path);
  if (choice.mode == Stream::Mode::Read) {
    if (reject_read_alias_conflict(machine, goal, source, path, choice)) return;
    const bool allow_non_regular = !choice.reposition.value_or(false);
    if (fill_read(machine, goal, source, path, allow_non_regular, made) || take_alias(machine, goal, choice)) return;
    if (!made.file_id) {
      if (choice.reposition.value_or(false)) {
        refuse_file(machine, goal, source);
        return;
      }
      made.reposition = false;
    }
    if (!prepare_bom(machine, choice, made)) {
      raise_formal(machine, formal_system(machine), goal.name, goal.arity);
      return;
    }
    const Cell term = make_stream_term(machine, machine.streams.next_id());
    StreamTable::ReservedSlot table_slot = machine.streams.reserve();
    ensure_one_more(machine.trail.slots);
    commit_open(machine, goal, slot, term, std::move(table_slot), std::move(made));
    return;
  }
  if (take_alias(machine, goal, choice)) return;
  // 既存ファイルを切り詰める（または新規作成する）前に '$stream'(N) の 2 語とマップノードを先行確保する。
  // 上限到達時は切り詰めより前に ResourceLimit で止まり、既存ファイルを 0 バイトに破壊しない。
  const std::size_t heap_mark = machine.heap.size();
  const Cell term = make_stream_term(machine, machine.streams.next_id());
  StreamTable::ReservedSlot table_slot = machine.streams.reserve();
  ensure_one_more(machine.trail.slots);
  if (choice.mode == Stream::Mode::Write) {
    if (open_write_target(machine, goal, source, path, choice, made, heap_mark)) return;
  } else {
    if (fill_append(machine, goal, source, path, made, heap_mark)) return;
    (void)prepare_bom(machine, choice, made);
  }
  commit_open(machine, goal, slot, term, std::move(table_slot), std::move(made));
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
  if (machine.sandbox_no_open) {
    raise_formal(machine, formal_permission(machine, "open", "source_sink", source), goal.name, goal.arity);
    return;
  }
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
    const std::string_view text = atom_text(machine, source);
    ensure_stream_budget(machine, text.size());
    bytes = std::string{text};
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
    ensure_stream_budget(machine, bytes.size());
  }
  Stream made;
  made.kind = Stream::Kind::Memory;
  made.data = Stream::Data::Text;
  made.mode = Stream::Mode::Read;
  made.reposition = true;
  made.bytes = std::move(bytes);
  const Cell term = make_stream_term(machine, machine.streams.next_id());
  StreamTable::ReservedSlot table_slot = machine.streams.reserve();
  ensure_one_more(machine.trail.slots);
  commit_open(machine, goal, goal.arg(machine, 1), term, std::move(table_slot), std::move(made));
}

}  // namespace

// 追記の初期位置と、set_stream_position 後の追記書き込み時の末尾復帰。解放済み先頭位置（base_*）から数え直す。
void seek_stream_end(Stream& stream) {
  stream.cursor = stream.bytes.size();
  stream.past_end = false;
  stream.line = stream.base_line;
  stream.line_pos = stream.base_line_pos;
  if (stream.data == Stream::Data::Binary) {
    stream.char_no = stream.base_char_no + stream.bytes.size();
    return;
  }
  stream.char_no = stream.base_char_no;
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

std::optional<std::size_t> stream_number(const Impl& machine, Cell number) {
  // Big は int64 の外にあり、流れの数（int64 に収まる）より大きいか負なので、どちらの側でも無い流れである。
  if (number.tag() == Tag::Big) return std::nullopt;
  const auto value = machine.heap.integer_value(number);
  if (value < 0 || static_cast<std::uint64_t>(value) >= machine.streams.next_id()) return std::nullopt;
  return static_cast<std::size_t>(value);
}

void init_streams(Impl& machine) {
  (void)machine.streams.insert(standard_stream(Stream::Mode::Read, "user_input"));
  // 標準の出力は他のプロセスと共有して末尾へ足していくので append（iso-notes 8.11 の決定 B）。
  (void)machine.streams.insert(standard_stream(Stream::Mode::Append, "user_output"));
  (void)machine.streams.insert(standard_stream(Stream::Mode::Append, "user_error"));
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
