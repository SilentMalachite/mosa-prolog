// 流れのヒープ上限バイト予算管理・フラッシュ済み先頭バッファ回収・遅延読み足し（ADR 0010、BUG-11A）。
// streams.cpp を 800 行上限の内に保つため分けた。
// テスト: tests/cpp/stream_budget_test.cpp, tests/cpp/standard_traffic_test.cpp, tests/cpp/file_flush_test.cpp

#include "../machine/internal.hpp"
#include "mosa/console.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>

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

}  // namespace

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

// ヒープ上限のバイト予算の残り。読むたび・書くたびに全体から数える（レビュー M1、BUG-11A）。
std::size_t stream_byte_budget(const Impl& machine) {
  const std::size_t total = heap_byte_budget(machine.heap.limit());
  const std::size_t used = stream_bytes_used(machine);
  return used >= total ? 0 : total - used;
}

// 予算逼迫時のみ、通常ファイル出力ストリーム（sink 保有・非 overwrite）の保存済み先頭領域を RAM から回収する。
// 通常時は保持されるため file_flush_test の m5_tail_gone や h22 テストの復元契約と両立する。
// machine.streams への追加・削除は行わないため、呼び出し側の Stream& 参照は無効化されない。
std::size_t reclaim_flushed_streams(Impl& machine) {
  std::size_t reclaimed = 0;
  for (Stream& stream : machine.streams) {
    const bool ok = !stream.closed && stream.kind == Stream::Kind::File && stream.mode != Stream::Mode::Read &&
                    stream.sink.has_value() && !stream.overwrite && stream.on_disk > 0 &&
                    stream.cursor >= stream.on_disk && stream.on_disk >= stream.bom_bytes;
    if (ok) reclaimed += trim_flushed_prefix(stream);
  }
  return reclaimed;
}

// 出力・open_string・BOM 確保の直前に呼ぶ。note_edit より前に置くことで ResourceLimit 時に状態が汚れない。
void ensure_stream_budget(Impl& machine, std::size_t needed) {
  if (needed == 0) return;
  if (stream_byte_budget(machine) >= needed) return;
  if (reclaim_flushed_streams(machine) > 0 && stream_byte_budget(machine) >= needed) return;
  throw ResourceLimit("heap_limit");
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
    if (remaining == 0 && reclaim_flushed_streams(machine) > 0) {
      used = stream_bytes_used(machine);
      remaining = used >= total ? 0 : total - used;
    }
    const bool returned = standard_input_has_returned();
    const int byte = standard_input_get();
    if (byte == std::char_traits<char>::eof()) return PullStatus::Eof;
    stream.bytes.push_back(static_cast<char>(static_cast<unsigned char>(byte)));
    if (returned) stream.returned_end = stream.bytes.size();
    if (remaining == 0) throw ResourceLimit("heap_limit");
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
