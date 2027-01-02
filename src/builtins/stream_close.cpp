// 規格 8.11.6 close/1,2。8.11.7 flush_output/0,1。
// close(+stream_or_alias) / close(+stream_or_alias, +close_options)
//   instantiation_error, type_error(list), domain_error(close_option), domain_error(stream_or_alias),
//   existence_error(stream), system_error
//   選択肢は force(true/false)。無いときは force(false)。
//   書き戻しに失敗し force が false なら system_error。ストリームは開いたまま。
//   user_input・user_output・user_error は吐き出すだけで閉じない（iso-notes 8.11.6.1 の A）。
// flush_output / flush_output(+stream_or_alias)
//   instantiation_error, domain_error(stream_or_alias), existence_error(stream), system_error
//   入力ストリームは permission_error(output, stream, S)。
// ファイルへの書き込みは close と flush のほかに、halt と Machine の終わりでも書き出す（レビュー M5）。
// テスト: tests/pl/close.pl, tests/cpp/stream_test.cpp, tests/cpp/file_flush_test.cpp,
//   tests/cpp/output_stop_test.cpp

#include "stream_internal.hpp"
#include "mosa/path_text.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace mosa {
namespace streams {
namespace {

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
  if (!number) {
    raise_formal(machine, formal_existence(machine, "stream", cell), goal.name, goal.arity);
    return true;
  }
  out = ResolvedStream{*number, !machine.streams.is_open(*number)};
  return false;
}

Cell named_stream(Impl& machine, const Goal& goal, std::size_t index) {
  if (goal.arity >= 1) return goal.arg(machine, 0);
  if (const Stream* stream = machine.streams.find(index); stream && stream->alias) {
    return machine.heap.atom(machine.atoms.intern(*stream->alias));
  }
  return machine.heap.structure(machine.atoms.intern("$stream"),
                                std::array<Cell, 1>{machine.heap.integer(static_cast<std::int64_t>(index))});
}

bool write_bytes(const std::filesystem::path& path, std::string_view bytes, std::ios::openmode mode) {
  std::ofstream output(path, std::ios::binary | mode);
  if (!output) return false;
  if (!bytes.empty()) output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  output.close();
  return static_cast<bool>(output);
}

// ファイルが on_disk より短ければ、外で切られたか消されたので全体を書く。disk_base > 0 なら解放済み先頭を残して差分を書く。
bool write_rest(const std::filesystem::path& path, std::string_view bytes, std::size_t disk_base, std::size_t on_disk) {
  if (on_disk > bytes.size()) return false;
  if (disk_base > std::numeric_limits<std::size_t>::max() - on_disk) return false;
  if (disk_base > std::numeric_limits<std::size_t>::max() - bytes.size()) return false;
  const std::size_t file_offset = disk_base + on_disk;
  const std::size_t total_size = disk_base + bytes.size();
  std::error_code code;
  const auto size = std::filesystem::file_size(path, code);
  if (code || size < file_offset) return disk_base == 0 && write_bytes(path, bytes, std::ios::trunc);
  std::fstream output(path, std::ios::binary | std::ios::in | std::ios::out);
  if (!output) return false;
  output.seekp(static_cast<std::streamoff>(file_offset));
  const std::string_view rest = bytes.substr(on_disk);
  if (!rest.empty()) output.write(rest.data(), static_cast<std::streamsize>(rest.size()));
  output.close();
  if (!output) return false;
  if (size > total_size) std::filesystem::resize_file(path, total_size, code);
  return !code;
}

bool save_file(Stream& stream, bool& recreated) {
  recreated = false;
  // 非通常ファイル（FIFO・/dev/null 等）は未保存差分だけを順次書き出し、先頭全量重複と早期 EOF を防ぐ（H-2）。
  if (stream.sink && !stream.sink->identity()) {
    if (stream.on_disk > stream.bytes.size()) return false;
    std::size_t written = 0;
    const bool ok = stream.sink->write_stream(std::string_view{stream.bytes}.substr(stream.on_disk), written);
    stream.on_disk += written;
    return ok;
  }
  const auto path = path_from_utf8(stream.path);
  if (stream.mode == Stream::Mode::Append && !stream.overwrite) {
    if (stream.sink) {
      bool contiguous = true;
      if (!stream.sink->append_bytes(path, stream.bytes, stream.disk_base, stream.on_disk, recreated, contiguous)) {
        return false;
      }
      if (recreated) {
        stream.file_id = stream.sink->identity();
        stream.append_disjoint = false;
        stream.reclaimed_disjoint = false;
      } else if (!contiguous) {
        stream.append_disjoint = true;
      }
      return true;
    }
    // 非通常ファイル等のフォールバック。
    if (stream.on_disk > stream.bytes.size()) return false;
    std::error_code code;
    const bool missing = !std::filesystem::exists(path, code) && !code;
    if (missing && stream.disk_base > 0) return false;
    const auto rest = std::string_view{stream.bytes}.substr(missing ? 0 : stream.on_disk);
    return write_bytes(path, rest, std::ios::app);
  }
  if (stream.sink) {
    if (stream.disk_base == 0 && stream.on_disk == 0) return stream.sink->write_all(path, stream.bytes);
    return stream.sink->write_rest(path, stream.bytes, stream.disk_base, stream.on_disk);
  }
  if (stream.disk_base == 0 && stream.on_disk == 0) return write_bytes(path, stream.bytes, std::ios::trunc);
  return write_rest(path, stream.bytes, stream.disk_base, stream.on_disk);
}

// 削除後に append ストリームがファイルを再作成したとき、同じ旧実体を開いていた他の append ストリームも
// 新実体へ同期して same_file / h22_append_open の整合を保つ（P2-05）。
void sync_recreated_append(Impl& machine, std::size_t index, const FileIdentity& old_id, const FileIdentity& new_id,
                           const std::filesystem::path& path) {
  for (auto& [other, stream] : machine.streams) {
    if (other == index) continue;
    if (stream.kind != Stream::Kind::File || stream.mode != Stream::Mode::Append) continue;
    if (stream.disk_base > 0) continue;
    if (!stream.file_id || *stream.file_id != old_id) continue;
    if (stream.sink && !stream.sink->rebind_matching(path, new_id)) continue;
    stream.file_id = new_id;
    stream.append_disjoint = true;
  }
}

bool same_file(const Stream& left, const Stream& right) {
  // write・append を含む通常ファイル同士は開いた時点の実体 ID で判定する（P1-08）。
  if (left.file_id && right.file_id) return *left.file_id == *right.file_id;
  if (left.file_id.has_value() != right.file_id.has_value()) return false;
  if (left.path == right.path) return true;
  std::error_code code;
  return std::filesystem::equivalent(path_from_utf8(left.path), path_from_utf8(right.path), code) && !code;
}

// close と flush_output で保存したファイルは、それより前に書いて放置した別の流れに終わりで戻されない
// （Grok のレビューの High）。その流れがまた書けば unsaved が立ち、全体を書き直す。
// 前に保存した流れも on_disk を 0 にする。ファイルはもう相手の中身なので、続きだけを書くと相手の文の上に自分の
// 続きを足してしまう（レビュー 2026-11-20 の H-22）。続きだけを書くのは、外で変えられたファイルに限る。
// 読む流れは何も書かないので、同じファイルへ書いて放置した流れの中身を消してはいけない。
// halt の保存（flush_open_files）はどれも同じ時に起きるので、書きかけは捨てずに on_disk だけを 0 にする（drop が偽）。
// 後に保存する流れが全体を書き、続きだけを相手の文の上に足さない（レビュー R-M08）。
void settle_same_file(Impl& machine, std::size_t index, bool drop, bool pure_append) {
  const Stream& saved = machine.streams.at(index);
  // 非通常ファイルは共有ディスク実体を持たないため、他ストリームの on_disk / unsaved を精算しない（H-2）。
  if (saved.kind != Stream::Kind::File || saved.mode == Stream::Mode::Read || !saved.file_id) return;
  for (auto& [other, stream] : machine.streams) {
    if (other == index || stream.kind != Stream::Kind::File) continue;
    // 純粋な末尾追記（std::ios::app）は既存の先頭を切り詰めないため、他の純粋追記ストリームの追記基準位置と未保存分を保つ。
    if (pure_append && stream.mode == Stream::Mode::Append && !stream.overwrite) continue;
    // 戻す物の無い流れは、ファイルを比べずに飛ばす（same_file はファイルシステムに尋ねる）。
    if (stream.mode == Stream::Mode::Read || (!stream.unsaved && stream.on_disk == 0 && stream.disk_base == 0 &&
                                             stream.mode != Stream::Mode::Append)) continue;
    if (!same_file(saved, stream)) continue;
    if (drop) stream.unsaved = false;
    stream.disk_base = 0;
    stream.on_disk = 0;
    stream.overwrite = true;
    stream.append_disjoint = false;
    stream.reclaimed_disjoint = false;
  }
}

bool save_output(Impl& machine, std::size_t index, bool drop = true) {
  Stream& stream = machine.streams.at(index);
  if (stream.mode == Stream::Mode::Read) return true;
  if (stream.kind == Stream::Kind::Standard) {
    if (index == 1) standard_out(machine).flush();
    else if (index == 2) standard_err(machine).flush();
    return true;
  }
  if (stream.kind != Stream::Kind::File || !stream.unsaved) return true;
  // save_file 後に stream.overwrite を下ろす前に、今回の保存が純粋な末尾追記であったかを記録する。
  const bool pure_append = stream.mode == Stream::Mode::Append && !stream.overwrite;
  // 同じ実体を開いていて回収済み先頭を持つ同僚を、上書き保存の前に読み戻す（BUG-11 レビュー H2）。
  // 純粋追記でも Mode::Write の同僚は settle_same_file で精算されるため skip_pure_append_peers = true で走査する。
  std::vector<StagedWriter> staged;
  std::size_t staged_bytes = 0;
  if (stream.file_id && !stage_reclaimed_writers(machine, index, *stream.file_id, pure_append, staged, staged_bytes)) {
    return false;
  }
  const std::optional<FileIdentity> old_id = stream.file_id;
  bool recreated = false;
  if (!save_file(stream, recreated)) return false;
  if (recreated && old_id && stream.file_id) {
    sync_recreated_append(machine, index, *old_id, *stream.file_id, path_from_utf8(stream.path));
  }
  stream.on_disk = stream.bytes.size();
  stream.overwrite = false;
  stream.unsaved = false;
  if (!pure_append) {
    stream.append_disjoint = false;
    stream.reclaimed_disjoint = false;
  }
  commit_staged_writers(machine, staged);
  settle_same_file(machine, index, drop, pure_append);
  return true;
}

void mark_closed(Impl& machine, std::size_t index) {
  // 閉鎖済み別名だけ別集合に残し、本体・OS ハンドル・バッファは即座に解放する（ADR 0005 改訂）。
  machine.streams.close(index);
  // 閉じた流れが現在入出力なら、標準の別名に戻す。
  if (machine.current_in == index) machine.current_in = 0;
  if (machine.current_out == index) machine.current_out = 1;
}

bool reject_closed(Impl& machine, const Goal& goal, const ResolvedStream& resolved, Cell culprit) {
  if (!resolved.closed) return false;
  raise_formal(machine, formal_existence(machine, "stream", culprit), goal.name, goal.arity);
  return true;
}

bool close_force(Impl& machine, const Goal& goal, Cell option, bool& force) {
  option = machine.heap.deref(option);
  if (option.tag() != Tag::Str || machine.heap.functor_arity(option) != 1 ||
      machine.atoms.name(machine.heap.functor_atom(option)) != "force") {
    return raise_domain(machine, goal, "close_option", option);
  }
  const Cell arg = machine.heap.deref(machine.heap.arg(option, 0));
  if (machine.heap.unbound(arg)) return raise_inst(machine, goal);
  if (arg.tag() != Tag::Atom) return raise_domain(machine, goal, "close_option", option);
  const auto text = atom_text(machine, arg);
  if (text == "true") force = true;
  else if (text == "false") force = false;
  else return raise_domain(machine, goal, "close_option", option);
  return false;
}

bool reject_close_options(Impl& machine, const Goal& goal, bool& force) {
  if (goal.arity == 1) return false;
  const Cell options = machine.heap.deref(goal.arg(machine, 1));
  if (machine.heap.unbound(options)) return raise_inst(machine, goal);
  const WalkedList walked = walk_list(machine, options);
  if (walked.shape == ListShape::Variable || walked.shape == ListShape::Partial || item_unbound(machine, walked)) {
    return raise_inst(machine, goal);
  }
  if (walked.shape != ListShape::Proper) return raise_type(machine, goal, "list", options);
  for (const Cell item : walked.items) {
    if (close_force(machine, goal, item, force)) return true;
  }
  return false;
}

}  // namespace

void run_flush(Impl& machine, const Goal& goal) {
  ResolvedStream resolved{machine.current_out, !machine.streams.is_open(machine.current_out)};
  if (goal.arity == 1 && resolve_stream(machine, goal, goal.arg(machine, 0), resolved)) return;
  const Cell culprit = named_stream(machine, goal, resolved.id);
  if (reject_closed(machine, goal, resolved, culprit)) return;
  Stream& stream = machine.streams.at(resolved.id);
  if (stream.mode == Stream::Mode::Read) {
    raise_formal(machine, formal_permission(machine, "output", "stream", culprit), goal.name, goal.arity);
    return;
  }
  if (!save_output(machine, resolved.id)) {
    raise_formal(machine, formal_system(machine), goal.name, goal.arity);
    return;
  }
  machine.ip = goal.cont;
}

void run_close(Impl& machine, const Goal& goal) {
  bool force = false;
  if (goal.arity == 2 && machine.heap.unbound(machine.heap.deref(goal.arg(machine, 0)))) {
    raise_inst(machine, goal);
    return;
  }
  if (reject_close_options(machine, goal, force)) return;
  ResolvedStream resolved;
  if (resolve_stream(machine, goal, goal.arg(machine, 0), resolved)) return;
  const Cell culprit = goal.arg(machine, 0);
  if (reject_closed(machine, goal, resolved, culprit)) return;
  if (!save_output(machine, resolved.id) && !force) {
    raise_formal(machine, formal_system(machine), goal.name, goal.arity);
    return;
  }
  // 標準ストリームは吐き出すだけで閉じない（iso-notes 8.11.6.1 の A）。閉じると、戻り先の user_output まで
  // 書けなくなり、そのセッションの出力が二度と出ない（レビュー L13）。
  if (machine.streams.at(resolved.id).kind != Stream::Kind::Standard) mark_closed(machine, resolved.id);
  machine.ip = goal.cont;
}

}  // namespace streams

void flush_open_files(Impl& machine) {
  for (auto& [index, stream] : machine.streams) {
    // 開放中ストリームのみ保持するため、未保存のファイルだけ書き出す。
    if (stream.kind != Stream::Kind::File || !stream.unsaved) continue;
    // 書き出せなくても終わり方は変えない。close と違い、誤りを返す相手がいない。保存できたら、同じファイルの後の流れ
    // には全体を書き直させる。前は先に保存した流れの上に、flush 済みの流れが続きだけを足した（レビュー R-M08）。
    // 同僚復元の予算超過で他の流れのフラッシュや終了処理（~Machine）を止めない（BUG-11 レビュー H2）。
    try {
      streams::save_output(machine, index, false);
    } catch (const ResourceLimit&) {
    }
  }
}

}  // namespace mosa
