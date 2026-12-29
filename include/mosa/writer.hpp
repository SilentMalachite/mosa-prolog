#pragma once

// 空白は、隣のトークンが 1 つに融合するときと、コンマの直後だけ置く。
// same_term はユニフィケーションを呼ばない。変数は名前か出現の対応で見る。

#include "mosa/heap.hpp"
#include "mosa/operator_table.hpp"
#include "mosa/reader.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mosa {

struct WriteOptions {
  bool quoted = true;
  bool ignore_ops = false;
  // 7.10.4。C++ の既定は偽のまま。write/1 が真にして渡す。
  bool numbervars = false;
  // 1 度だけ出る名前の無い変数を _ と書く。利用者向けの書き出しは偽で、すべての変数を _G1 などと書く
  // （iso-notes 7.10.5 a の決定 B）。スイートの実行器は、書いた字面を貼り合わせて読み直すので真にする。
  bool underscore_once = false;
  // 引数とリストの要素を区切るコンマの後に、糊付けが要らなくても空白を置く。mosac の生成コードのコメントが使う。
  bool space_args = false;
  // 旗 japanese_punctuation の値（SPEC 第4節、レビュー M8）。真なら、全角記号モードの読み手が別の字句に読む原子を引用する。
  // 書いた字面を同じ旗で読み戻す呼び手（writeq などの述語、REPL）が機械の旗を写す。
  bool fullwidth = false;
  // 項の深さの上限。全体が深さ 1 で、複合項の引数は 1 つ深い。越えた部分項は ... と書き、リストは越える最初の
  // 要素から後ろを |... と書く（iso-notes のデバッガの節）。0 は制限なし。デバッガのポートの行は 10 で書く。
  int max_depth = 0;
  // 値があれば、項を優先度がそれまでの被演算子として書く。それより高い演算子の項と、演算子の原子を括弧に入れる
  // （7.10.5、6.3.4.2）。トップレベルの答えは値を = の右の被演算子として書き、貼り直せるようにする（レビュー M27）。
  // 無ければ write_term と同じく項だけを書き、優先度 1200 まで括弧を付けない。
  std::optional<int> operand_priority;
  // 出力文字列の最大バイト数。超過すると書き出し途中で ResourceLimit("heap_limit") を投げる（H-3）。
  // write_terms は全項の合計バイト数に適用する。nullopt は無制限。
  std::optional<std::size_t> max_bytes;
};

// Swap の out がその項の字面で、子は書かない。Stop は残りの書き出しを捨てる。Last は out を Swap と同じく書いてから
// 残りを捨てる。portray/1 の中の halt で、それまでの字面を行き先に届けるのに使う（レビュー L14）。
enum class WriteCut { Keep, Swap, Stop, Last };

// writer が握るセルを訪ねる側。portray の入れ子で GC が動くとき、呼び手がこれを GC の訪問につなぐ（ADR 0011）。
class WriteRoots {
 public:
  virtual void cell(Cell& slot) = 0;
  virtual void weak(std::uint64_t& raw) = 0;  // 辿らない。生きていれば新しい語、死んでいれば 0

 protected:
  WriteRoots() = default;
  WriteRoots(const WriteRoots&) = default;
  WriteRoots& operator=(const WriteRoots&) = default;
  ~WriteRoots() = default;
};

// replace の間に writer の状態を見せる口。visit は GC が呼び、writer は replace から戻った後で番地の表を直す。
class WriteHeld {
 public:
  virtual void visit(WriteRoots& roots) = 0;
  // 書き出し途中の蓄積バイト数。portray/1 の入れ子実行で進行中の出力をストリーム予算へ計上する（Wave 3 再レビュー）。
  [[nodiscard]] virtual std::size_t buffered_bytes() const noexcept = 0;

 protected:
  WriteHeld() = default;
  WriteHeld(const WriteHeld&) = default;
  WriteHeld& operator=(const WriteHeld&) = default;
  ~WriteHeld() = default;
};

using WriteReplace = WriteCut (*)(void* context, Cell term, std::string& out, WriteHeld& held);

[[nodiscard]] std::string write_term(const Heap& heap, OperatorView operators, Cell term,
                                     WriteOptions options, std::span<const VarName> names,
                                     WriteReplace replace = nullptr, void* context = nullptr);

// terms を 1 つの番号付けで続けて書き、項ごとの字面を返す。作る名前（_G1 など）は、同じ変数には項をまたいでも
// 同じ名前、違う変数には違う名前になる。underscore_once の「1 度だけ」は全部の項を通して数える。トップレベルの
// 答えが束縛ごとに書くのに使う（レビュー M22）。portray を呼ばないので、書く間に GC は動かない。
[[nodiscard]] std::vector<std::string> write_terms(const Heap& heap, OperatorView operators, std::span<const Cell> terms,
                                                   WriteOptions options, std::span<const VarName> names);

// 書いた項の字面の後ろに置く終止符。最後の字が図形の字なら空白を挟む。6.4.2 では図形の字に続く . は同じトークンに
// 入り（#. も +. も 1 つの名前）、終止符にならない（レビュー L17）。読み直しは char_conversion なしで読む。
[[nodiscard]] std::string full_stop_after(std::string_view text);

// 複合項の組を覚えて辿るので、巡回する項や共有 DAG でも有限歩で止まる。
// 使用中ヒープ語数を超えた組表と歩行枠のバイト数は PairNumbers と同様に Heap::limit() へ数え、超過時は
// ResourceLimit("heap_limit") を投げる（ADR 0010 改訂 6）。
[[nodiscard]] bool same_term(const Heap& left_heap, Cell left, std::span<const VarName> left_names,
                             const Heap& right_heap, Cell right, std::span<const VarName> right_names);

}
