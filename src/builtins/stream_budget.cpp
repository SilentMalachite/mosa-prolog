// 流れのヒープ上限バイト予算管理・フラッシュ済み先頭バッファ回収・遅延読み足し（ADR 0010、BUG-11A）。
// streams.cpp を 800 行上限の内に保つため分けた。
// テスト: tests/cpp/stream_budget_test.cpp, tests/cpp/standard_traffic_test.cpp, tests/cpp/file_flush_test.cpp

#include "../machine/internal.hpp"
#include "mosa/console.hpp"
#include "mosa/path_text.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa {
namespace {

// 解放する先頭 [0, drop) の終端位置を base_* へ進める。cursor と一致する通常経路は O(1) で引き継ぐ。
void advance_base_position(Stream& stream, std::size_t drop) {
  if (drop == stream.cursor) {
    stream.base_char_no = stream.char_no;
    stream.base_line = stream.line;
    stream.base_line_pos = stream.line_pos;
    return;
  }
  const std::size_t start = stream.bom_bytes;
  if (stream.data == Stream::Data::Binary) {
    stream.base_char_no += drop - start;
    return;
  }
  const std::string_view prefix{stream.bytes.data(), drop};
  std::size_t index = start;
  while (index < drop) {
    const std::size_t width = text_char_width(prefix, index);
    const bool newline = width == 1 && prefix[index] == '\n';
    index += width;
    stream.base_char_no += 1;
    if (newline) {
      stream.base_line += 1;
      stream.base_line_pos = 1;
    } else {
      stream.base_line_pos += 1;
    }
  }
}

// 保存済み先頭領域 [0, on_disk) を RAM から解放し、ディスク上の基準オフセット disk_base へ繰り上げる。
std::size_t trim_flushed_prefix(Stream& stream) {
  const std::size_t drop = std::min(stream.on_disk, stream.bytes.size());
  if (drop == 0) return 0;
  if (stream.append_disjoint) stream.reclaimed_disjoint = true;
  advance_base_position(stream, drop);
  stream.bytes.erase(0, drop);
  stream.bom_bytes = 0;
  if (stream.bytes.empty()) {
    std::string{}.swap(stream.bytes);
  } else if (stream.bytes.capacity() > stream.bytes.size() * 2 + 4096) {
    stream.bytes.shrink_to_fit();
  }
  stream.disk_base += drop;
  stream.cursor -= drop;
  stream.on_disk = 0;
  return drop;
}

bool reclaimable_prefix(const Stream& stream) noexcept {
  // 非通常ファイルは読戻し不要で回収を許可し、書込専用通常ファイルは read_prefix 失敗を防ぐため抑止する（H-2・M-13）。
  return stream.kind == Stream::Kind::File && stream.mode != Stream::Mode::Read &&
         stream.sink.has_value() && !stream.overwrite && stream.on_disk > 0 && stream.on_disk >= stream.bom_bytes &&
         (!stream.sink->identity().has_value() || stream.sink->can_read_prefix());
}

std::size_t saturating_add(std::size_t a, std::size_t b) noexcept {
  const std::size_t room = std::numeric_limits<std::size_t>::max() - a;
  return b > room ? std::numeric_limits<std::size_t>::max() : a + b;
}

// 読み戻した先頭 [0, restored_prefix) を noexcept で反映し、base_* と on_disk を先頭基準へ戻す。
void apply_restored_prefix(Stream& stream, std::string& full, std::size_t restored_prefix) noexcept {
  stream.bytes.swap(full);
  stream.cursor += restored_prefix;
  stream.on_disk += restored_prefix;
  stream.disk_base = 0;
  stream.reclaimed_disjoint = false;
  stream.base_char_no = 0;
  stream.base_line = 1;
  stream.base_line_pos = 1;
  stream.bom_bytes = stream.bom ? std::size_t{3} : std::size_t{0};
}

}  // namespace

// 今のヒープ（バイト換算）・進行中の write 出力・開いた流れの中身の合計。数えるときはあふれないよう飽和させる。
std::size_t stream_bytes_used(const Impl& machine) {
  std::size_t used = saturating_add(heap_byte_budget(machine.heap.size()), machine.active_write_bytes);
  for (const auto& [id, stream] : machine.streams) {
    (void)id;
    used = saturating_add(used, stream.bytes.size());
  }
  return used;
}

// ヒープ上限のバイト予算の残り。読むたび・書くたびに全体から数える（レビュー M1、BUG-11A）。
std::size_t stream_byte_budget(const Impl& machine) {
  const std::size_t total = heap_byte_budget(machine.heap.limit());
  const std::size_t used = stream_bytes_used(machine);
  return used >= total ? 0 : total - used;
}

// 対象が追記ストリームで保存済み先頭を自己回収できるとき、その回収後の残余予算を副作用なしで返す（H-3）。
std::size_t stream_append_self_budget(const Impl& machine, const Stream& stream) {
  if (stream.mode != Stream::Mode::Append || !reclaimable_prefix(stream) || stream.cursor >= stream.on_disk) {
    return stream_byte_budget(machine);
  }
  const std::size_t total = heap_byte_budget(machine.heap.limit());
  std::size_t used = saturating_add(heap_byte_budget(machine.heap.size()), machine.active_write_bytes);
  for (const auto& [id, item] : machine.streams) {
    (void)id;
    const std::size_t drop = &item == &stream ? std::min(item.on_disk, item.bytes.size()) : std::size_t{0};
    used = saturating_add(used, item.bytes.size() - drop);
  }
  return used >= total ? 0 : total - used;
}

// portray ありの print/1,2（リトライ不可）向けに、全回収可能分と上書き相殺分を見込んだ予算上限を返す（H-3）。
std::size_t stream_potential_write_budget(const Impl& machine, const Stream& target) {
  const std::size_t total = heap_byte_budget(machine.heap.limit());
  std::size_t used = saturating_add(heap_byte_budget(machine.heap.size()), machine.active_write_bytes);
  for (const auto& [id, item] : machine.streams) {
    (void)id;
    const bool can_drop =
        reclaimable_prefix(item) && (item.cursor >= item.on_disk || (&item == &target && item.mode == Stream::Mode::Append));
    const std::size_t drop = can_drop ? std::min(item.on_disk, item.bytes.size()) : std::size_t{0};
    used = saturating_add(used, item.bytes.size() - drop);
  }
  std::size_t budget = used >= total ? 0 : total - used;
  if (keeps_written(target) && target.mode != Stream::Mode::Append && target.cursor < target.bytes.size()) {
    budget = saturating_add(budget, target.bytes.size() - target.cursor);
  }
  return budget;
}

// 予算逼迫時のみ、通常ファイル出力ストリーム（sink 保有・非 overwrite）の保存済み先頭領域を RAM から回収する。
// 通常時は保持されるため file_flush_test の m5_tail_gone や h22 テストの復元契約と両立する。
// machine.streams への追加・削除は行わないため、呼び出し側の Stream& 参照は無効化されない。
std::size_t reclaim_flushed_streams(Impl& machine, const Stream* skip_stream, const FileIdentity* skip_file) {
  std::size_t reclaimed = 0;
  for (auto& [id, stream] : machine.streams) {
    (void)id;
    if (&stream == skip_stream) continue;
    if (skip_file != nullptr && stream.file_id && *stream.file_id == *skip_file) continue;
    if (reclaimable_prefix(stream) && stream.cursor >= stream.on_disk) reclaimed += trim_flushed_prefix(stream);
  }
  return reclaimed;
}

// 出力・open_string・BOM 確保の直前に呼ぶ。note_edit より前に置くことで ResourceLimit 時に状態が汚れない。
void ensure_stream_budget(Impl& machine, std::size_t needed, const Stream* skip_stream, const FileIdentity* skip_file) {
  if (needed == 0) return;
  if (stream_byte_budget(machine) >= needed) return;
  if (reclaim_flushed_streams(machine, skip_stream, skip_file) > 0 && stream_byte_budget(machine) >= needed) return;
  throw ResourceLimit("heap_limit");
}

// append 出力で cursor < on_disk のとき、予算に収まる見込みがある場合だけ末尾復帰と自己回収を行う（BUG-11 レビュー M3a）。
void ensure_append_budget(Impl& machine, Stream& stream, std::size_t needed) {
  if (needed == 0) return;
  if (stream_byte_budget(machine) >= needed) return;
  if (reclaim_flushed_streams(machine) > 0 && stream_byte_budget(machine) >= needed) return;
  const std::size_t total = heap_byte_budget(machine.heap.limit());
  const std::size_t used = stream_bytes_used(machine);
  const std::size_t self_drop =
      reclaimable_prefix(stream) ? std::min(stream.on_disk, stream.bytes.size()) : std::size_t{0};
  if (self_drop == 0 || used == std::numeric_limits<std::size_t>::max() || used < self_drop) {
    throw ResourceLimit("heap_limit");
  }
  const std::size_t after_drop = used - self_drop;
  if (after_drop > total || total - after_drop < needed) throw ResourceLimit("heap_limit");
  seek_stream_end(stream);
  (void)trim_flushed_prefix(stream);
  if (stream_byte_budget(machine) < needed) throw ResourceLimit("heap_limit");
}

// 回収済み先頭 [0, disk_base) を予算内で同一実体から読み戻す（BUG-11 レビュー H1）。
bool restore_flushed_prefix(Impl& machine, Stream& stream) {
  if (stream.disk_base == 0) return true;
  if (!stream.sink || stream.reclaimed_disjoint) return false;
  const std::size_t drop = stream.disk_base;
  ensure_stream_budget(machine, drop, &stream, nullptr);
  std::string full;
  full.reserve(drop + stream.bytes.size());
  full.resize(drop);
  if (!stream.sink->read_prefix(path_from_utf8(stream.path), std::span<char>{full.data(), drop})) return false;
  full.append(stream.bytes);
  apply_restored_prefix(stream, full, drop);
  return true;
}

// 同一実体を開いていて回収済み先頭を持つ同僚ストリームを、切詰・保存前に一時バッファへ復元する（BUG-11 レビュー H2）。
bool stage_reclaimed_writers(Impl& machine, std::size_t exclude_index, const FileIdentity& target,
                             bool skip_pure_append_peers, std::vector<StagedWriter>& staged,
                             std::size_t& staged_bytes) {
  for (const auto& [index, stream] : machine.streams) {
    if (index == exclude_index) continue;
    if (stream.kind != Stream::Kind::File || stream.mode == Stream::Mode::Read) continue;
    if (stream.disk_base == 0 || !stream.file_id || *stream.file_id != target) continue;
    if (skip_pure_append_peers && stream.mode == Stream::Mode::Append && !stream.overwrite) continue;
    if (!stream.sink || stream.reclaimed_disjoint) return false;
    const std::size_t need = stream.disk_base;
    const std::size_t total = heap_byte_budget(machine.heap.limit());
    std::size_t base = stream_bytes_used(machine);
    const bool fits_now = base <= total && staged_bytes <= total - base && need <= total - base - staged_bytes;
    if (!fits_now) {
      if (reclaim_flushed_streams(machine, &stream, &target) > 0) base = stream_bytes_used(machine);
      if (base > total || staged_bytes > total - base || need > total - base - staged_bytes) {
        throw ResourceLimit("heap_limit");
      }
    }
    std::string full;
    full.reserve(need + stream.bytes.size());
    full.resize(need);
    if (!stream.sink->read_prefix(path_from_utf8(stream.path), std::span<char>{full.data(), need})) return false;
    full.append(stream.bytes);
    staged.push_back(StagedWriter{index, std::move(full), need});
    staged_bytes += need;
  }
  return true;
}

void commit_staged_writers(Impl& machine, std::vector<StagedWriter>& staged) noexcept {
  for (StagedWriter& item : staged) {
    if (Stream* stream = machine.streams.find(item.index)) {
      apply_restored_prefix(*stream, item.full, item.restored_prefix);
    }
  }
}

PullStatus pull_stream(Impl& machine, Stream& stream) {
  if (stream.mode != Stream::Mode::Read) return PullStatus::Eof;
  // 予算は呼ぶたびに全体から数える（M1）。足りなければフラッシュ済み出力の先頭を回収してから判定する。
  const std::size_t total = heap_byte_budget(machine.heap.limit());
  std::size_t used = stream_bytes_used(machine);
  if (used > total) {
    if (reclaim_flushed_streams(machine) > 0) used = stream_bytes_used(machine);
    if (used > total) throw ResourceLimit("heap_limit");
  }
  std::size_t remaining = total - used;
  if (stream.kind == Stream::Kind::Standard) {
    if (machine.disable_stdin) return PullStatus::Eof;
    if (remaining == 0 && reclaim_flushed_streams(machine) > 0) {
      used = stream_bytes_used(machine);
      remaining = used >= total ? 0 : total - used;
    }
    // push_back や standard_input_get より前に上限を判定し、超過バイトの残留と入力消失を防ぐ（M-4）。
    if (remaining == 0) throw ResourceLimit("heap_limit");
    const bool returned = standard_input_has_returned();
    const int byte = standard_input_get();
    if (byte == std::char_traits<char>::eof()) return PullStatus::Eof;
    stream.bytes.push_back(static_cast<char>(static_cast<unsigned char>(byte)));
    if (returned) stream.returned_end = stream.bytes.size();
    return PullStatus::More;
  }
  if (stream.kind != Stream::Kind::File || !stream.source) return PullStatus::Eof;
  // 塊は持っている分に合わせて倍に伸ばす。大きな項を読み直す read_term が塊ごとに頭から読んでも線形程度で済む。
  const std::size_t want = std::min<std::size_t>(std::max<std::size_t>(65536, stream.bytes.size()), 8 * 1024 * 1024);
  if (remaining < want && reclaim_flushed_streams(machine) > 0) {
    used = stream_bytes_used(machine);
    if (used > total) throw ResourceLimit("heap_limit");
    remaining = total - used;
  }
  const std::size_t take = remaining >= want ? want : remaining + 1;
  std::string chunk(take, '\0');
  const ReadResult got = stream.source->read_at(stream.pulled, chunk);
  if (got.status == ReadStatus::Error) return PullStatus::Error;
  if (got.status == ReadStatus::Eof || got.bytes == 0) return PullStatus::Eof;
  stream.pulled += got.bytes;
  stream.bytes.append(chunk.data(), got.bytes);
  if (got.bytes > remaining) throw ResourceLimit("heap_limit");
  return PullStatus::More;
}

}  // namespace mosa
