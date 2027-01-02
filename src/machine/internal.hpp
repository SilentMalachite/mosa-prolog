#pragma once

// 機械の非公開状態。ゴール枠の語 0 が 0 のときは制御枠で、述語枠ではない。

#include "mosa/ir.hpp"
#include "mosa/machine.hpp"
#include "mosa/messages.hpp"
#include "mosa/reader.hpp"
#include "mosa/runtime.hpp"
#include "mosa/unify.hpp"

#include "../module/module.hpp"
#include "builtin_table.hpp"
#include "clause_index.hpp"
#include "clause_list.hpp"
#include "debug_state.hpp"
#include "frames.hpp"
#include "gc.hpp"
#include "pred_table.hpp"
#include "state_alloc.hpp"
#include "stream_state.hpp"
#include "trace_observer.hpp"
#include "translation_log.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mosa {

class LoadSnapshots;

}  // namespace mosa

namespace mosa::rt {

// 呼び先の番号ごとの表。proc と unit は呼び先がそのモジュールで付いているときだけ入る。
// prefers_heap は呼び先が常に選択点を積むため、レジスタ渡し→即 Spill を避けて最初からヒープ枠で呼ぶ目印。
struct NativeCall {
  std::uint32_t module = 0;
  std::uint32_t name = 0;
  std::uint16_t arity = 0;
  bool prefers_heap = false;
  NativeProc proc = nullptr;
  const UnitState* unit = nullptr;
};

// 判別引数の高速振り分け表の1スロット（ADR 0009 改訂、ADR 0032）。空きスロットは key.kind == KeyKind::Any。
struct DispatchSlot {
  IndexKey key;
  std::span<const std::uint32_t> states;
};

struct NativeDispatch {
  std::vector<DispatchSlot> slots;
  std::size_t mask = 0;
};

// Machine ごとの単位の表。番号は単位の中だけで振るので、単位の添字 slot と要素番地で O(1) 解決する。
// packed_slot は resume_frame の語 1 にそのまま OR できるシフト済みスロット値（kNativeUnitUnknown 含む）。
struct UnitState {
  const UnitTag* tag = nullptr;
  const NativeUnit* bundled = nullptr;  // プロセス一覧が所有する不変の同梱単位だけを識別する。
  std::size_t slot = 0;
  std::uint64_t packed_slot = std::uint64_t{kNativeUnitUnknown} << kNativeUnitShift;
  std::vector<std::uint32_t> atoms;
  std::vector<NativeCall> calls;
  std::vector<PredKey> entries;
  std::vector<NativeDispatch> dispatches;
};

}  // namespace mosa::rt

namespace mosa {

struct ExportedTerm {
  // Big は integer が符号（負なら 1）で、kids が絶対値の語を下位から持つ Int の節点（ADR 0025 の持ち方）。
  enum class Kind { Var, Atom, Int, Float, List, Str, Share, Big };
  struct Node {
    Kind kind = Kind::Atom;
    std::uint32_t atom = 0;
    std::uint16_t arity = 0;
    std::int64_t integer = 0;
    double floating = 0;
    int share = -1;
    std::vector<int> kids;
  };
  std::vector<Node> nodes;
  int root = -1;
};

// 写したゴールの変数の名前。node は ExportedTerm::nodes の添字で、取り込んだその節点を答えの束縛にする。
struct ExportedName {
  std::string name;
  int node = -1;
};

// カットで外した setup_call_cleanup/3 の後始末。run_loop が次の歩みの前に動かす（ADR 0016）。
struct PendingCleanup {
  Cell goal{};
  std::uint32_t module = 0;
};

// nb_setval/2 の値（レビュー M11）。words は Heap::held に足した語数で、置き換えるときに返す。
struct GlobalValue {
  ExportedTerm value;
  std::size_t words = 0;
};


struct LgtIo;

// cleanup の ^^ はクエリの中で走る。Skip のときは利用者手続きのままにする。
enum class SuiteSuper { Skip, Ok, No };

// 直前に数えた要素数（再計上点の間は push_frame がピークを保持し、GC・問い合わせ破棄・上限判定等で現在の長さへ数え直す）。
// 容量は倍々に伸びるため、未使用分を含めると上限に達する位置が大きくずれる。
struct CountedVectors {
  std::size_t stack = 0;
  std::size_t extras = 0;
  std::size_t scan_log = 0;
  std::size_t words = 0;
};

// run_parked が脇に置いた stack と scan_log（レビュー M19）。指す先は run_parked の SavedExec で、戻すまで
// 伸び縮みしない。
struct ParkedScans {
  std::vector<Entry>* stack = nullptr;
  std::vector<ScanRecord>* scan_log = nullptr;
};

// ADR 0022。SharedMemo の置き場の 1 つ。stamp が memo の番号と同じときだけ cell が生きている。
struct SharedEntry {
  Cell cell;
  std::uint64_t stamp = 0;
};

struct Machine::Impl {
  AtomTable atoms;
  BuiltinTable builtins;
  Heap heap;
  OperatorTable operators;
  // library(...) を読む間に退けた利用者の表。外側の読み込みのものが先（ADR 0006 の改訂 1）。user の op/3 は
  // operators と同じくここへも入るので、読み終えて戻した表に、ISO の既定と同じ値への変更も衝突も正しく残る。
  std::vector<OperatorTable> set_aside_ops;
  std::uint64_t effect_clock = 0;
  // 0 が stdin、1 が stdout、2 が stderr。読み書きそのものは get と put が行う。
  StreamTable streams;
  // portray/1 実行中に親の Printer::out_ が保持している書き出し途中バイト数（Wave 3 再レビュー）。
  std::size_t active_write_bytes = 0;
  std::size_t current_in = 0;
  std::size_t current_out = 1;
  Trail trail;
  PredicateTable predicates;
  // 最後に振った Predicate::serial。
  std::size_t pred_serial = 0;
  // 節を足すたびと消すたびに 1 つ進める（ADR 0015）。走査はこの値を世代として持ち、それより後の変更を見ない。
  // 64 ビットなので、変更をいくつ重ねてもあふれず、kAlive にも届かない。
  std::uint64_t db_generation = 0;
  std::vector<Module> modules;
  std::uint32_t user_module = 0;
  std::uint32_t system_module = 0;
  // 読んでいるテキストの節が入るモジュール。module/2 が切り替え、そのファイルを読み終えると戻す。
  std::uint32_t load_module = 0;
  // 読み込みが失敗したときは戻す。成功した宣言は次のテキストへ残す。
  std::vector<SharedPred> declared;
  // 正規化したパス。ensure_loaded/1 は、ここにあるファイルを読み直さない。
  // include と consult は読み直す。節を戻す失敗では、この一覧も戻す。
  std::vector<std::string> prepared;
  // 述語の持ち主になったファイルの正規化したパス（ADR 0020）。Predicate::source_file が添字に 1 を足して指す。
  // 足すだけで消さないので、添字は変わらない。
  std::vector<std::string> source_files;
  // 今テキストを読んでいるファイル（Predicate::source_file と同じ数え方）。include したテキストは読んだファイルの分。
  std::uint32_t load_owner = 0;
  // 初期化の例外で節を残す。入れ子の consult がこれで失敗したとき、親は節を戻さない。
  bool load_kept = false;
  // 動いている一番内側の読み込みの写し（ADR 0017）。入れ子の読み込みは、成功したら自分の写しを親へ渡す。
  LoadSnapshots* load_snapshots = nullptr;
  std::vector<Entry> stack;
  std::vector<Extra> extras;
  // 上に選択点を残したまま抜けた（無効にした）Catch。選択点ごとに有効な Catch を写すと、同時に生きている
  // 選択点の数の 2 乗になる（ADR 0011 の改訂 3）。
  std::vector<CatchRecord> catch_log;
  // 消した節にまだ届く走査を探すとき、スタック全体でなく開いた節の走査だけを見る（レビュー M3）。retract の枠は
  // 消した節を試さないので載せない。載せると、選択点を残す retract の N 回が N の 2 乗になる。
  std::vector<ScanRecord> scan_log;
  // scan_log を走査している間は真（ScanLogWalk）。Heap::recount_state() が走査中の要素を刈り込まないようにする。
  bool scan_log_walking = false;
  // 上の 3 つのベクタを Heap::state に数えたときの値（ADR 0010 の改訂 3）。
  CountedVectors counted_vectors;
  // consult の指示と初期化のゴールが脇に置いた外のスタック。古い順。外の走査もまだ開いているので、消した節に
  // 届く走査と、読み込みが置き換える述語の選択点を探すときに数える（レビュー M19）。
  std::vector<ParkedScans> parked;
  std::uint64_t ip = kNoFrame;
  bool failed = false;
  bool exception = false;
  // catch が評価の途中で例外を消しても、呼び出し元がヒープを読み続けないようにする。
  bool eval_abort = false;
  // 式の評価の間だけ Big の値を置く（ADR 0025）。arith の Num は添字を持ち、入口を出るときに空にする（arith_internal.hpp）。
  std::vector<BigInt> eval_bigs;
  // eval_bigs の語数。ヒープの外の実行状態も上限に数える（ADR 0010 の改訂 2、タスク 6 のレビュー Important 1）。
  std::size_t eval_big_words = 0;
  // launch_var の中から launch_var に入った段数（レビュー M13）。深くなれば call/1 の枠にして run_loop に回す。
  int var_depth = 0;
  Cell ball{};
  bool halt_now = false;
  // デバッガの a（ADR 0028）。run_loop が halt_now の次に見る。消すのは drop_run（HaltSetAside は読む間だけ退ける）。
  bool abort_now = false;
  bool halt_pending = false;
  int halt_code = 0;
  std::string diagnostic;
  // ゴールの読み込みの失敗の診断の書き先（フェーズ12の問い 1 の A）。セッションは自分の標準エラーへ向け、空なら std::cerr。
  std::function<void(std::string_view)> load_report;
  // ゴールがその場で書いた最後の診断。問い合わせが失敗したとき、トップレベルが同じ行をもう一度書かないために覚える。
  std::string reported_diagnostic;
  bool syntax_diag = false;
  std::size_t diag_line = 1;
  std::size_t diag_column = 1;
  std::vector<Binding> bindings;
  // nb_setval/2 の値を鍵のアトムで引く。ヒープは後戻りで巻き戻るので、findall の答えと同じく外に写して持つ。
  std::unordered_map<std::uint32_t, GlobalValue> globals;
  // GC の根。歩みの途中のカットが積み、run_loop の次の回の初めに空にするので、歩みの境ではいつも空である。
  std::vector<PendingCleanup> pending_cleanups;
  // TraceObserver 有効時に積まれた Pick::CleanupRun の位置と effect_id（ADR 0033）。O(1) 判定と遅延剪定に使う。
  std::vector<CatchRecord> cleanup_scopes;
  std::uint64_t next_soft = 1;
  DoubleQuotes quotes = DoubleQuotes::Codes;
  // unknown=fail のときだけ真。warning は未決 10 で受け付けない。
  bool unknown_fail = false;
  // invalid_utf8=replace のときだけ真。既定の error は壊れた並びを進めてから representation_error を出す。
  bool utf8_replace = false;
  bool float_overflow_error = true;
  bool float_zero_div_error = true;
  bool float_undefined_error = true;
  // 旗 debug。デバッグの入り切りで、デバッガのほかの状態は debug に持つ（ADR 0028）。既定は off。
  bool debug_on = false;
  DebugState debug;
  // 旗 japanese_punctuation。Reader::set_fullwidth で字句解析に渡す。既定は false。
  bool japanese_punct = false;
  // 旗 message_language。文面のカタログを選ぶ（ADR 0007）。
  MessageLanguage message_lang = default_message_language();
  // 旗 argv。プログラムに渡す引数（mosa では -- より後ろ）。読み取り専用で、起動前に一度だけ決まる。
  std::vector<std::string> program_argv;
  // initialization(G, main) で決まったゴールの写し。読み込み後にヒープを切るので、ヒープの外に写して持つ。字面で持つと、
  // 後の op/3 や旗の下で読み直して別の項になる（レビュー L23）。
  std::optional<ExportedTerm> main_goal;
  // 文面を作るためだけのマシン。自分の診断を文面にしに行くと、また新しいマシンを作り続ける。
  bool render_only = false;
  // mosa-mcp 向けのオプトイン制御（ADR 0033）。既定値は通常実行と同じ振る舞い。
  std::uint64_t step_limit = 0;
  std::uint64_t step_count = 0;
  bool step_limit_hit = false;
  std::ostream* std_out = nullptr;
  std::ostream* std_err = nullptr;
  bool disable_stdin = false;
  bool sandbox_no_open = false;
  bool sandbox_no_file_load = false;
  std::vector<std::filesystem::path> allowed_read_dirs;
  TraceObserver* trace_observer = nullptr;
  CharConv char_conv;
  // 前のテストのバイナリ出力を閉じる。空のままだと現在の出力がテキストに戻らない。
  SuiteSuper (*suite_super)(Machine& machine, const LgtIo& io, Cell goal) = nullptr;
  const LgtIo* suite_io = nullptr;
  Machine* suite_self = nullptr;
  // ADR 0009・ADR 0031。要素番地が不変な単位の表、slot -> UnitState* の 1 段直引き配列、
  // 次の step が呼ぶ生成関数とその単位、呼び出しとやり直しのカット境界、再利用する Regs ブロック。
  std::deque<rt::UnitState> native_units;
  std::vector<const rt::UnitState*> native_unit_ptrs;
  rt::NativeProc native_next = nullptr;
  const rt::UnitState* native_next_unit = nullptr;
  PredKey native_next_pred{};
  PredKey native_pred{};
  std::size_t native_cut = 0;
  std::uint16_t native_arity = 0;
  bool native_reg_active = false;
  std::uint32_t native_name = 0;
  std::uint32_t native_module = 0;
  std::uint64_t native_cont = kNoFrame;
  rt::Regs native_regs{};
  TranslationLog* translation = nullptr;
  // mosac の translate_program だけが入れる。プログラム自身の読み込みの後にあったモジュール（実行ファイルが起動時に読む物）。
  // 生成コードが M:G をその場で結ぶのは、この M だけ（emit_body.cpp の qualified_goal）。nullopt（--diff の translate_one
  // など、プログラムの後に何も読まない翻訳）なら、読み込み済みのモジュールすべて。
  std::optional<std::vector<std::uint32_t>> startup_modules;
  // mosatest の test/3 の横取り（suite.cpp）。読み込み器が項を節にする前に呼び、真を返した項は節にしない。
  // 指示はこの読み込みの中で順に 1 回ずつ動くので、:- true, op(...) の op も後の項の読みに効き、include した
  // ファイルのゴールも 1 回だけ、前の節がそろった所で動く。origin は読んでいるファイルで、include の先は別の値。
  std::function<bool(const ReadTerm& read, std::string_view origin)> term_hook;
  std::vector<EmbeddedSource> embedded;
  // 親ファイルの無いゴール（use_module(library(N)) 等）や親リンク未一致時に引くマシン単位のリンク。
  std::vector<SourceLink> embedded_links;
  // 実行ファイルの起動の読み込みがヒープの上限で止まった。rt::finish は mosa の consult と同じ 2 で終わる。
  bool load_heap_limit = false;
  // ADR 0010 の GC。gc_capacity は柔らかい容量 C、gc_threshold は安全点で GC を始める heap.size()。
  // 普段は閾値 = C で、上限の近くだけ C より上に置く（init_gc と collect_garbage の方針）。
  GcStats gc_stats;
  std::vector<RootVisit> gc_roots;
  std::size_t gc_capacity = 0;
  // GcVisitor の訪問ごとに 1 つ進める。EnvCells::gc_pass と比べ、共有の env を 2 度訪ねない。
  std::uint64_t gc_pass = 0;
  std::size_t gc_threshold = 0;
  // 安全点の速い道の比較に使う値。通常は gc_threshold と同じで、stress 中は 0（毎回 gc_safe_point に入る）。
  std::size_t gc_trigger = 0;
  // 前の GC の後に生きていた語（バックトラックで縮めば、決め直しのときに今のヒープの大きさまで下げる）と、
  // 閾値を決めたときの Heap::held()（ADR 0010 の改訂 2）。持つ語が変われば安全点が閾値を決め直す。
  std::size_t gc_last_live = 0;
  std::size_t gc_tuned_held = 0;
  // C が天井にあるとき、閾値で始めた GC のうち空きを生まなかったものの連続回数（ADR 0010 の改訂 B）。
  // 書くのは gc.cpp の安全点（judge_collection）と reset_gc_judgement（問い合わせ・consult・load_program・install_unit の始まり）だけ。
  std::size_t gc_unproductive = 0;
  // 前に判定した GC の時点の gc_stats.freed_words と gc_state_freed の和。判定はその後に空いた語（ストレスや
  // garbage_collect/0 の GC の分も含む）で行うので、ストレスの GC が先に回収しても止まるかは変わらない。
  // 書く場所は gc_unproductive と同じ。
  std::uint64_t gc_judged_freed = 0;
  // GC が空けた状態の語の累計（ADR 0010 の改訂 3）。書くのは collect_garbage だけ。
  std::uint64_t gc_state_freed = 0;
  // MOSA_GC_STRESS=N。N 回の安全点ごとに GC する。0 は無効。
  std::size_t gc_stress = 0;
  std::size_t gc_ticks = 0;
  // ADR 0022。SharedMemo が組んだ共有の項を、表の添字の所に置く。番号がその memo のものだけが生きている。memo ごとに
  // 番号を進めるので、消さずに使い回し、組むたびに確保しない（M30 の Codex 敵対的レビュー 5 回目）。セルと番号を並べて
  // 置くのは、鎖になった共有の項を組む 1 段ごとに 1 か所だけ読むため。GC は安全点でしか走らず、memo はその前に終わる
  // ので根にしない。
  std::vector<SharedEntry> shared_entries;
  std::uint64_t shared_stamp = 0;
  bool trace_gc = false;
  // trace_gc の行の型と、それを作ったときの言語（gc.cpp の trace_form）。旗で言語が変われば作り直す。
  std::optional<std::string> gc_trace_form;
  MessageLanguage gc_trace_form_lang = MessageLanguage::En;
  // statistics(runtime/walltime, [合計, 前回からの差]) の「前回」。マシンごとに持つ。
  std::chrono::steady_clock::time_point started_at = std::chrono::steady_clock::now();
  std::int64_t last_runtime_ms = 0;
  std::int64_t last_walltime_ms = 0;
  // ADR 0031。固定引数レジスタ（128 B）は gc_trigger 等のホット領域から離して置く。
  std::array<Cell, rt::kMaxRegArgs> native_args{};

  explicit Impl(std::size_t limit) : heap(atoms, limit), operators(OperatorTable::iso_core()) {
    // Heap::data() と Impl メンバの番地は構築後に不変のため、native_regs の固定ポインタをここで 1 度だけ結ぶ。
    native_regs = rt::Regs{heap.data(), nullptr, nullptr, 0, native_args.data(), &native_cont, &native_module};
    install_modules(*this);
    init_builtins(*this);
    init_gc(*this);
  }
};

using Impl = Machine::Impl;

// scan_log（と脇に置いたログ）を走査する間、Heap::recount_state() からの prune_scan_log を止める（ADR 0032）。
// 走査中に単一化や比較を呼ぶ道は今は無いが、将来入っても反復子や添字を壊さないように契約を型で守る。
class ScanLogWalk {
 public:
  explicit ScanLogWalk(Impl& machine) : machine_(machine), outer_(machine.scan_log_walking) {
    machine.scan_log_walking = true;
  }
  ~ScanLogWalk() { machine_.scan_log_walking = outer_; }
  ScanLogWalk(const ScanLogWalk&) = delete;
  ScanLogWalk& operator=(const ScanLogWalk&) = delete;

 private:
  Impl& machine_;
  bool outer_;
};

// ADR 0010 の改訂 5。長さが変わらなければ、保持語数の検査でも数え直す必要はない。
void recount_vectors(Impl& machine);
inline void count_vectors(Impl& machine) {
  const CountedVectors& counted = machine.counted_vectors;
  if (machine.stack.size() != counted.stack || machine.extras.size() != counted.extras ||
      machine.scan_log.size() != counted.scan_log) {
    recount_vectors(machine);
  }
}
// GC の後。大きさの 4 倍を超えた容量を返し、容量を保持するベクタも今の長さで数える。
void give_back_vectors(Impl& machine);
// extras に積み、それを指す 4 語の制御枠をヒープに作って返す。
[[nodiscard]] std::uint64_t push_extra(Impl& machine, Extra extra);

struct Goal {
  std::uint64_t at = 0;
  std::uint32_t name = 0;
  std::uint16_t arity = 0;
  std::uint32_t module = 0;
  std::size_t cut = 0;
  std::uint64_t cont = kNoFrame;

  [[nodiscard]] Cell arg(const Impl& machine, std::size_t index) const {
    return Cell{machine.heap.word_at(at + kFrameHead + index)};
  }
};

// IR のスロットの番号（ADR 0021）。2^32 個目の env はそれだけで 32 GiB になるので、ヒープの上限と同じに止める。
[[nodiscard]] inline std::uint32_t slot_number(std::size_t index) {
  if (index > std::numeric_limits<std::uint32_t>::max()) throw ResourceLimit("heap_limit");
  return static_cast<std::uint32_t>(index);
}

struct Compiled {
  GoalRef term;
  EnvRef env;
  // 制御構造が巡回するゴール（Build::cyclic）。呼び手は raise_cyclic_goal で何も動かす前に誤りにする。
  bool cyclic = false;
};

// 読み込み中の診断の文面（ADR 0007）。読み込んでいるマシンでは問い合わせを動かせないので、新しいマシンで作る。
[[nodiscard]] std::string message_text(const Impl& machine, std::string_view key,
                                       std::initializer_list<std::string_view> args = {});

// ヒープが上限に達したときの文面。上限は MiB で添える（ADR 0010）。
[[nodiscard]] std::string heap_limit_text(const Impl& machine);

[[nodiscard]] Impl& engine_impl(Machine& machine);
[[nodiscard]] const Impl& engine_impl(const Machine& machine);
// -g が補う改行と終止符には char_conversion を適用しない。境界は元の入力のバイト数。
[[nodiscard]] Stop query_text(Machine& machine, std::string_view goal_text, std::size_t conversion_end);
// Machine::query と同じだが、字面を char_conversion なしで読む。Mosa が書いたゴールの字面を読み直すときに使う
// （レビュー L17）。利用者が打った字面は Machine::query で読む。
[[nodiscard]] Stop query_written(Machine& machine, std::string_view goal_text);
// export_term で写したゴールを戻して問い合わせる。字面を読まない（レビュー L23）。
[[nodiscard]] Stop query_exported(Machine& machine, const ExportedTerm& goal);
// 上と同じで、names の変数を答えの束縛にする。字面に書けない値を差し込むテストの入口（query_with_bigs）が使う。
[[nodiscard]] Stop query_exported(Machine& machine, const ExportedTerm& goal, std::span<const ExportedName> names);

// 組み込みの call/N の N の上限。call/9 からは利用者が定義できる。builtin_dispatch.cpp の組み込みの表と、巡回を見る
// compile.cpp の wrapped_goal が同じ値を使う。
inline constexpr std::uint16_t kCallArityMax = 8;
static_assert(kBuiltinArityCap == kCallArityMax + 1);

// 巡回の検査と mosac の先行翻訳で同じ引数を辿る。'$not' と '$once' は制御構文が積む別名（ADR 0028）。
[[nodiscard]] constexpr bool wraps_first_goal(std::string_view name, std::size_t arity) {
  if (name == "call") return arity >= 1 && arity <= kCallArityMax;
  return arity == 1 && (name == "\\+" || name == "$not" || name == "once" || name == "$once");
}

[[nodiscard]] Compiled compile_goal(Heap& heap, Cell cell);
// if/3 が動かす (C *-> T ; E) を訳す。args は動いている if/3 の引数を deref したもので、同じ 3 つの引数の if/3 に
// 出会えば、その if/3 に戻る巡回とする（iso-notes 7.3.3、2026-11-17 の持ち主の決定 A）。Goal は元の項を持たないので
// 引数で見分ける。巡回しない項では、その if/3 は自分の引数の中にあり、同じ引数を持つことはできない。引数が同じ別の
// セルの if/3 は == でも同じ項なので、巡回の上に無いセルでも同じ if/3 とする（2026-11-17 の敵対的レビューの A1）。
[[nodiscard]] Compiled compile_if_goal(Heap& heap, Cell cell, const std::array<Cell, 3>& args);
// 制御構造が巡回するゴールなら、name/arity の文脈で resource_error(cyclic_term) を投げて真（iso-notes 7.3.3、
// 2026-11-17 の持ち主の決定 A）。compile_goal と呼べるかの検査（body_callable、7.8.3.3 とレビュー M16）の後、何も
// 動かす前に呼ぶ。呼ばない呼び手でも、戻り辺の葉が動くと
// 変数ゴール（launch_var）がここを通るので、巡回は回り続けずに誤りになる。
[[nodiscard]] bool raise_cyclic_goal(Impl& machine, const Compiled& compiled, std::uint32_t name, std::uint16_t arity);
// 次の読み込みが同時に開ける 64 を超えるなら、診断を書いて真を返す（定義は load.cpp、iso-notes 7.1、レビュー R-N02）。
[[nodiscard]] bool next_load_too_deep(Impl& machine);
[[nodiscard]] bool compile_clause(Heap& heap, Cell cell, Clause& clause, std::span<const VarName> names = {});
// ADR 0022（レビュー M30）。asserta/1 と assertz/1 の節。繰り返す部分項を Clause::shared にし、組む IR は
// compile_goal と同じくヒープの上限で止める（ResourceLimit）。
[[nodiscard]] bool compile_asserted(Heap& heap, Cell cell, Clause& clause);
// compile_asserted が集めた共有の項の表。terms[i] のスロットは base + i。共有の項が無ければ空のポインタ。
[[nodiscard]] std::shared_ptr<const SharedTable> make_shared_table(std::vector<SharedTerm> terms, std::uint32_t base);
// 訳す間の共有の項の仮のスロット。i 番目は kProvisionalShared - i で、変数のスロットとは重ならない。
inline constexpr std::uint32_t kProvisionalShared = UINT32_MAX - 1;
// 訳し終えた頭・本体・共有の項の仮のスロットを base + i に付け直す。
void renumber_shared(IrTerm& head, IrTerm& body, std::vector<SharedTerm>& terms, std::uint32_t base);
[[nodiscard]] bool is_directive(const Heap& heap, Cell cell);

void launch(Impl& machine, GoalRef goal, std::uint64_t cont, std::size_t cut, const EnvRef& env,
            std::uint32_t module);
// launch の繰り返しの 1 歩。制御構造の枠を積み、次に動かす最初の下位ゴールとその継続とカットの高さを返す。
// launch を呼ばないので、入れ子が深くても C++ の呼び出しは積まない（ADR 0011 の改訂 3）。
struct LaunchNext {
  GoalRef goal;
  std::uint64_t cont = kNoFrame;
  std::size_t cut = 0;
};
[[nodiscard]] LaunchNext open_or(Impl& machine, const GoalRef& goal, std::uint64_t cont, std::size_t cut,
                                 const EnvRef& env, std::uint32_t module);
[[nodiscard]] LaunchNext open_if_then(Impl& machine, const GoalRef& goal, std::uint64_t cont, std::size_t cut,
                                      const EnvRef& env, std::uint32_t module);
[[nodiscard]] LaunchNext open_soft(Impl& machine, const GoalRef& goal, std::uint64_t cont, std::size_t cut,
                                   const EnvRef& env, std::uint32_t module);
void trim_stack(Impl& machine, std::size_t boundary);
// 定義は clause_store.cpp。Predicate::clauses を書くのはここだけで、番号・first_id・next_id・live をここで保つ
// （ADR 0015）。append と prepend は新しい番号を振り、born を節の世代にする。replace は渡された番号と世代を残し、
// 範囲をそれが入るまで広げる。
void append_clause(Predicate& predicate, Clause clause, std::uint64_t born);
void prepend_clause(Predicate& predicate, Clause clause, std::uint64_t born);
void replace_clauses(Predicate& predicate, ClauseList clauses);
void erase_clause_id(Predicate& predicate, std::size_t id);
// held[位置] が偽の死んだ節を一度に消し、残した死んだ節の数を dead_since と held_dead に、それに届いた一番下の枠
// holder を held_by に置く。消した節があれば索引を捨てる。held は節の数だけ要る。
void sweep_clauses(Predicate& predicate, const std::vector<bool>& held, ScanRecord holder);
// 番号の節の位置。無い番号は nullopt。
[[nodiscard]] std::optional<std::size_t> clause_position(const Predicate& predicate, std::size_t id);
// 番号が id 以上の最初の節の位置。無ければ clauses.size()。
[[nodiscard]] std::size_t clause_from(const Predicate& predicate, std::size_t id);
[[nodiscard]] std::size_t live_count(const Predicate& predicate);
void reset_at_end(const Impl& machine, Stream& stream);
// 流れのバイト予算管理・回収・復元と読み足し（定義は stream_budget.cpp、BUG-11A）。
struct StagedWriter {
  std::size_t index = 0;
  std::string full;
  std::size_t restored_prefix = 0;
};
[[nodiscard]] std::size_t stream_bytes_used(const Impl& machine);
[[nodiscard]] std::size_t stream_byte_budget(const Impl& machine);
[[nodiscard]] std::size_t stream_append_self_budget(const Impl& machine, const Stream& stream);
[[nodiscard]] std::size_t stream_potential_write_budget(const Impl& machine, const Stream& target);
std::size_t reclaim_flushed_streams(Impl& machine, const Stream* skip_stream = nullptr,
                                    const FileIdentity* skip_file = nullptr);
void ensure_stream_budget(Impl& machine, std::size_t needed, const Stream* skip_stream = nullptr,
                          const FileIdentity* skip_file = nullptr);
void ensure_append_budget(Impl& machine, Stream& stream, std::size_t needed);
[[nodiscard]] bool restore_flushed_prefix(Impl& machine, Stream& stream);
[[nodiscard]] bool stage_reclaimed_writers(Impl& machine, std::size_t exclude_index, const FileIdentity& target,
                                           bool skip_pure_append_peers, std::vector<StagedWriter>& staged,
                                           std::size_t& staged_bytes);
void commit_staged_writers(Impl& machine, std::vector<StagedWriter>& staged) noexcept;
// 流れの bytes へ続きを読み足す（予算は呼ぶたびに全体から数え、足りなければフラッシュ済み先頭を回収する）。
enum class PullStatus { More, Eof, Error };
PullStatus pull_stream(Impl& machine, Stream& stream);
// bytes[index] から始まる壊れた UTF-8 の並びのうち、1 つの誤り（U+FFFD 1 つ）にするバイト数。範囲の外なら 0（chars.cpp）。
[[nodiscard]] std::size_t ill_formed_width(std::string_view bytes, std::size_t index);
// get_char が bytes[index] から 1 文字として進めるバイト数。index が範囲の外なら 0（定義は chars.cpp）。
[[nodiscard]] std::size_t text_char_width(std::string_view bytes, std::size_t index);
// bytes[index] の字が末尾で切れていて、続きを足さないと幅が決まらないか（定義は chars.cpp）。
[[nodiscard]] bool text_needs_more(std::string_view bytes, std::size_t index);
// 開いた走査が届かない死んだ節を一度に消す（定義は database.cpp、ADR 0015）。述語は消さない。
void sweep_dead(Impl& machine, Predicate& predicate);
// 生きた節を全部消す（abolish と、読み込みが述語を置き換えるとき）。開いた走査がまだ試す節は死んだ節で残す。
void retire_clauses(Impl& machine, Predicate& predicate);
// 読み直しが古い述語をまとめて消す（定義は database.cpp、ADR 0020）。静的な述語も消す。metas は、この読み込みの
// テキストが meta_predicate と宣言した鍵（名前の順）で、その宣言はモジュールの保留の表へ移して残す。
void abolish_stale(Impl& machine, const std::vector<PredKey>& keys, const std::vector<PredKey>& metas);
// 読み直しが述語を残し、世代 generation までに足した生きた節だけを消す（定義は database.cpp、ADR 0020）。
void retire_older(Impl& machine, const std::vector<PredKey>& keys, std::uint64_t generation);
// 静的な述語に残った死んだ節のうち、開いた走査がもう届かないものを消す（enter_user が呼ぶ）。
void purge_static(Impl& machine, Predicate& predicate);
[[nodiscard]] bool declared_only(const Impl& machine, std::uint32_t module, std::uint32_t name, std::uint16_t arity);
[[nodiscard]] Cell materialize(Impl& machine, const IrTerm& term, const std::vector<Cell>& env);
// ADR 0022。1 つの頭か 1 つのゴールを組む間に組んだ共有の項（terms の添字からセル）。置き場は機械の shared_entries で、
// 自分の番号の付いたものだけを見るので、memo を作るのも捨てるのも確保しない。
struct SharedMemo {
  SharedMemo(Impl& machine, const SharedTable& shared)
      : table(shared), entries(machine.shared_entries), stamp(++machine.shared_stamp) {
    if (entries.size() < table.terms.size()) entries.resize(table.terms.size());
  }
  const SharedTable& table;
  std::vector<SharedEntry>& entries;
  std::uint64_t stamp;

};
// shared の共有の項のスロットは、この呼び出しの中で最初に読むときに 1 度だけ組む。shared が空なら上と同じ。
[[nodiscard]] Cell materialize(Impl& machine, const IrTerm& term, const std::vector<Cell>& env,
                               const SharedTable* shared);
[[nodiscard]] Cell materialize(Impl& machine, const IrTerm& term, const std::vector<Cell>& env, SharedMemo& memo);
// 節に入るときの env。変数のスロットごとに新しい変数を作る。共有の項は env に置かない。
[[nodiscard]] std::vector<Cell> clause_env(Impl& machine, const Clause& clause);
// 述語を呼ぶゴール（制御構造でも変数でもない）。env を残さないので、共有の env を作らずに枠にできる。
[[nodiscard]] bool is_call_leaf(IrTag tag);
// embody_leaf が動的確保なしでスタック上に並べる引数の上限。超えたゴールだけ std::vector に逃がす。
inline constexpr std::size_t kInlineGoalArgs = 16;
static_assert(rt::kMaxRegArgs == kInlineGoalArgs);
static_assert(rt::kRegFrame != kNoFrame);
[[nodiscard]] std::uint64_t embody_leaf(Impl& machine, const IrTerm& goal, std::uint64_t cont, std::size_t cut,
                                        const std::vector<Cell>& cells, std::uint32_t module,
                                        const SharedTable* shared = nullptr);
[[nodiscard]] std::uint64_t embody(Impl& machine, const GoalRef& goal, std::uint64_t cont, std::size_t cut,
                                   const EnvRef& env, std::uint32_t module);
[[nodiscard]] std::uint64_t write_goal_frame(Impl& machine, std::uint32_t atom, std::uint32_t module, std::size_t cut,
                                             std::uint64_t cont, std::span<const Cell> args);
[[nodiscard]] Goal read_goal(const Impl& machine, std::uint64_t at);
[[nodiscard]] bool do_unify(Impl& machine, Cell left, Cell right);
// 成功したとき、束縛した REF を bound の後ろに足す。
[[nodiscard]] bool do_unify(Impl& machine, Cell left, Cell right, std::vector<Cell>& bound);
// floor より前の REF を候補ごとに戻す。節の匿名は外側の選択点より新しい。
[[nodiscard]] bool unify_visible(Impl& machine, std::size_t floor, Cell left, Cell right);
void enter_clause(Impl& machine, const Predicate& predicate, std::size_t index, std::uint64_t goal, std::size_t cut);
// 死んだ節を持たない静的述語（native_eligible を通過した述語）がどの実引数でも常に選択点を積むか（ADR 0031, 0032）。
[[nodiscard]] bool always_pushes_choice(const Predicate& predicate);
[[nodiscard]] std::uint64_t spill_native_regs(Impl& machine, std::size_t cut);
inline void clear_native_call(Impl& machine) {
  machine.native_next = nullptr;
  machine.native_next_unit = nullptr;
  machine.native_next_pred = PredKey{};
  machine.native_reg_active = false;
  machine.native_regs.tail_budget = 0;
  machine.native_regs.tail_loop = false;
}
// Impl::native_regs の可変語だけを更新して返す（ローカル 64B 構築と外部関数呼び出しを避ける）。
inline rt::Regs& prepare_native_regs(Impl& machine, const rt::UnitState* unit, std::size_t cut) {
  rt::Regs& regs = machine.native_regs;
  regs.atoms = unit == nullptr ? nullptr : unit->atoms.data();
  regs.unit = unit;
  regs.cut = cut;
  regs.tail_budget = 0;
  regs.tail_loop = false;
  return regs;
}
void restore_state(Impl& machine, std::size_t heap_mark, std::size_t trail_mark, std::size_t extras_mark);
void shrink_extras_slow(Impl& machine, std::size_t mark);
inline void shrink_extras(Impl& machine, std::size_t mark) {
  if (machine.extras.size() > mark) shrink_extras_slow(machine, mark);
}

struct OpName {
  Cell cell;
  std::string text;
};

// op/3 と公開リストの op(P, T, N) の引数。read_op_request が 8.14.3 の順で確かめる。
struct OpRequest {
  int priority = 0;
  Specifier specifier = Specifier::Xfx;
  std::vector<OpName> names;
};

[[nodiscard]] std::optional<Cell> read_op_request(Impl& machine, Cell priority, Cell specifier, Cell names,
                                                  OpRequest& request);
// module の層へ全部の名前を入れる。拒否は permission_error の Formal で、表は変えない。
[[nodiscard]] std::optional<Cell> commit_op_request(Impl& machine, std::uint32_t module, const OpRequest& request);
void note_catches(const Impl& machine, Entry& entry);
void apply_catches_slow(Impl& machine, const Entry& entry);
inline void apply_catches(Impl& machine, const Entry& entry) {
  if (machine.catch_log.size() > entry.catch_mark) apply_catches_slow(machine, entry);
}
// スタックが縮んだ後、外した Catch を指す末尾の記録を捨てる。カットで縮み続ける決定的な再帰で記録が溜まらない。
void prune_catch_log(Impl& machine);
// 外した枠を指す scan_log の記録を捨てる。残った記録はどれも今のスタックの開いた節の走査を指す。
void prune_scan_log(Impl& machine);
void push_frame(Impl& machine, Entry entry);
// ゴールの位置にある、制御構造でない項（葉）の型を見る。
using GoalLeafOk = bool (*)(IrTag tag);
// 葉がどれも ok を満たすか。深い制御構造でも C++ の呼び出しを積まない（ADR 0011 の改訂 2）。
[[nodiscard]] bool goal_leaves_all(const IrTerm& root, GoalLeafOk ok);
[[nodiscard]] bool body_callable(const IrTerm& term);
[[nodiscard]] bool backtrack(Impl& machine);
[[nodiscard]] bool run_builtin(Impl& machine, const Goal& goal);
void enter_user(Impl& machine, const Goal& goal);
[[nodiscard]] ExportedTerm export_term(Impl& machine, Cell cell);
// 項に出現する名前のある変数だけを、取り込み時に使う節点番号と組にして残す。
[[nodiscard]] ExportedTerm export_term(Impl& machine, Cell cell, std::span<const VarName> names,
                                       std::vector<ExportedName>& exported);
[[nodiscard]] Cell import_term(Impl& machine, const ExportedTerm& term);
// 取り込んだ names の節点のセルを、名前と組にして bindings の後ろに足す。
[[nodiscard]] Cell import_term(Impl& machine, const ExportedTerm& term, std::span<const ExportedName> names,
                               std::vector<Binding>& bindings);
void propagate_throw(Impl& machine, Cell ball);
void raise_formal(Impl& machine, Cell formal, std::uint32_t name, std::uint16_t arity);
void raise_formal_extra(Impl& machine, Cell formal, std::uint32_t name, std::uint16_t arity, Cell extra);
[[nodiscard]] Cell cell_functor(Impl& machine, std::uint32_t name, std::uint16_t arity);
// 束縛した第1引数 first（deref 済み）の走査の鍵。鍵の型でない値なら kind が None で、鍵の無い節だけを選ぶ。未束縛の
// 第1引数は呼び手が Any の鍵（IndexKey{}）にする（定義は index.cpp）。
[[nodiscard]] IndexKey first_key(const Impl& machine, Cell first);
// この機械の Heap::state に数える空の候補の列（ADR 0010 の改訂 3）。
[[nodiscard]] inline IdList id_list(Impl& machine) { return IdList(StateAllocator<std::size_t>(machine.heap)); }

[[nodiscard]] Stop run_loop(Impl& machine);
[[nodiscard]] LaunchNext open_catch(Impl& machine, const GoalRef& goal, std::uint64_t cont, std::size_t cut,
                                    const EnvRef& env, std::uint32_t module);
void arm_throw(Impl& machine, const IrTerm& goal, const std::vector<Cell>& env, const SharedTable* shared);
// throw/1 の本体。ball が変数なら instantiation_error、他は捕まえる catch まで巻き戻す。生成コードも通る。
void throw_ball(Impl& machine, Cell ball);
// ゴールを抜けた catch を無効にする。選択点が残る間は枠を残し、戻ったときだけ apply_catches が有効に戻す。
// 上に選択点が無ければ、戻ってくる選択点も無いので記録しない。
void disarm_catch(Impl& machine, std::size_t index);
void arm_halt(Impl& machine, const IrTerm& goal, const std::vector<Cell>& env, const SharedTable* shared);
// 標準ストリームの書き先（ADR 0033）。未設定なら通常の std::cout / std::cerr を使う。
[[nodiscard]] inline std::ostream& standard_out(const Impl& machine) noexcept {
  return machine.std_out != nullptr ? *machine.std_out : std::cout;
}
[[nodiscard]] inline std::ostream& standard_err(const Impl& machine) noexcept {
  return machine.std_err != nullptr ? *machine.std_err : std::cerr;
}
// デバッガの口（DebugConsole）が繋がっていて旗 debug が on のとき、またはトレース観察口があるときだけ真（ADR 0028, 0033）。
// mosatest（--diff 含む）・mosac 実行ファイル・口を繋がない埋め込みでは偽となり、箱を作らず生成コードのまま動かす。
[[nodiscard]] inline bool debug_active(const Impl& machine) noexcept {
  return (machine.debug_on && machine.debug.console.has_value()) || machine.trace_observer != nullptr;
}
[[nodiscard]] bool in_cleanup_run_slow(Impl& machine);
[[nodiscard]] inline bool in_cleanup_run(Impl& machine) {
  if (machine.cleanup_scopes.empty()) return false;
  return in_cleanup_run_slow(machine);
}
// デバッガの箱（ADR 0028、debug_box.cpp）。step は debug_active のときだけ debug_wants_box を見る。
[[nodiscard]] bool debug_wants_box(Impl& machine, const Goal& goal);
// builtin_qualify が caller の文脈から置いた Lib:G の G（ip のゴール枠）に箱を作る。
void debug_box_qualified(Impl& machine, std::uint32_t caller);
// 番兵を積み、run_boxed で同じ歩みのうちにゴールを動かす。
void open_box(Impl& machine, const Goal& goal);
// stack[box_index] の番兵の元の枠を、語 3 を出口の枠にした写しにして、呼出のポートの後に run_builtin か enter_user へ渡す。
void run_boxed(Impl& machine, std::size_t box_index);
// Ctrl::DebugExit に着いた。成功のポートを出し、番兵を外すか、中に選択点が残れば再試行の印を積む。
void exit_box(Impl& machine, std::size_t extra_index);
// backtrack の一番上が DebugBox か DebugRedo のときに呼ぶ。真なら backtrack も真を返す。
[[nodiscard]] bool backtrack_box(Impl& machine);
// propagate_throw が一番上の armed の番兵を外す前に呼ぶ。例外のポートを出し、Retry と Fail なら巻き戻しを止めた。
[[nodiscard]] PortAction throw_box(Impl& machine, std::size_t box_index, const ExportedTerm& ball);
// slots[n] はスロット n の最初の出現で作る。匿名は slots を使わない。共有の項（ADR 0022）のスロットは、最初の出現で
// その項を組んで置く。
[[nodiscard]] Cell ir_to_term(Impl& machine, const IrTerm& term, std::vector<Cell>& slots, bool as_goal,
                          std::span<const SharedTerm> shared = {});
// clause/2 が見せる形が格納した IR と違うか（変数ゴール、Call、halt/0、catch の隠し引数）。
[[nodiscard]] bool shown_differs(const IrTerm& term, bool as_goal);
// この実装の組込手続き（ISO の外の *->/2 を含む制御構造 6 種と内部の '$...' を含み、'^^'/1 と :-/1,2 は含まない）。
[[nodiscard]] bool is_builtin_procedure(const Impl& machine, std::uint32_t name, std::uint16_t arity);
// :-/1 と :-/2。組込ではないが静的な手続きとして、assertz/1 も宣言も断る（iso-notes 7.4、レビュー M-14）。
[[nodiscard]] bool neck_static(const Impl& machine, std::uint32_t name, std::uint16_t arity);
struct BuiltinPi {
  std::string_view name;
  std::uint16_t arity;
};
// is_builtin_procedure が真になる名前と引数の数のすべて（builtin_dispatch.cpp の kBuiltinSpecs）。
// マニュアルの述語の表を処理系と突き合わせる（リリース 0.1.0 Task 5）。
[[nodiscard]] std::vector<BuiltinPi> builtin_procedures();
[[nodiscard]] DoubleQuotes current_double_quotes(const Impl& machine);
[[nodiscard]] int apply_flag_directive(Impl& machine, Cell directive);
[[nodiscard]] Cell formal_permission(Impl& machine, std::string_view action, std::string_view type,
                                     Cell culprit);

// encoding に指定できる UTF-8 表記の 3 通りを判定する。
[[nodiscard]] inline bool is_utf8_encoding(std::string_view text) {
  return text == "UTF-8" || text == "utf8" || text == "utf-8";
}

}

// 組込述語の入口と、組込が共に使う誤りの項・リスト・字面の手助け。internal.hpp の 800 行の上限のために分けた。
#include "builtin_api.hpp"
// 読み込みと同梱の宣言。internal.hpp の 800 行の上限のために分けた。
#include "load_api.hpp"
