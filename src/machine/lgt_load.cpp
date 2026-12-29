// tests.lgt を読む側。Logtalk として動かさず、object の中の節と test/1,2,3 を Prolog の原文と case に分ける。
// 実行は lgt_file.cpp（execute_lgt）。読みの表（: :: ^^）は実行する機械の表には足さない。

#include "lgt_suite.hpp"

#include "lgt_io.hpp"
#include "internal.hpp"

#include "mosa/machine.hpp"
#include "mosa/heap_option.hpp"
#include "mosa/reader.hpp"
#include "mosa/syntax_error.hpp"
#include "mosa/writer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa {
namespace {

std::string_view atom_text(const Heap& heap, Cell cell) {
  return heap.atoms().name(static_cast<std::uint32_t>(cell.raw() >> 3));
}

bool functor_is(const Heap& heap, Cell cell, std::string_view name, std::uint16_t arity) {
  return lgt_functor_is(heap, cell, name, arity);
}

bool atom_is(const Heap& heap, Cell cell, std::string_view name) {
  cell = heap.deref(cell);
  return cell.tag() == Tag::Atom && atom_text(heap, cell) == name;
}

// 読み込み元は既に UTF-8。is_utf8_encoding の三つだけ捨て、latin1 などは未知のまま失敗させる。
bool dropped_utf8_encoding(const Heap& heap, Cell inner) {
  if (!functor_is(heap, inner, "encoding", 1)) return false;
  const Cell name = heap.deref(heap.arg(inner, 0));
  return name.tag() == Tag::Atom && is_utf8_encoding(atom_text(heap, name));
}

bool dropped_directive(const Heap& heap, Cell term) {
  if (!functor_is(heap, term, ":-", 1)) return false;
  const Cell inner = heap.deref(heap.arg(term, 0));
  if (atom_is(heap, inner, "end_object")) return true;
  if (dropped_utf8_encoding(heap, inner)) return true;
  if (inner.tag() != Tag::Str) return false;
  const auto name = heap.atoms().name(heap.functor_atom(inner));
  return name == "object" || name == "end_object" || name == "info" || name == "set_logtalk_flag";
}

// 連言とメタ呼び出しのゴール引数だけが呼び出し位置。それ以外はデータなので {} を残す。
bool goal_argument(std::string_view name, std::uint16_t arity, std::uint16_t index) {
  if (arity == 2 && (name == "," || name == ";" || name == "->" || name == "*->" || name == "forall")) return true;
  if (arity == 1 && (name == "\\+" || name == "once" || name == "assertion")) return true;
  if (name == "call" && arity >= 1) return index == 0;
  if (name == "catch" && arity == 3) return index == 0 || index == 2;
  // 第1引数は説明。第2引数が、ランナーが実行するゴール。
  if (name == "assertion" && arity == 2) return index == 1;
  if (index != 1) return false;
  // ^ の左は存在量化した変数。右だけがゴールで、ここに {} を残すと {}/1 になる。
  if (name == "^" && arity == 2) return true;
  if (name == "findall" && (arity == 3 || arity == 4)) return true;
  return arity == 3 && (name == "bagof" || name == "setof");
}

struct WalkTask {
  bool build = false;
  Cell cell{};
};

struct BuiltCell {
  Cell cell{};
  bool changed = false;
};

void build_unwrap(Heap& heap, Cell cell, std::vector<Cell>& values) {
  const auto name = heap.atoms().name(heap.functor_atom(cell));
  const auto arity = heap.functor_arity(cell);
  std::vector<Cell> args(arity);
  bool changed = false;
  for (std::uint16_t i = arity; i > 0; --i) {
    const auto idx = static_cast<std::uint16_t>(i - 1);
    const Cell orig = heap.arg(cell, idx);
    if (goal_argument(name, arity, idx)) {
      const Cell built = values.back();
      values.pop_back();
      args[idx] = built;
      changed = changed || built.raw() != orig.raw();
    } else {
      args[idx] = orig;
    }
  }
  values.push_back(changed ? heap.structure(heap.functor_atom(cell), args) : cell);
}

// 呼び出し位置の {} だけを外す。arg/3 の {1,2,3} まで外すと項が (1,2,3) になる。
Cell unwrap_curlies(Heap& heap, Cell root) {
  std::vector<WalkTask> todo{{false, root}};
  std::vector<Cell> values;
  while (!todo.empty()) {
    const WalkTask task = todo.back();
    todo.pop_back();
    if (task.build) {
      build_unwrap(heap, task.cell, values);
      continue;
    }
    Cell cell = heap.deref(task.cell);
    while (functor_is(heap, cell, "{}", 1)) cell = heap.deref(heap.arg(cell, 0));
    if (cell.tag() != Tag::Str) {
      values.push_back(cell);
      continue;
    }
    const auto name = heap.atoms().name(heap.functor_atom(cell));
    const auto arity = heap.functor_arity(cell);
    bool any = false;
    for (std::uint16_t index = 0; index < arity; ++index) any = any || goal_argument(name, arity, index);
    if (!any) {
      values.push_back(cell);
      continue;
    }
    todo.push_back(WalkTask{true, cell});
    for (std::uint16_t i = arity; i > 0; --i) {
      const auto idx = static_cast<std::uint16_t>(i - 1);
      if (goal_argument(name, arity, idx)) todo.push_back(WalkTask{false, heap.arg(cell, idx)});
    }
  }
  return values.back();
}

bool split_clause(const Heap& heap, Cell term, Cell& head, Cell& body) {
  if (!functor_is(heap, term, ":-", 2)) {
    head = heap.deref(term);
    return false;
  }
  term = heap.deref(term);
  head = heap.arg(term, 0);
  body = heap.arg(term, 1);
  return true;
}

Cell strip_minus(const Heap& heap, Cell head) {
  if (!functor_is(heap, head, "-", 1)) return heap.deref(head);
  return heap.deref(heap.arg(heap.deref(head), 0));
}

void build_walk_node(Heap& heap, Cell cell, bool strip_user, std::vector<BuiltCell>& values) {
  if (cell.tag() == Tag::Lis) {
    const BuiltCell tail = values.back();
    values.pop_back();
    const BuiltCell head = values.back();
    values.pop_back();
    const bool changed = head.changed || tail.changed;
    values.push_back(changed ? BuiltCell{heap.list(head.cell, tail.cell), true} : BuiltCell{cell, false});
    return;
  }
  const auto arity = heap.functor_arity(cell);
  const std::size_t base = values.size() - arity;
  if (strip_user && arity == 2 && heap.atoms().name(heap.functor_atom(cell)) == "::" &&
      atom_is(heap, values[base].cell, "user")) {
    const Cell unwrapped = values[base + 1].cell;
    values.resize(base);
    values.push_back(BuiltCell{unwrapped, true});
    return;
  }
  bool changed = false;
  for (std::size_t i = base; i < values.size(); ++i) changed = changed || values[i].changed;
  Cell built = cell;
  if (changed) {
    std::vector<Cell> args;
    args.reserve(arity);
    for (std::size_t i = base; i < values.size(); ++i) args.push_back(values[i].cell);
    built = heap.structure(heap.functor_atom(cell), args);
  }
  values.resize(base);
  values.push_back(BuiltCell{built, changed});
}

Cell walk_rewrite(Heap& heap, Cell root, bool strip_user) {
  std::vector<WalkTask> todo{{false, root}};
  std::vector<BuiltCell> values;
  while (!todo.empty()) {
    const WalkTask task = todo.back();
    todo.pop_back();
    if (task.build) {
      build_walk_node(heap, task.cell, strip_user, values);
      continue;
    }
    const Cell cell = heap.deref(task.cell);
    if (cell.tag() == Tag::Lis) {
      todo.push_back(WalkTask{true, cell});
      todo.push_back(WalkTask{false, heap.list_tail(cell)});
      todo.push_back(WalkTask{false, heap.list_head(cell)});
    } else if (cell.tag() != Tag::Str) {
      values.push_back(BuiltCell{cell, false});
    } else if (!strip_user && functor_is(heap, cell, "current_logtalk_flag", 2)) {
      values.push_back(BuiltCell{heap.atom(heap.atoms().intern("fail")), true});
    } else {
      todo.push_back(WalkTask{true, cell});
      for (std::uint16_t i = heap.functor_arity(cell); i > 0; --i) {
        todo.push_back(WalkTask{false, heap.arg(cell, static_cast<std::uint16_t>(i - 1))});
      }
    }
  }
  return values.back().cell;
}

// 旗を節に残すと存在エラーになる。失敗に替えてから載せると、condition は別欄に入る。
Cell silence_flag(Heap& heap, Cell cell) { return walk_rewrite(heap, cell, false); }

enum class GateMark { None, If, Elif, Else, Endif };

struct Parse {
  std::vector<LgtGuard> stack;
};

GateMark gate_mark(const Heap& heap, Cell term, Cell& goal) {
  if (!functor_is(heap, term, ":-", 1)) return GateMark::None;
  const Cell inner = heap.deref(heap.arg(term, 0));
  if (atom_is(heap, inner, "else")) return GateMark::Else;
  if (atom_is(heap, inner, "endif")) return GateMark::Endif;
  if (functor_is(heap, inner, "if", 1)) {
    goal = heap.arg(inner, 0);
    return GateMark::If;
  }
  if (functor_is(heap, inner, "elif", 1)) {
    goal = heap.arg(inner, 0);
    return GateMark::Elif;
  }
  return GateMark::None;
}

std::string written_goal(Heap& heap, const OperatorTable& operators, Cell goal, const std::vector<VarName>& names) {
  return write_term(heap, operators, unwrap_curlies(heap, goal), lgt_write_options(), names);
}

void open_gate(Parse& parse, LgtFile& file, std::string cond) {
  LgtGate gate;
  gate.parent = parse.stack;
  gate.arms.push_back(LgtArm{std::move(cond), false});
  const int group = static_cast<int>(file.gates.size());
  file.gates.push_back(std::move(gate));
  parse.stack.push_back(LgtGuard{group, 0});
}

void next_arm(Parse& parse, LgtFile& file, std::string cond, bool otherwise) {
  if (parse.stack.empty()) {
    file.error = "incomplete_term";
    return;
  }
  LgtGate& gate = file.gates[static_cast<std::size_t>(parse.stack.back().group)];
  // else のあとには枝が続かない。endif が無いのと同じで、ファイルは読めない。
  if (!gate.arms.empty() && gate.arms.back().otherwise) {
    file.error = "incomplete_term";
    return;
  }
  parse.stack.back().arm = static_cast<int>(gate.arms.size());
  gate.arms.push_back(LgtArm{std::move(cond), otherwise});
}

void close_gate(Parse& parse, LgtFile& file) {
  if (parse.stack.empty()) {
    file.error = "incomplete_term";
    return;
  }
  parse.stack.pop_back();
}

bool take_gate(Heap& heap, const OperatorTable& operators, Cell term, const std::vector<VarName>& names, Parse& parse,
               LgtFile& file) {
  Cell goal;
  const GateMark mark = gate_mark(heap, term, goal);
  if (mark == GateMark::None) return false;
  if (mark == GateMark::Endif) {
    close_gate(parse, file);
    return true;
  }
  if (mark == GateMark::If) {
    open_gate(parse, file, written_goal(heap, operators, goal, names));
    return true;
  }
  const bool otherwise = mark == GateMark::Else;
  const std::string cond = otherwise ? std::string{} : written_goal(heap, operators, goal, names);
  next_arm(parse, file, cond, otherwise);
  return true;
}

std::string condition_of(Heap& heap, const OperatorTable& operators, Cell list, const std::vector<VarName>& names) {
  std::string text;
  list = heap.deref(list);
  while (list.tag() == Tag::Lis) {
    const Cell item = heap.deref(heap.list_head(list));
    if (functor_is(heap, item, "condition", 1)) {
      if (!text.empty()) text += ", ";
      // 連言より弱い演算子が、隣の condition と一続きにならないように括る。
      text += "(" + written_goal(heap, operators, heap.arg(item, 0), names) + ")";
    }
    list = heap.deref(heap.list_tail(list));
  }
  return text;
}

// test/1 は lgtunit で test(Name, true) と同じ。前は読まずに節として捨て、分母にも不合格にも出なかった（レビュー H-40）。
bool test_arity(const Heap& heap, Cell head, int& arity) {
  if (functor_is(heap, head, "test", 1)) {
    arity = 1;
    return true;
  }
  if (functor_is(heap, head, "test", 2)) {
    arity = 2;
    return true;
  }
  if (functor_is(heap, head, "test", 3)) {
    arity = 3;
    return true;
  }
  return false;
}

// user::目標は利用者述語。モジュール修飾を残すと、機械は :: を知らないので読めない。
Cell strip_user_scope(Heap& heap, Cell cell) { return walk_rewrite(heap, cell, true); }

std::string machine_text(Heap& heap, OperatorTable operators, Cell term, const std::vector<VarName>& names,
                         bool clause) {
  // 実行する機械の表に : と :: は無い。中置のまま書くと、節も本体も構文エラーになる。
  if (operators.define(0, Specifier::Xfy, ":") != OpResult::Ok ||
      operators.define(0, Specifier::Xfy, "::") != OpResult::Ok) {
    return write_term(heap, operators, term, lgt_write_options(), names);
  }
  // 節の前置 ^^ は load が読めない。正準形にする。本体は判定が演算子を戻す。
  if (clause && operators.define(0, Specifier::Fy, "^^") != OpResult::Ok) {
    return write_term(heap, operators, term, lgt_write_options(), names);
  }
  return write_term(heap, operators, term, lgt_write_options(), names);
}

// setup(Goal) と cleanup(Goal) は最初の 1 つだけを取る。lgtunit の parse_test_options は 2 つ目を同じ補助述語の
// 頭に単一化しようとして失敗する（レビュー M-50）。前は condition/1 しか読まず、この 2 つを黙って捨てた。
std::string option_goal(Heap& heap, const OperatorTable& operators, Cell list, const std::vector<VarName>& names,
                        std::string_view name) {
  list = heap.deref(list);
  while (list.tag() == Tag::Lis) {
    const Cell item = heap.deref(heap.list_head(list));
    // 本体と同じく user:: を外し、: と :: を機械の読める形で書く。前は書いたままにして、主の機械で構文エラーに
    // なった（レビュー R-L16）。
    if (functor_is(heap, item, name, 1)) {
      const Cell goal = strip_user_scope(heap, unwrap_curlies(heap, heap.arg(item, 0)));
      return machine_text(heap, operators, goal, names, false);
    }
    list = heap.deref(heap.list_tail(list));
  }
  return {};
}

bool dropped_import_uses(const Heap& heap, Cell term) {
  if (!functor_is(heap, term, ":-", 1)) return false;
  const Cell inner = heap.deref(heap.arg(heap.deref(term), 0));
  if (!functor_is(heap, inner, "uses", 2)) return false;
  // lgtunit は先に吸収する。残りは Logtalk の輸入で、未知の指示として load を落とす。
  return true;
}

// 節の本体の {Goal} は Logtalk でただの Prolog の呼び出しなので外す。前は外さず、呼ぶと {}/1 の existence_error に
// なった（M-50 で setup/0 を 1 回にして見えた）。外すのは呼び出しの位置だけで、DCG の --> と頭とデータの {} は残す。
Cell unwrap_rule_body(Heap& heap, Cell term) {
  term = heap.deref(term);
  if (!functor_is(heap, term, ":-", 2)) return term;
  const std::array<Cell, 2> args{heap.arg(term, 0), unwrap_curlies(heap, heap.arg(term, 1))};
  return heap.structure(heap.functor_atom(term), args);
}

void add_piece(Heap& heap, const OperatorTable& operators, Cell term, const std::vector<VarName>& names,
               const Parse& parse, LgtFile& file) {
  const Cell prepared = unwrap_rule_body(heap, strip_user_scope(heap, silence_flag(heap, term)));
  std::string text = machine_text(heap, operators, prepared, names, true);
  text += full_stop_after(text);
  text += '\n';
  if (parse.stack.empty()) file.program += text;
  file.pieces.push_back(LgtPiece{std::move(text), parse.stack});
}

void add_case(Heap& heap, const OperatorTable& operators, Cell looked, bool rule, Cell body, bool outside, int arity,
              const std::vector<VarName>& names, const Parse& parse, LgtFile& file) {
  LgtCase item;
  item.outside = outside;
  item.guard = parse.stack;
  const Cell head = heap.deref(looked);
  item.name = machine_text(heap, operators, strip_user_scope(heap, heap.arg(head, 0)), names, false);
  item.outcome = arity == 1 ? std::string{"true"}
                            : machine_text(heap, operators, strip_user_scope(heap, heap.arg(head, 1)), names, false);
  if (arity == 3) {
    item.condition = condition_of(heap, operators, heap.arg(head, 2), names);
    item.setup = option_goal(heap, operators, heap.arg(head, 2), names, "setup");
    item.cleanup = option_goal(heap, operators, heap.arg(head, 2), names, "cleanup");
  }
  const Cell goal = rule ? unwrap_curlies(heap, body) : heap.atom(heap.atoms().intern("true"));
  item.body = machine_text(heap, operators, strip_user_scope(heap, goal), names, false);
  file.cases.push_back(std::move(item));
}

void keep_term(Heap& heap, OperatorTable& operators, const ReadTerm& read, Parse& parse, LgtFile& file) {
  const Cell term = heap.deref(read.term);
  if (absorb_lgt_uses(heap, operators, term, parse.stack, file.operators)) return;
  if (dropped_import_uses(heap, term)) return;
  if (dropped_directive(heap, term)) return;
  if (take_gate(heap, operators, term, read.names, parse, file)) return;
  Cell head;
  Cell body;
  const bool rule = split_clause(heap, term, head, body);
  // lgtunit は頭を - で包んだ試験を飛ばす。項そのものの頭で決める。前は項の始まる行の頭の字で決めたので、同じ行の
  // 後ろの試験を飛ばし、行の途中や注釈の後の - test(...) を試験でない節として消した（レビュー L-43）。
  const bool outside = functor_is(heap, head, "-", 1);
  const Cell looked = outside ? strip_minus(heap, head) : head;
  int arity = 0;
  if (test_arity(heap, looked, arity)) {
    add_case(heap, operators, looked, rule, body, outside, arity, read.names, parse, file);
    return;
  }
  add_piece(heap, operators, term, read.names, parse, file);
}

// error は空かどうかだけを見て、表示しない。文面ではなく鍵の名前を入れる（ADR 0007）。
void wipe_read(LgtFile& file, std::string reason) {
  file.cases.clear();
  file.program.clear();
  file.pieces.clear();
  file.gates.clear();
  file.error = std::move(reason);
}

// 読めない項は、読み手が終止符まで進めるので飛ばして先を読む。前はファイルを不合格 1 件にして、試験が 3 件でも
// 分母が 1 になった（レビュー H-40）。読めた case は呼び手が読めなかった理由で不合格にし、原文は動かさないので捨てる。
void read_terms(Reader& reader, Heap& heap, OperatorTable& operators, LgtFile& file) {
  Parse parse;
  std::string unread;
  while (true) {
    const auto begin = reader.consumed();
    const ReadOutcome outcome = reader.next();
    if (outcome.failure) {
      if (unread.empty()) {
        unread = outcome.failure->reason == SyntaxReason::IncompleteTerm ? "incomplete_term" : "unexpected_token";
      }
      // 読み手が進まない誤りで回り続けない。
      if (reader.consumed() == begin) break;
      continue;
    }
    if (!outcome.term) break;
    keep_term(heap, operators, *outcome.term, parse, file);
    if (!file.error.empty()) {
      wipe_read(file, file.error);
      return;
    }
  }
  // endif が無いと、選ばなかった枝の終わりが無く、どの case を数えるかも決まらない。ファイル全体を不合格 1 件にする。
  if (!parse.stack.empty()) {
    wipe_read(file, "incomplete_term");
    return;
  }
  if (unread.empty()) return;
  file.program.clear();
  file.pieces.clear();
  file.error = std::move(unread);
}

}  // namespace

Cell lgt_unwrap_curlies(Heap& heap, Cell cell) { return unwrap_curlies(heap, cell); }

LgtFile read_lgt_file(std::string_view source) {
  LgtFile file;
  try {
    AtomTable atoms;
    Heap heap(atoms);
    OperatorTable operators = OperatorTable::iso_core();
    // info の 1:0:0 は、: が演算子でないと項の途中で終わる。実行する機械の表には足さない。
    if (operators.define(600, Specifier::Xfy, ":") != OpResult::Ok) {
      file.error = "op_failed";
      return file;
    }
    // os::目標は図形 :: なので、読みの表だけに足す。実行する機械の表には足さない。
    if (operators.define(600, Specifier::Xfy, "::") != OpResult::Ok) {
      file.error = "op_failed";
      return file;
    }
    // ^^ を実行する機械の表に足すと current_op が変わる。読みのときだけ前置にする。
    if (operators.define(600, Specifier::Fy, "^^") != OpResult::Ok) {
      file.error = "op_failed";
      return file;
    }
    Reader reader(source, heap, operators);
    read_terms(reader, heap, operators, file);
    return file;
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    file = {};
    file.error = "heap_limit";
    return file;
  }
}

}  // namespace mosa
