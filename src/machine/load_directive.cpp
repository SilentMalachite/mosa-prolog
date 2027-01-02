#include "load_internal.hpp"

#include "mosa/writer.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// 読み込みの指令（op、dynamic、discontiguous、multifile、initialization、旗、文字変換）を振り分ける。
// 優先度と項数の Big（フェーズ10、設計の 8）は、範囲の外の int64 と同じ診断にする。優先度は「範囲外」、項数は
// 正なら representation_error(max_arity)、負なら述語指示子でない。テスト: tests/cpp/bigint_heap_test.cpp
namespace mosa {

namespace {

std::optional<Specifier> specifier_of(std::string_view text) {
  if (text == "xf") return Specifier::Xf;
  if (text == "yf") return Specifier::Yf;
  if (text == "xfx") return Specifier::Xfx;
  if (text == "xfy") return Specifier::Xfy;
  if (text == "yfx") return Specifier::Yfx;
  if (text == "fx") return Specifier::Fx;
  if (text == "fy") return Specifier::Fy;
  return std::nullopt;
}

std::string_view op_failure_key(OpResult result) {
  switch (result) {
    case OpResult::BadPriority: return "op_bad_priority";
    case OpResult::BadSpecifier: return "op_bad_specifier";
    case OpResult::ModifyComma: return "op_modify_comma";
    case OpResult::CreateEmpty: return "op_create_empty";
    case OpResult::InfixAndPostfix: return "op_infix_and_postfix";
    case OpResult::CreateBar: return "op_create_bar";
    case OpResult::Ok: break;
  }
  return "op_failed";
}

bool collect_op_names(Impl& machine, int priority, Specifier specifier, Cell names, std::vector<OpDef>& ops) {
  names = machine.heap.deref(names);
  if (names.tag() == Tag::Atom) {
    ops.push_back(OpDef{priority, specifier,
                        std::string(machine.atoms.name(static_cast<std::uint32_t>(names.raw() >> 3)))});
    return true;
  }
  const auto nil = machine.atoms.intern("[]");
  while (names.tag() == Tag::Lis) {
    const Cell head = machine.heap.deref(machine.heap.list_head(names));
    if (head.tag() != Tag::Atom) {
      fail_load(machine, message_text(machine, "op_name_not_atom"));
      return false;
    }
    ops.push_back(OpDef{priority, specifier,
                        std::string(machine.atoms.name(static_cast<std::uint32_t>(head.raw() >> 3)))});
    names = machine.heap.deref(machine.heap.list_tail(names));
  }
  if (!(names.tag() == Tag::Atom && static_cast<std::uint32_t>(names.raw() >> 3) == nil)) {
    fail_load(machine, message_text(machine, "op_name_not_atom"));
    return false;
  }
  return true;
}

// リスト全体の型検査を先に終えてから一括適用する。途中の拒否で部分変更を残さない（8.14.3.3、cond.tolerate）。
bool define_op_names(Impl& machine, int priority, Specifier specifier, Cell names) {
  std::vector<OpDef> ops;
  if (!collect_op_names(machine, priority, specifier, names, ops)) return false;
  Module* local = machine.load_module == machine.user_module ? nullptr : find_module(machine, machine.load_module);
  const auto failure = local == nullptr ? define_user_ops(machine, ops) : define_local_ops(machine, local->ops, ops);
  if (!failure) return true;
  fail_load(machine, message_text(machine, op_failure_key(failure->result)));
  return false;
}

// ほかの指令と同じく 0（op/3 の形でない。一般の指令へ回す）、1（定義した）、-1（断った）を返す。断ったことを
// machine.diagnostic が空でないことで知らせると、前の指令の中で吸われたゴールの読み込みの失敗が残した字面を
// op/3 の誤りと取り違える（フェーズ12 Task 3b）。diagnostic は Machine::diagnostic() が返すので消さない。
int apply_op(Impl& machine, Cell directive) {
  const Cell body = machine.heap.deref(machine.heap.arg(directive, 0));
  if (!(body.tag() == Tag::Str && machine.heap.functor_arity(body) == 3 &&
        machine.atoms.name(machine.heap.functor_atom(body)) == "op")) {
    return 0;
  }
  const Cell priority_cell = machine.heap.deref(machine.heap.arg(body, 0));
  const Cell spec_cell = machine.heap.deref(machine.heap.arg(body, 1));
  if (!is_integer_tag(priority_cell.tag())) return 0;
  if (spec_cell.tag() != Tag::Atom) return 0;
  const auto specifier = specifier_of(machine.atoms.name(static_cast<std::uint32_t>(spec_cell.raw() >> 3)));
  if (!specifier) {
    fail_load(machine, message_text(machine, op_failure_key(OpResult::BadSpecifier)));
    return -1;
  }
  const bool big = priority_cell.tag() == Tag::Big;
  const auto priority64 = big ? std::int64_t{0} : machine.heap.integer_value(priority_cell);
  if (big || priority64 < 0 || priority64 > 1200) {
    fail_load(machine, message_text(machine, op_failure_key(OpResult::BadPriority)));
    return -1;
  }
  return define_op_names(machine, static_cast<int>(priority64), *specifier, machine.heap.arg(body, 2)) ? 1 : -1;
}

// M:N/A は M の述語を指す。N//A は N/(A+2) の意味（ADR 0024 改訂 3）。M の誤りは節操作と同じ Formal を formal に入れる。
bool one_indicator(Impl& machine, Cell cell, PredKey& key, std::optional<Cell>& formal) {
  key.module = machine.load_module;
  formal = strip_module(machine, cell, key.module);
  if (formal) return false;
  const auto shift = indicator_arity_shift(machine, cell);
  if (!shift) return false;
  const Cell left = machine.heap.deref(machine.heap.arg(cell, 0));
  const Cell right = machine.heap.deref(machine.heap.arg(cell, 1));
  if (left.tag() != Tag::Atom) return false;
  if (!is_integer_tag(right.tag())) return false;
  const bool big = right.tag() == Tag::Big;
  if (integer_negative(machine, right)) return false;
  // Arity+2 を足してから比べると 64 ビットの上限で桁あふれするので、上限の側から引いて比べる。正の Big も上限の外。
  if (big || machine.heap.integer_value(right) > kMaxArity - *shift) {
    formal = formal_representation(machine, "max_arity");
    return false;
  }
  key.name = static_cast<std::uint32_t>(left.raw() >> 3);
  key.arity = static_cast<std::uint16_t>(machine.heap.integer_value(right) + *shift);
  return true;
}

bool comma_pair(const Impl& machine, Cell cell) {
  return cell.tag() == Tag::Str && machine.heap.functor_arity(cell) == 2 &&
         machine.atoms.name(machine.heap.functor_atom(cell)) == ",";
}

// 7.4.2 の述語指示子の並び (p/1, q/2)。iso-notes 7.4.2 discontiguous/1 の決定 B。
// 要素は指示子だけで、リストや入れ子の並びは右端の続きとしてしか読まない。
bool collect_sequence(Impl& machine, Cell cell, std::vector<PredKey>& out, std::optional<Cell>& formal) {
  PredKey key;
  while (comma_pair(machine, cell)) {
    if (!one_indicator(machine, machine.heap.deref(machine.heap.arg(cell, 0)), key, formal)) return false;
    out.push_back(key);
    cell = machine.heap.deref(machine.heap.arg(cell, 1));
  }
  if (!one_indicator(machine, cell, key, formal)) return false;
  out.push_back(key);
  return true;
}

bool collect_indicators(Impl& machine, Cell cell, std::vector<PredKey>& out, std::optional<Cell>& formal) {
  cell = machine.heap.deref(cell);
  PredKey key;
  if (one_indicator(machine, cell, key, formal)) {
    out.push_back(key);
    return true;
  }
  if (formal) return false;
  if (comma_pair(machine, cell)) return collect_sequence(machine, cell, out, formal);
  const auto nil = machine.atoms.intern("[]");
  if (cell.tag() == Tag::Atom && static_cast<std::uint32_t>(cell.raw() >> 3) == nil) return true;
  while (cell.tag() == Tag::Lis) {
    if (!one_indicator(machine, machine.heap.list_head(cell), key, formal)) return false;
    out.push_back(key);
    cell = machine.heap.deref(machine.heap.list_tail(cell));
  }
  return cell.tag() == Tag::Atom && static_cast<std::uint32_t>(cell.raw() >> 3) == nil;
}

// dynamic、discontiguous、multifile の並び。(:-)/1 と (:-)/2 はどれも断る。前は組込だけを見て、assertz/1 が静的として
// 断る :- を動的な手続きにした（レビュー M-14、iso-notes 7.4）。組込の扱いは宣言ごとに前のまま。
bool read_declared(Impl& machine, Cell arg, std::vector<PredKey>& indicators) {
  std::optional<Cell> formal;
  if (!collect_indicators(machine, arg, indicators, formal)) {
    fail_load(machine, formal ? write_term(machine.heap, machine.operators, *formal, {}, {}) : message_text(machine, "not_predicate_indicator"));
    return false;
  }
  for (const PredKey& key : indicators) {
    if (!neck_static(machine, key.name, key.arity)) continue;
    const Cell refused = formal_permission(machine, "modify", "static_procedure", cell_functor(machine, key.name, key.arity));
    fail_load(machine, write_term(machine.heap, machine.operators, refused, {}, {}));
    return false;
  }
  return true;
}

bool mark_dynamic(Impl& machine, LoadSnapshots& snapshots, PredKey key) {
  const auto name = key.name;
  const auto arity = key.arity;
  if (is_builtin_procedure(machine, name, arity)) {
    const Cell formal = formal_permission(machine, "modify", "static_procedure", cell_functor(machine, name, arity));
    fail_load(machine, write_term(machine.heap, machine.operators, formal, {}, {}));
    return false;
  }
  Predicate* predicate = find_pred(machine, key);
  // 宣言で作る述語も局所の述語である。取り込みとぶつかる順序によらず同じエラーにする。
  if (predicate == nullptr || predicate->abolished) {
    if (const auto formal = check_local(machine, key.module, name, arity)) {
      fail_load(machine, write_term(machine.heap, machine.operators, *formal, {}, {}));
      return false;
    }
  }
  if (predicate != nullptr && !predicate->abolished && !predicate->dynamic && !predicate->clauses.empty()) {
    fail_load(machine, message_text(machine, "static_to_dynamic"));
    return false;
  }
  // 失敗した読み込みは、宣言の前の動的フラグへ戻す。
  remember_pred(machine, snapshots, key, predicate);
  if (predicate == nullptr) {
    Predicate created;
    created.module = key.module;
    created.name = name;
    created.arity = arity;
    created.dynamic = true;
    created.dynamic_declared = true;
    Predicate& made = add_predicate(machine, std::move(created));
    adopt_meta(machine, made);
    note_defined(machine, snapshots, made, false);
    // 同一読み込み内の後続ディレクティブでも別名 spy の via 解決を同期する（M-8）。
    if (!machine.debug.spies.empty()) respell_spies(machine);
    return true;
  }
  const bool revived = predicate->abolished;
  if (revived) {
    begin_definition(machine, *predicate, false);
    predicate->abolished = false;
    predicate->seen = false;
    predicate->meta.clear();
    predicate->meta_declared = false;
    adopt_meta(machine, *predicate);
    sweep_dead(machine, *predicate);
  }
  // 宣言のたびに書き留める。別のファイルが同じ読み込みで宣言し直すと、後のファイルのものになる（L11 の Codex
  // レビュー P2）。
  note_defined(machine, snapshots, *predicate, false);
  predicate->dynamic = true;
  predicate->dynamic_declared = true;
  if (revived && !machine.debug.spies.empty()) respell_spies(machine);
  return true;
}

bool dynamic_argument(Impl& machine, Cell directive, Cell& arg) {
  directive = machine.heap.deref(directive);
  if (directive.tag() != Tag::Str || machine.heap.functor_arity(directive) != 1) return false;
  const Cell body = machine.heap.deref(machine.heap.arg(directive, 0));
  if (body.tag() != Tag::Str || machine.heap.functor_arity(body) != 1) return false;
  if (machine.atoms.name(machine.heap.functor_atom(body)) != "dynamic") return false;
  arg = machine.heap.arg(body, 0);
  return true;
}

bool discontiguous_argument(Impl& machine, Cell directive, Cell& arg) {
  directive = machine.heap.deref(directive);
  if (directive.tag() != Tag::Str || machine.heap.functor_arity(directive) != 1) return false;
  const Cell body = machine.heap.deref(machine.heap.arg(directive, 0));
  if (body.tag() != Tag::Str || machine.heap.functor_arity(body) != 1) return false;
  if (machine.atoms.name(machine.heap.functor_atom(body)) != "discontiguous") return false;
  arg = machine.heap.arg(body, 0);
  return true;
}

bool multifile_argument(Impl& machine, Cell directive, Cell& arg) {
  directive = machine.heap.deref(directive);
  if (directive.tag() != Tag::Str || machine.heap.functor_arity(directive) != 1) return false;
  const Cell body = machine.heap.deref(machine.heap.arg(directive, 0));
  if (body.tag() != Tag::Str || machine.heap.functor_arity(body) != 1) return false;
  if (machine.atoms.name(machine.heap.functor_atom(body)) != "multifile") return false;
  arg = machine.heap.arg(body, 0);
  return true;
}

int apply_multifile_directive(Impl& machine, Cell directive) {
  Cell arg;
  if (!multifile_argument(machine, directive, arg)) return 0;
  std::vector<PredKey> indicators;
  if (!read_declared(machine, arg, indicators)) return -1;
  for (const PredKey& indicator : indicators) note_declared(machine, indicator, true);
  return 1;
}

int apply_discontiguous_directive(Impl& machine, Cell directive, std::vector<Apart>& apart) {
  Cell arg;
  if (!discontiguous_argument(machine, directive, arg)) return 0;
  std::vector<PredKey> indicators;
  if (!read_declared(machine, arg, indicators)) return -1;
  for (const PredKey& indicator : indicators) {
    note_declared(machine, indicator, false);
    if (allows_gap(apart, indicator)) continue;
    apart.push_back(Apart{indicator.module, indicator.name, indicator.arity});
  }
  return 1;
}

int apply_dynamic_directive(Impl& machine, Cell directive, LoadSnapshots& snapshots) {
  Cell arg;
  if (!dynamic_argument(machine, directive, arg)) return 0;
  std::vector<PredKey> indicators;
  if (!read_declared(machine, arg, indicators)) return -1;
  for (const PredKey& indicator : indicators) {
    if (!mark_dynamic(machine, snapshots, indicator)) return -1;
  }
  return 1;
}

// extras とトレイルは退避せず、水位だけを覚えて入れ子をその上に積む。GC は machine の extras とトレイルしか
// 詰め直せないので、別の vector へ退避すると、退避した制御枠の extras の添字と Entry の trail_mark を写せない。
struct SavedExec {
  std::vector<Entry> stack;
  // 入れ子は空のスタックから積むので、Catch と節の走査の位置が外と重なる。記録もスタックと一緒に退避する。
  std::vector<CatchRecord> catch_log;
  std::vector<ScanRecord> scan_log;
  // 脇に置いたスタックの開いている箱。指令の中では、その中で開いた箱だけを数える（ADR 0028）。
  std::vector<OpenBox> open_boxes;
  std::vector<CatchRecord> cleanup_scopes;
  // 入れ子実行（ディレクティブ・initialization/1）の箱番号は 1 から振り直すため、外の証明木観測者を退避して隔離する。
  TraceObserver* trace_observer = nullptr;
  std::size_t extras_mark = 0;
  std::size_t trail_size = 0;
  const std::uint64_t* trail_mark = nullptr;
  std::uint64_t ip = kNoFrame;
  bool failed = false;
  bool exception = false;
  bool eval_abort = false;
  bool halt_now = false;
  int halt_code = 0;
  // abort_now は退避しない。指令の中の abort は外の問い合わせも止めるので、印は戻した後も残す（ADR 0028）。
  Cell ball{};
  std::vector<Binding> bindings;
};

// 実行中の consult の選択点を、初期化ゴールが潰さないように退避する。
SavedExec park_exec(Impl& machine) {
  // 入れ子の run_loop が固定引数レジスタを上書きする前に、ヒープ上の標準枠へ退避して saved.ip で GC 保護する。
  if (machine.native_reg_active) machine.ip = spill_native_regs(machine, machine.stack.size());
  clear_native_call(machine);
  SavedExec saved;
  saved.stack.swap(machine.stack);
  saved.catch_log.swap(machine.catch_log);
  saved.scan_log.swap(machine.scan_log);
  saved.open_boxes.swap(machine.debug.open_boxes);
  saved.cleanup_scopes.swap(machine.cleanup_scopes);
  saved.trace_observer = machine.trace_observer;
  machine.trace_observer = nullptr;
  // 脇に置いたスタックは数えない（ADR 0010 の改訂 3）。指示の間の機械のベクタだけを数える。
  count_vectors(machine);
  saved.extras_mark = machine.extras.size();
  saved.trail_size = machine.trail.slots.size();
  saved.trail_mark = machine.trail.mark;
  machine.trail.mark = nullptr;
  saved.ip = machine.ip;
  machine.ip = kNoFrame;
  saved.failed = machine.failed;
  machine.failed = false;
  saved.exception = machine.exception;
  machine.exception = false;
  saved.eval_abort = machine.eval_abort;
  machine.eval_abort = false;
  saved.halt_now = machine.halt_now;
  saved.halt_code = machine.halt_code;
  machine.halt_now = false;
  saved.ball = machine.ball;
  machine.ball = Cell{};
  saved.bindings.swap(machine.bindings);
  return saved;
}

// 入れ子の run_loop の間に GC が動かす値（gc.hpp）。退避したスタックと束縛は、機械のものと同じ扱いで辿る。
void visit_parked(Impl& machine, GcVisitor& visitor, SavedExec& saved) {
  for (Entry& entry : saved.stack) visitor.entry(entry);
  visitor.extras_mark(saved.extras_mark);
  visitor.trail_mark(saved.trail_size);
  // Trail::mark はヒープの水位なので、heap_mark と同じく写す（gc.hpp）。予約したヒープの data() は動かない。
  if (saved.trail_mark != nullptr) {
    auto offset = static_cast<std::size_t>(saved.trail_mark - machine.heap.data());
    visitor.heap_mark(offset);
    saved.trail_mark = machine.heap.data() + offset;
  }
  visitor.frame(saved.ip);
  // exception が偽のときの ball は古い番地でありうる（gc.hpp の Impl::ball と同じ）。辿らずに消す。
  if (saved.exception) visitor.cell(saved.ball);
  else saved.ball = Cell{};
  for (Binding& binding : saved.bindings) visitor.cell(binding.variable);
}

// 入れ子が積んだ extras とトレイルは、呼び手が restore_state で水位まで戻してから呼ぶ。
void unpark_exec(Impl& machine, SavedExec& saved, bool keep_halt) {
  const bool halted = machine.halt_now;
  const int code = machine.halt_code;
  machine.stack.swap(saved.stack);
  machine.catch_log.swap(saved.catch_log);
  machine.scan_log.swap(saved.scan_log);
  machine.debug.open_boxes.swap(saved.open_boxes);
  machine.cleanup_scopes.swap(saved.cleanup_scopes);
  machine.trace_observer = saved.trace_observer;
  count_vectors(machine);
  machine.trail.mark = saved.trail_mark;
  machine.ip = saved.ip;
  machine.failed = saved.failed;
  machine.exception = saved.exception;
  machine.eval_abort = saved.eval_abort;
  machine.halt_now = saved.halt_now;
  machine.halt_code = saved.halt_code;
  machine.ball = saved.ball;
  machine.bindings.swap(saved.bindings);
  if (keep_halt && halted) {
    machine.halt_now = true;
    machine.halt_code = code;
  }
}

std::string formal_text(Impl& machine, Cell ball) {
  Cell term = machine.heap.deref(ball);
  if (term.tag() == Tag::Str && machine.heap.functor_arity(term) == 2 &&
      machine.atoms.name(machine.heap.functor_atom(term)) == "error") {
    term = machine.heap.arg(term, 0);
  }
  WriteOptions options;
  options.max_bytes = heap_byte_budget(machine.heap.limit());
  return write_term(machine.heap, machine.operators, term, options, {});
}

bool initialization_argument(Impl& machine, Cell directive, Cell& arg) {
  directive = machine.heap.deref(directive);
  if (directive.tag() != Tag::Str || machine.heap.functor_arity(directive) != 1) return false;
  const Cell body = machine.heap.deref(machine.heap.arg(directive, 0));
  if (body.tag() != Tag::Str || machine.heap.functor_arity(body) != 1) return false;
  if (machine.atoms.name(machine.heap.functor_atom(body)) != "initialization") return false;
  arg = machine.heap.arg(body, 0);
  return true;
}

// 呼べない部分を含むゴール（(write(x), 1) など）は動かさず、ゴール全体の type_error(callable, Goal) で読み込みを
// 失敗させて戻す（iso-notes 7.4.2 の initialization/1 の決定、レビュー M-16）。前は前半を動かしてから葉で止まり、
// initialization/1 では節も前半の副作用も残った。呼べれば 0。
int refuse_uncallable(Impl& machine, Cell goal) {
  if (body_callable(*compile_goal(machine.heap, goal).term)) return 0;
  fail_load(machine, write_term(machine.heap, machine.operators, formal_type(machine, "callable", goal), {}, {}));
  return -1;
}

int apply_initialization(Impl& machine, Cell directive, std::vector<Cell>& goals) {
  Cell arg;
  if (!initialization_argument(machine, directive, arg)) return 0;
  arg = machine.heap.deref(arg);
  if (machine.heap.unbound(arg)) {
    fail_load(machine, write_term(machine.heap, machine.operators, formal_instantiation(machine), {}, {}));
    return -1;
  }
  if (arg.tag() != Tag::Atom && arg.tag() != Tag::Str && arg.tag() != Tag::Lis) {
    const Cell formal = formal_type(machine, "callable", arg);
    fail_load(machine, write_term(machine.heap, machine.operators, formal, {}, {}));
    return -1;
  }
  if (const int refused = refuse_uncallable(machine, arg)) return refused;
  // モジュールのファイルの初期化は、そのモジュールの文脈で動かす。
  if (machine.load_module != machine.user_module) {
    const std::array<Cell, 2> parts{machine.heap.atom(machine.load_module), arg};
    arg = machine.heap.structure(machine.atoms.intern(":"), parts);
  }
  goals.push_back(arg);
  // 翻訳時は 1 引数 initialization/1 を実行しないが、起動時に動的定義しうるためファイル単位で記録する（M-1）。
  if (TranslationLog* log = machine.translation; log != nullptr && !log->observe_only) {
    if (log->current < log->files.size()) log->files[log->current].skipped_init = true;
  }
  return 1;
}

// initialization(G, main)。ゴールは読み込みの後に実行ファイルの入口として 1 回だけ呼ぶので、
// ここでは項をヒープの外に写して覚えるだけにする。複数あれば最後のものが勝つ（main は ISO 7.4.2.8 に無く、この実装の規則）。
int apply_initialization_main(Impl& machine, Cell directive) {
  directive = machine.heap.deref(directive);
  if (directive.tag() != Tag::Str || machine.heap.functor_arity(directive) != 1) return 0;
  const Cell body = machine.heap.deref(machine.heap.arg(directive, 0));
  if (body.tag() != Tag::Str || machine.heap.functor_arity(body) != 2) return 0;
  if (machine.atoms.name(machine.heap.functor_atom(body)) != "initialization") return 0;
  const Cell when = machine.heap.deref(machine.heap.arg(body, 1));
  if (when.tag() != Tag::Atom || machine.atoms.name(static_cast<std::uint32_t>(when.raw() >> 3)) != "main") return 0;
  Cell goal = machine.heap.deref(machine.heap.arg(body, 0));
  if (machine.heap.unbound(goal)) {
    fail_load(machine, write_term(machine.heap, machine.operators, formal_instantiation(machine), {}, {}));
    return -1;
  }
  if (goal.tag() != Tag::Atom && goal.tag() != Tag::Str && goal.tag() != Tag::Lis) {
    fail_load(machine, write_term(machine.heap, machine.operators, formal_type(machine, "callable", goal), {}, {}));
    return -1;
  }
  if (machine.load_module != machine.user_module) {
    const std::array<Cell, 2> parts{machine.heap.atom(machine.load_module), goal};
    goal = machine.heap.structure(machine.atoms.intern(":"), parts);
  }
  // 字面に書くと、読み込みの後でその時の演算子の表と旗で読み直すことになり、後の op/3 でゴールが変わる（レビュー L23）。
  machine.main_goal = export_term(machine, goal);
  return 1;
}

// 入れ子の実行の間だけ、脇に置いた外のスタックを Impl::parked に載せる（レビュー M19）。外の走査はまだ開いて
// いるので、指示が消した節や指示の中の consult が置き換えた節を、それが試せるように世代で残す。断るのは今の
// スタックの選択点だけで（take_over）、脇に置いた選択点は数えない（前の注釈は数えて断ると書いていた、レビュー L-23）。
// C++ の例外で抜けても外す。
class ParkedScope {
 public:
  ParkedScope(Impl& machine, SavedExec& saved) : machine_(machine) {
    machine.parked.push_back(ParkedScans{&saved.stack, &saved.scan_log});
  }
  ~ParkedScope() { machine_.parked.pop_back(); }
  ParkedScope(const ParkedScope&) = delete;
  ParkedScope& operator=(const ParkedScope&) = delete;

 private:
  Impl& machine_;
};

// 入れ子のスタックで goal を解き、積んだものを外の水位まで戻す。外のスタックを戻すのは呼び手。
StopKind run_aside(Impl& machine, SavedExec& saved, Cell goal) {
  const ParkedScope parked(machine, saved);
  const Compiled compiled = compile_goal(machine.heap, goal);
  std::size_t heap_mark = machine.heap.size();
  const RootScope roots(machine, [&machine, &saved, &heap_mark](GcVisitor& visitor) {
    visit_parked(machine, visitor, saved);
    visitor.heap_mark(heap_mark);
  });
  Entry cleanup;
  cleanup.pick = Pick::Cleanup;
  cleanup.heap_mark = heap_mark;
  cleanup.trail_mark = saved.trail_size;
  cleanup.extras_mark = saved.extras_mark;
  Stop stop;
  // launch は extras を積みヒープを確保するので、そこで上限に当たっても下の catch で戻す（Opus 再レビュー A4）。
  try {
    machine.stack.push_back(std::move(cleanup));
    count_vectors(machine);
    launch(machine, compiled.term, kNoFrame, 0, compiled.env, machine.user_module);
    stop = run_loop(machine);
    // 指示は 1 回だけ解く。残った選択点を捨てる前に切り、setup_call_cleanup/3 の後始末の例外は指示の例外にする
    // （ADR 0016）。
    if (stop.kind == StopKind::Success) {
      Stop closed = close_cleanups(machine, 0);
      if (closed.kind == StopKind::Exception || closed.kind == StopKind::Halt || closed.kind == StopKind::Abort) {
        stop = std::move(closed);
      }
    }
  } catch (...) {
    // C++ の例外（ヒープの上限）でも、積んだ束縛と項を外の水位まで戻してから投げ直す。後始末は、問い合わせが同じ例外で
    // 抜けるとき（drop_run）と同じく呼ばない。カットが外して待たせた後始末と、次の歩みに渡した生成関数の呼び先も、
    // drop_run と同じく捨てる。残すと、外の問い合わせの next() が、切り詰めたヒープの上の項でそれを動かす。外の
    // スタックは run_parked が戻す。
    machine.pending_cleanups.clear();
    clear_native_call(machine);
    if (machine.ip == rt::kRegFrame) machine.ip = kNoFrame;
    restore_state(machine, heap_mark, saved.trail_size, saved.extras_mark);
    throw;
  }
  // stop.exception は run_loop が返した直後の ball なので、GC の前に読む。
  if (stop.kind == StopKind::Exception) fail_load(machine, formal_text(machine, stop.exception));
  restore_state(machine, heap_mark, saved.trail_size, saved.extras_mark);
  return stop.kind;
}

}  // namespace

// 例外の Formal だけを診断に残す。失敗と成功の扱いは呼び手が決める。条件付きコンパイルの条件も同じ形で解くので
// （load_cond.cpp）、名前空間の外に置く。
StopKind run_parked(Impl& machine, Cell goal) {
  SavedExec saved = park_exec(machine);
  StopKind kind = StopKind::Failure;
  try {
    kind = run_aside(machine, saved, goal);
  } catch (...) {
    // 脇に置いた実行は、C++ の例外で抜けても戻してから投げ直す。前は戻さず、指示の実行のスタックと後始末が残り、
    // 脇に置いた問い合わせは失われて、埋め込み側の next() が指示の中へ戻った（フェーズ12 の Muse レビュー Major 1、
    // 0.2.2 から）。
    // 例外中断した指令の未確定 halt_now を外へ持ち越さない（Wave 3 再レビュー）。
    unpark_exec(machine, saved, false);
    throw;
  }
  unpark_exec(machine, saved, true);
  return kind;
}

Cell in_load_module(Impl& machine, Cell goal) {
  if (machine.load_module == machine.user_module) return goal;
  const std::array<Cell, 2> parts{machine.heap.atom(machine.load_module), goal};
  return machine.heap.structure(machine.atoms.intern(":"), parts);
}

namespace {

// 失敗はエラーにしない。節は呼び出し側が戻さない。halt/0,1 とデバッガの a は残りの初期化を呼ばずに止める。a は
// 例外と同じく読み込みを失敗させ、節は残す（iso-notes 7.4.2 initialization/1。持ち主の決定 A、2026-11-18）。
bool run_init_goal(Impl& machine, Cell goal) {
  const StopKind kind = run_parked(machine, goal);
  return kind == StopKind::Success || kind == StopKind::Failure;
}

// 読み込みの指示の名前。ここまで来たものは形が合わない（include(a, b) など）ので、ゴールとして呼ばず今までどおり受けない。
// reexport も指示だけの名前（SPEC 第5節）。前は抜けていて、:- reexport. が existence_error になった（レビュー L-17）。
bool reserved_directive(std::string_view name) {
  static constexpr std::array<std::string_view, 15> names{
      "include", "ensure_loaded", "use_module", "reexport", "module", "export", "dynamic", "discontiguous",
      "multifile", "meta_predicate", "initialization", "char_conversion", "set_prolog_flag", "op", "consult"};
  return std::find(names.begin(), names.end(), name) != names.end();
}

// 7.4.2 に無い指示 :- G は、その位置で 1 回呼ぶ（iso-notes 7.4.2 の一般の指示）。失敗と例外は、
// 受けない指示と同じく読み込みを失敗させて戻す。変数と数は呼べないので今までどおり受けない。
int run_directive_goal(Impl& machine, Cell term) {
  Cell goal = machine.heap.deref(machine.heap.arg(machine.heap.deref(term), 0));
  std::string_view name;
  if (goal.tag() == Tag::Atom) name = machine.atoms.name(static_cast<std::uint32_t>(goal.raw() >> 3));
  if (goal.tag() == Tag::Str) name = machine.atoms.name(machine.heap.functor_atom(goal));
  const auto text = write_term(machine.heap, machine.operators, term, {}, {});
  if (name.empty() || reserved_directive(name)) {
    fail_load(machine, message_text(machine, "directive_unsupported", {text}));
    return -1;
  }
  // 翻訳のときは宣言だけを実行する（計画 Task 5）。ゴールは起動時の読み込みが呼ぶ。
  if (TranslationLog* log = machine.translation; log != nullptr && !log->observe_only) {
    if (log->current < log->files.size()) log->files[log->current].skipped_goal = true;
    return 1;
  }
  if (const int refused = refuse_uncallable(machine, goal)) return refused;
  const StopKind kind = run_parked(machine, in_load_module(machine, goal));
  if (kind == StopKind::Exception) return -1;
  // halt/0,1 は読み込みをその場で止める。halt_now は残り、mosa と実行ファイルがその値で終わる。
  if (kind == StopKind::Halt) {
    machine.load_kept = true;
    return -1;
  }
  // デバッガの a は、失敗と同じく読み込みを戻す（設計の「コマンド」、iso-notes 7.4.2 Other directives の決定 A）。
  // 診断は書かない。ただし入れ子の読み込みの初期化の中で止まった a は、その読み込みが例外と同じく節を残した
  // 印（load_kept）を消さない（2026-11-18 の持ち主の決定 A）。消すと、:- [File] の形だけが残してこの形だけが戻す、
  // という書き方による差になる。abort_now は残り、外の run_loop が見て止まる。
  if (kind == StopKind::Abort) return -1;
  if (kind != StopKind::Failure) {
    // ゴールの中の consult が初期化の例外で失敗しても、ゴールが立ち直ったならその印を持ち越さない。
    // 持ち越すと、この読み込みの後の構文エラーで、取り消すはずの節が残る（Muse のレビューの中）。
    machine.load_kept = false;
    return 1;
  }
  fail_load(machine, message_text(machine, "directive_failed", {text}));
  return -1;
}

}  // namespace

bool run_inits(Impl& machine, const std::vector<Cell>& goals) {
  for (const Cell goal : goals) {
    if (!run_init_goal(machine, goal)) return false;
  }
  return true;
}

int consume_directive(Impl& machine, Cell term, LoadSnapshots& snapshots,
                      std::vector<Apart>& apart, std::vector<Cell>& inits, bool first, std::string_view origin) {
  if (!is_directive(machine.heap, term)) return 0;
  const int module_directive = apply_module_directive(machine, term, first, origin);
  if (module_directive != 0) return module_directive;
  const int flag_directive = apply_flag_directive(machine, term);
  if (flag_directive < 0) return -1;
  if (flag_directive > 0) return 1;
  const int dynamic_directive = apply_dynamic_directive(machine, term, snapshots);
  if (dynamic_directive < 0) return -1;
  if (dynamic_directive > 0) return 1;
  const int meta_directive = apply_meta_directive(machine, term, snapshots);
  if (meta_directive != 0) return meta_directive;
  const int apart_directive = apply_discontiguous_directive(machine, term, apart);
  if (apart_directive < 0) return -1;
  if (apart_directive > 0) return 1;
  const int shared = apply_multifile_directive(machine, term);
  if (shared < 0) return -1;
  if (shared > 0) return 1;
  const int init = apply_initialization(machine, term, inits);
  if (init != 0) return init;
  const int main_init = apply_initialization_main(machine, term);
  if (main_init != 0) return main_init;
  const int conversion = apply_char_conv_directive(machine, term);
  if (conversion < 0) return -1;
  if (conversion > 0) return 1;
  const int op_directive = apply_op(machine, machine.heap.deref(term));
  if (op_directive < 0) return -1;
  if (op_directive > 0) return 1;
  return run_directive_goal(machine, term);
}

}
