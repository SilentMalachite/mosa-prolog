#pragma once

// 選択点のスタックの枠（Entry と Pick）、制御枠の中身（Extra と Ctrl）、節とゴールの変数の値（EnvCells）、
// multifile の宣言（SharedPred）。internal.hpp の 800 行の上限のために、その頭から分けた。Impl を知らないので、
// internal.hpp はこれを Impl の定義より先に読む。

#include "mosa/heap.hpp"
#include "mosa/ir.hpp"
#include "mosa/runtime.hpp"

#include "clause_index.hpp"
#include "clause_list.hpp"
#include "gc.hpp"
#include "state_alloc.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace mosa {

inline constexpr std::uint64_t kNoFrame = UINT64_MAX;
inline constexpr std::size_t kFrameHead = 4;
// 生成コードは rt::kFrameHead でゴール枠の引数を読む。2 つは同じ枠の同じ頭である。
static_assert(rt::kFrameHead == kFrameHead);

// 節や call/1 のゴールの変数の値。継続と選択点が共有し、GC は gc_pass で 1 回の回収に 1 度だけ訪ねる。
// 書き換えるのは GC だけである。作った機械の Heap::state に自分の語を数え、放すときに引く（ADR 0010 の改訂 3）。
// Heap は Impl の 2 番目の要素なので、Impl の中の env はどれも Heap より先に壊れる。
// shared は節の共有の項（ADR 0022）。materialize がそのスロットを最初に読むときに組む。
struct EnvCells {
  EnvCells(Heap& heap, std::vector<Cell> values, std::shared_ptr<const SharedTable> table = nullptr);
  ~EnvCells();
  EnvCells(const EnvCells&) = delete;
  EnvCells& operator=(const EnvCells&) = delete;

  std::vector<Cell> cells;
  std::shared_ptr<const SharedTable> shared;
  std::uint64_t gc_pass = 0;
  Heap* owner;
};
using EnvRef = std::shared_ptr<EnvCells>;

// 節の格納の木（節の本体）。上限には数えない。
[[nodiscard]] GoalRef make_goal(IrTerm term);
// 実行時に訳したゴールの木。木の語を heap の Heap::state に数える（ADR 0010 の改訂 3）。
[[nodiscard]] GoalRef make_run_goal(Heap& heap, IrTerm term);
// goal の args[index] を、goal と同じ持ち主で指す。
[[nodiscard]] GoalRef sub_goal(const GoalRef& goal, std::size_t index);
[[nodiscard]] EnvRef make_env(Heap& heap, std::vector<Cell> cells, std::shared_ptr<const SharedTable> shared = nullptr);

// Entry::cursor の「もう試す節が無い」。番号は 2^62 の前後から振るので、この値は節の番号にならない。
inline constexpr std::size_t kNoClause = SIZE_MAX;

// multifile と discontiguous の宣言。述語が無くても残す。宣言だけで節の無い手続きになる（iso-notes 7.8.3 の決定 B）。
// shared は multifile。複数のテキストに節を足してよい印でもある。
struct SharedPred {
  std::uint32_t module = 0;
  std::uint32_t name = 0;
  std::uint16_t arity = 0;
  bool shared = true;
};

enum class Pick : std::uint8_t {
  Clauses,
  ElseGoal,
  Negation,
  Once,
  Repeat,
  Catch,
  Cleanup,
  AtomGen,
  Retract,
  Barrier,
  // 節の本体は実行しない。Clauses に載せるとやり直しが節を呼ぶ。
  ClauseScan,
  PredGen,
  // ストリームの性質は節ではない。やり直しを節の番号に載せない。
  StreamGen,
  // 生成関数の節の候補。選択点作成時に定義先 PredKey を pred_* へ刻印し、detach_native（hold_alternatives）前は
  // cursor == kNoClause かつ scan_log 未登録であることで節の走査から除外する。
  Native,
  // 動いている findall・bagof・setof（ADR 0013）。ここへ戻ればゴールの解は尽きたので、答えを束ねる。
  Collect,
  // with_output_to/2 の間の出力先。next は元の流れ、cursor は差し替え先、pattern は捕獲結果の束縛先。
  Capture,
  // setup_call_cleanup/3 の後始末（ADR 0016）。pattern が Cleanup、module がその文脈。解ではない。
  CallCleanup,
  // TraceObserver 有効時の Cleanup 実行区間番兵（ADR 0033）。この上では証明木・診断の観測を無効化する。解ではない。
  CleanupRun,
  // デバッガの箱の番兵（ADR 0028）。redo_goal が元のゴール枠、next が箱の番号、armed が「まだ抜けていない」。水位は
  // 写しの枠と出口の枠を積む前。soft_id は 0 のままにし、armed と cond_ok を *-> の else として読ませない。解ではない。
  DebugBox,
  // 中に選択点を残して抜けた箱の再試行の印（ADR 0028）。next が箱の番号、cut が番兵の添字。解ではない。
  DebugRedo
};

// 動いている収集の状態（ADR 0013）。Pick::Collect の Entry が持つ。中身は solutions.cpp だけが知る。
// Entry の写し（退避したスタック）も同じものを指すので、GC は gc_pass で 1 回の訪問に 1 度だけ辿る。
struct Collector {
  std::uint64_t gc_pass = 0;
  Collector() = default;
  Collector(const Collector&) = delete;
  Collector& operator=(const Collector&) = delete;
  virtual ~Collector() = default;
  virtual void visit(GcVisitor& visitor) = 0;
};
using CollectRef = std::shared_ptr<Collector>;

// 抜けた Catch のスタック位置と、その Entry の effect_id。入れ子の実行の後では同じ位置に別の Catch が
// ありうるので、位置だけでは有効に戻す相手を決めない。
struct CatchRecord {
  std::size_t index = 0;
  std::uint64_t id = 0;
};

enum class SinkKind : std::uint8_t { Stream, Atom, Codes };

// 選択点の低頻度欄（ADR 0032）。通常の Pick::Native と節走査（Clauses・ClauseScan・Retract）では確保せず、
// 作った機械の Heap::state に自分の語を数えて破棄時に戻す（ADR 0010 の改訂 3）。
struct EntryAux {
  explicit EntryAux(Heap& heap);
  ~EntryAux();
  EntryAux(const EntryAux&) = delete;
  EntryAux& operator=(const EntryAux&) = delete;

  // PredGen は述語の番号（Predicate::serial）、StreamGen と Native（push_branch/push_soft）は状態。
  IdList candidates;
  GoalRef else_goal;
  // 選択点の種類によっては、組込が状態のセルを置く（operators.cpp）。null は空と同じ。
  EnvRef env;
  GoalRef recovery;
  // Pick::Collect の収集の状態。ほかの選択点では null。
  CollectRef collect;
  Cell pattern{};
  std::uint64_t cont = kNoFrame;
  // 0 は *-> の else ではない印。64 ビットなので、決定的に外れる *-> を何回まわしてもあふれない（ADR 0012）。
  std::uint64_t soft_id = 0;
  // else_goal・recovery・CallCleanup を動かす文脈モジュール。
  std::uint32_t module = 0;
  // 節ではない組込のやり直し。1 は atom_concat、2 は sub_atom、3 は旗、4 は current_op、
  // 5 は current_char_conversion、6 は length。
  std::uint8_t gen_kind = 0;
  SinkKind sink_kind = SinkKind::Stream;
  bool cond_ok = false;
  bool armed = false;
  Heap* owner;
};

struct Entry {
  Pick pick = Pick::Clauses;
  KeyKind key_kind = KeyKind::Any;
  std::uint16_t pred_arity = 0;
  std::uint32_t pred_module = 0;
  std::uint32_t pred_name = 0;
  std::uint32_t key_arity = 0;
  std::uint64_t key_value = 0;
  std::size_t heap_mark = 0;
  std::size_t trail_mark = 0;
  std::size_t extras_mark = 0;
  std::uint64_t redo_goal = kNoFrame;
  std::size_t cut = 0;
  // 0 は束縛の水位だけで、選択点ではない。catch_log と scan_log はこの番号で同じ枠かを確かめる。
  std::uint64_t effect_id = 0;
  // 積んだときの Impl::catch_log の長さ。やり直すとき、これより後に無効にした Catch を有効に戻す。
  std::size_t catch_mark = 0;
  // Pick::Native のやり直しで呼ぶ生成関数・その単位と、2 本の静的候補列（節の順で遅延マージする、ADR 0009 改訂）。
  rt::NativeProc native = nullptr;
  const rt::UnitState* native_unit = nullptr;
  std::span<const std::uint32_t> native_states{};
  std::span<const std::uint32_t> native_other{};
  // Clauses・Retract・ClauseScan は次に試す節の番号（尽きたら kNoClause）。sub_atom の AtomGen は Length、
  // デバッガの番兵 Pick::DebugBox は開いたときの深さをここに置く。
  std::size_t cursor = kNoClause;
  // Clauses・Retract・ClauseScan の走査を始めたときの Impl::db_generation。消した節がまだこの走査に届くかを決める。
  std::uint64_t generation = 0;
  // candidates の次の添字。節の走査では ClauseWalk::hint、AtomGen ではオフセット、Capture では元の流れ、DebugBox では箱の番号。
  std::size_t next = 0;
  std::unique_ptr<EntryAux> aux;

  [[nodiscard]] EntryAux& ensure_aux(Heap& heap) {
    if (!aux) aux = std::make_unique<EntryAux>(heap);
    return *aux;
  }
};
static_assert(sizeof(Entry) <= 160);

[[nodiscard]] inline IndexKey entry_key(const Entry& entry) noexcept {
  return IndexKey{entry.key_value, entry.key_arity, entry.key_kind};
}

inline void set_entry_key(Entry& entry, const IndexKey& key) noexcept {
  entry.key_value = key.value;
  entry.key_arity = key.arity;
  entry.key_kind = key.kind;
}

// Pick::Native の残りの候補があるか。aux が無ければ 2 本の静的 span だけを直に見る（ADR 0032）。
[[nodiscard]] inline bool native_has_more(const Entry& entry) noexcept {
  if (!entry.aux) return !entry.native_states.empty() || !entry.native_other.empty();
  return (!entry.native_states.empty() || !entry.native_other.empty() ||
          entry.next < entry.aux->candidates.size()) &&
         !(entry.aux->soft_id != 0 && entry.aux->cond_ok);
}

// Native は extras に載せない。語 1 の第 63 ビットが立った制御枠で、ヒープに関数と節の変数を持つ（ADR 0009）。
// DebugExit はデバッガの箱の出口（ADR 0028）。trim_to が番兵の添字、soft_id が箱の番号、cont が元の継続。
// CollectEmit は findall/bagof/setof の確定した解グループに対応する証明木を親へ接合する（ADR 0033）。
enum class Ctrl {
  Interpret, Commit, SoftCommit, NegDone, OnceDone, CatchExit, Native, Collect, CollectEmit, CaptureExit, CleanupExit,
  CleanupRunExit, DebugExit
};

struct Extra {
  Ctrl ctrl = Ctrl::Interpret;
  GoalRef goal;
  GoalRef then;
  EnvRef env;
  std::uint64_t cont = kNoFrame;
  std::size_t cut = 0;
  // Commit と CatchExit では切り詰める高さ。SoftCommit では else の Entry の位置で、条件が動く間は変わらない
  // （条件のカットは else より上だけを切る）。スタックをなめて soft_id を探さずに済む（ADR 0011 の改訂 3）。
  std::size_t trim_to = 0;
  std::uint64_t soft_id = 0;
  std::uint32_t module = 0;
};

}  // namespace mosa
