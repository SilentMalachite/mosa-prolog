#pragma once

// ADR 0010 の mark-and-compact。GC は run_loop の 2 歩の間（gc_safe_point）でだけ走るので、組込や生成関数の
// C++ の局所変数が握るセルは動かない。入れ子の run_loop を回す C++ だけが RootScope で値を登録する。
//
// ルートの一覧（Serena の find_referencing_symbols で Impl・Entry・Extra・Trail・Binding のフィールドを洗った結果）。
//   Impl::ip（枠）、Impl::bindings[].variable（セル）、Impl::stack の各 Entry、Impl::gc_roots。
//   Impl::native_args[0..native_arity) と Impl::native_cont は native_reg_active が真のときだけルートにする（ADR 0031）。
//   native_arity 以上の古いスロットは辿らず、Marker::frame は kNoFrame と kRegFrame 番兵をスキップする。
//   Impl::ball は exception が真のときだけルートにする。偽のときは collect_garbage が Cell{} に戻す。入れ子の
//     run_loop（portray など）が捕まった例外の後に残す古い番地は、切り詰めの後で別の語（枠など）を
//     指しうる。それを項として辿ると、枠の語に違う種類が付いて枠を辿り損ねる。安全点では exception は常に偽で、
//     ball を読むのは exception が真のとき（run_loop・errors.cpp）だけなので、消しても意味は変わらない。
//   Entry（GcVisitor::entry）: collect（収集の状態。solutions.cpp の Collecting::visit が goal の枠、templ・witnesses・
//     hidden のセル、VarIds を辿る。VarIds の base は水位なので heap_mark、stable・local・homes・alias は弱い参照、
//     ext_raw は答えに戻すので強い参照。ADR 0013）、env と pattern はセル、redo_goal と cont は枠、heap_mark・trail_mark・extras_mark は
//     水位。cut・catch_mark・native_cut・Extra::trim_to・Impl::catch_log・Impl::scan_log は選択点スタックの高さか
//     添字で、ヒープではないので触らない。
//     candidates は節の番号（Clause::id、ADR 0015）か生成関数の状態（native_control.cpp の push_branch は語 1 の下位
//     32 ビットの状態）で、ヒープの添字ではない。cursor も節の番号、generation はデータベースの世代で、触らない。
//     Capture の next と cursor は流れの番号で、束縛先のセルは pattern、継続は CaptureExit の cont にある。
//   Extra（extras）はルートではない。制御枠の語 1 から届いたものだけが生き、その env（セル）と cont（枠）を辿る。
//   env は Entry と Extra が共有するので、どちらからも GcVisitor::env を通して 1 度だけ辿る（ADR 0011 の改訂 3）。
//   Trail::slots は弱い参照。印の付いた語を指す項目だけを残す。
//   Trail::mark は計画では weak_address だが、生きた語の番地ではなく水位（heap.data() + heap_mark）なので、
//     heap_mark と同じく rank で写す。死んだ語を 0（nullptr）にすると unify の境界の意味が変わる。
//   ルートでないもの: Stop（呼び手へ返した写し。次の next() の後に古い Stop のセルを読まない）、streams・
//     predicates・main_goal（ヒープの値を持たない）、native_next・native_next_unit（関数の番地と単位表）。
//
// RootScope を置く入れ子（計画 Task 5）。入れ子の後で使う const Goal& は可変の写しを登録してから使う。
//   load_directive.cpp の run_parked（退避したスタック・束縛・水位）。extras とトレイルは退避せず水位だけ持つ。
//   load.cpp の load_source（heap_base・inits）、load_use.cpp の apply_use（arg）、consult.cpp の run_consult（goal）。
//   write_portray.cpp の run_goal（Snap）と apply_portray（writer の
//     積んだ仕事・名前・番地の表。WriteHeld 経由、ADR 0011）、write_pred.cpp の run_out（goal）。
//   lgt_copy.cpp の copied_stop は何も持たない（コメント参照）。

#include "mosa/cell.hpp"
#include "mosa/machine.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace mosa {

struct Entry;
struct EnvCells;
struct Collector;

// ヒープの 1 語のバイト数。statistics/2 と trace_gc の行が同じ値で換算する。
inline constexpr std::size_t kHeapWordBytes = sizeof(std::uint64_t);

struct GcStats {
  std::uint64_t count = 0;
  std::uint64_t freed_words = 0;
  std::chrono::steady_clock::duration time{};
};

// 入れ子の run_loop を回す C++ が握る値を、GC が印付けと書き換えの 2 回に分けて訪ねる。
class GcVisitor {
 public:
  virtual void cell(Cell& slot) = 0;
  virtual void frame(std::uint64_t& index) = 0;       // kNoFrame と kRegFrame は飛ばす
  virtual void heap_mark(std::size_t& mark) = 0;
  virtual void trail_mark(std::size_t& mark) = 0;
  virtual void extras_mark(std::size_t& mark) = 0;
  virtual void weak_address(std::uint64_t& raw) = 0;  // 印付けでは辿らない。生きていれば新番地、死んでいれば 0
  // ヒープの添字。印付けでは辿らない。生きていれば新しい添字、死んでいれば SIZE_MAX（0 は生きた添字でありうる）
  virtual void weak_index(std::size_t& index) = 0;
  void entry(Entry& entry);                           // Entry のセル・枠・水位をすべて訪ねる
  // 共有の env は 1 回の訪問で 1 度だけ訪ねる。書き換えを 2 度当てると番地がずれる（ADR 0011 の改訂 3）。
  void env(EnvCells* env);
  // 収集の状態も Entry の写しと共有するので、env と同じく 1 回の訪問で 1 度だけ訪ねる（ADR 0013）。
  void collect(Collector* collector);

 protected:
  GcVisitor() = default;
  explicit GcVisitor(std::uint64_t pass) : pass_(pass) {}
  GcVisitor(const GcVisitor&) = default;
  GcVisitor& operator=(const GcVisitor&) = default;
  ~GcVisitor() = default;

 private:
  std::uint64_t pass_ = 0;
};

using RootVisit = std::function<void(GcVisitor&)>;

class RootScope {  // 構築で Impl::gc_roots に積み、破棄で外す
 public:
  RootScope(Machine::Impl& machine, RootVisit visit);
  ~RootScope();
  RootScope(const RootScope&) = delete;
  RootScope& operator=(const RootScope&) = delete;

 private:
  Machine::Impl& machine_;
};

void collect_garbage(Machine::Impl& machine);  // 無条件に 1 回
void gc_safe_point(Machine::Impl& machine);    // run_loop が step の前に呼ぶ。比較 1 回で抜けるのが普通
// 空きを生まない GC の数と空きの基準を戻す（ADR 0010 の改訂 B）。問い合わせ・consult・load_program の始まりで呼ぶ。
void reset_gc_judgement(Machine::Impl& machine);
// ADR 0010 の改訂 2。収集が答えを外に持つたびに語数を足し、上限を超えれば ResourceLimit("heap_limit")。
// 返すのは Collecting の破棄（Heap::release）で、安全点が trigger を直す。
void hold_answer_words(Machine::Impl& machine, std::size_t words);
// 問い合わせの後も残る値（nb_setval/2）の持った語を drop から add へ替える前に呼ぶ。替えた和が上限を超えるなら、
// 何も変えずに同じ ResourceLimit("heap_limit") を投げる。持った語は止めた後も返らないので、先に確かめる（レビュー
// H-03）。drop は今持っている語の一部である。
void check_held_swap(const Machine::Impl& machine, std::size_t drop, std::size_t add);
// Impl の構築で呼ぶ。柔らかい容量と閾値を上限から決め、MOSA_GC_STRESS を読む。
void init_gc(Machine::Impl& machine);
// 旗 trace_gc の 1 行（改行なし）。numbers は回数・前後の KiB・容量の KiB・ミリ秒の 5 つで、鍵 gc_trace の ~w に入る。
[[nodiscard]] std::string gc_trace_text(Machine::Impl& machine, std::span<const std::string> numbers);

// ここから下は gc*.cpp の間だけで使う。
// 語の種類は 1 語 2 ビット。印付けが決め、詰め直しがこれに従って中身を書き換える。
enum class WordKind : std::uint64_t { Cell = 0, Raw = 1, FrameIndex = 2, ExtrasIndex = 3 };

struct GcMarks {
  std::size_t used = 0;                     // 印付けの時点の heap.size()
  std::vector<std::uint64_t> live;          // 1 語 1 ビット。used の位置まで引けるよう 1 区画多い
  std::vector<std::uint64_t> kinds;         // 1 語 2 ビット（WordKind）
  std::vector<std::uint64_t> extras_live;   // extras の 1 項目 1 ビット
  std::size_t peak_cells = 0;               // 印付けの語のスタックの最大の深さ。テストが見るだけで、振る舞いは変えない
};

// gc_mark.cpp。ルートから届く語に印と種類を付ける。
void mark_live(Machine::Impl& machine, GcMarks& marks);
// gc_compact.cpp。印の付いた語を順序を保って下へ詰め、ルート・extras・トレイルを書き換える。
void compact_live(Machine::Impl& machine, const GcMarks& marks);
// gc.cpp。印付けと書き換えが同じ順でルートを訪ねる。
void visit_roots(Machine::Impl& machine, GcVisitor& visitor);

}  // namespace mosa
