#pragma once
// 入出力の流れの値（Stream）と note_edit、標準の流れの字を持たないための keeps_written と drop_consumed。
// internal.hpp を 800 行の上限の内に保つため分けた。

#include "mosa/file_identity.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace mosa {

// 入出力は値のベクタ。抽象クラスにはしない（ADR 0005）。添字が '$stream'(N) の N。
struct Stream {
  enum class Kind { File, Standard, Memory };
  enum class Data { Text, Binary };
  enum class Mode { Read, Write, Append };
  enum class EofAction { Error, EofCode, Reset };
  Kind kind = Kind::Memory;
  Data data = Data::Text;
  Mode mode = Mode::Read;
  EofAction eof_action = EofAction::EofCode;
  std::string bytes;
  std::size_t cursor = 0;
  // read/1 が返し、peek_char/1 などが取り込んだ先読みの末尾。通常の先読みは促しへの返事になり得る。
  std::size_t returned_end = 0;
  std::size_t char_no = 0;
  std::size_t line = 1;
  std::size_t line_pos = 1;
  bool closed = false;
  // 終端の印を一度返したあと。開いた直後の空は cursor が末尾で、こちらは false。
  bool past_end = false;
  bool reposition = true;
  // ファイルのテキストストリームだけ bom/1 の性質を持つ。先頭 BOM 3 バイトの直後を位置 0 とする。
  bool has_bom_prop = false;
  bool bom = false;
  std::size_t bom_bytes = 0;
  // 書いてからまだファイルへ保存していない。halt と終わりはこれが立つ流れだけを書き出す。開いただけの流れや
  // 保存の後に書いていない流れが、後で書かれたファイルを古い写しで潰さないため（レビュー M5 の A1〜A3）。
  bool unsaved = false;
  // bytes の保存済みの長さ。外部の追記は数えないので、追記先のファイル位置とは限らない。
  std::size_t on_disk = 0;
  // 予算逼迫時に RAM から解放した保存済み先頭バイト数と、bytes[0] の論理位置（BUG-11A）。
  std::size_t disk_base = 0;
  std::size_t base_char_no = 0;
  std::size_t base_line = 1;
  std::size_t base_line_pos = 1;
  // 位置を戻して保存済みの部分を書き換えたときと、同じ機械の別の流れが保存したときは末尾追記ではない。
  bool overwrite = false;
  // append 追記時に外部追記等でディスク上の位置が disk_base + on_disk とずれたか（BUG-11 二次レビュー L2）。
  bool append_disjoint = false;
  // append_disjoint の状態で回収が行われ、ディスク上の [0, disk_base) から先頭を復元できないか。
  bool reclaimed_disjoint = false;
  // 読みのファイルは開いた OS ハンドルから必要な分だけ bytes へ足す（全体レビュー推奨2、P1-03）。
  // ハンドル自身が通常ファイルの実体 ID を持ち、pulled は読み取り累計位置を保つ。
  std::unique_ptr<ReadFileHandle> source;
  std::size_t pulled = 0;
  // write モードで開いた通常ファイルの出力ハンドル（P1-04）。保存処理まで同一実体を保持する。
  std::optional<WriteTargetHandle> sink;
  // 通常ファイルを開いた時点の実体 ID（P1-08）。write と append の混在時もパス文字列で誤認しない。
  std::optional<FileIdentity> file_id;
  // 別名の無い流れは nullopt。前は "" で表したので '' が別名の無い最初の流れを指した（レビュー 2026-11-20 の H-21）。
  // 引き当て（各ファイルの find_alias）は optional の == で比べるので、別名の無い流れには当たらない。
  std::optional<std::string> alias;
  std::string path;
};

// 標準の流れ（user_input、user_output、user_error）は位置を持たない（reposition(false)、position の性質も無い）ので、
// 通った字を後で見る道が無い。前は bytes に持ち続け、通った量だけメモリと、ファイルの読みと分け合うヒープ上限の
// バイト予算（stream_bytes_used）を食った（レビュー 2026-11-20 の H-26）。書きは OS へ渡すだけで bytes に置かない。
// cursor と行の数え（format の ~N が見る line_pos）は今までどおり進む。
inline bool keeps_written(const Stream& stream) { return stream.kind != Stream::Kind::Standard; }

// 標準入力の読み終えた字（cursor の前）を捨てる。読む述語の頭でだけ呼ぶ。read の途中で捨てると、give_back の had や
// U+FFFD の置き換え（read_pred.cpp の deliver）の持つ位置がずれる。peek で取り込んだ字は cursor の後ろなので残る。
inline void drop_consumed(Stream& stream) {
  if (stream.kind != Stream::Kind::Standard || stream.cursor == 0) return;
  stream.returned_end -= std::min(stream.returned_end, stream.cursor);
  stream.bytes.erase(0, std::min(stream.cursor, stream.bytes.size()));
  stream.cursor = 0;
}

// REPL が標準入力から直接読んだ行も read/1 と同じ文字単位で数える。
void note_input(Stream& stream, std::string_view slice);

// 追記ストリームの位置を現在の bytes 末尾へ戻す（定義は streams.cpp）。
void seek_stream_end(Stream& stream);

// 書き込みの前、cursor を末尾までに収めた後に呼ぶ。
// 追記（Mode::Append）は POSIX O_APPEND と同じく、位置移動の後でも常に末尾へ戻して追記し、保存済み領域の上書きにしない。
inline void note_edit(Stream& stream) {
  stream.unsaved = true;
  if (stream.mode == Stream::Mode::Append) {
    if (stream.cursor < stream.bytes.size()) seek_stream_end(stream);
    return;
  }
  if (stream.cursor < stream.on_disk) {
    stream.overwrite = true;
    stream.on_disk = stream.cursor;
  }
}

}  // namespace mosa
