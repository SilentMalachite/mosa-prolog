// 表明は別機械で実行する。query は選択点も節も捨てるので使わない。
// 字面を通さずセルで写すので、Big も箱のまま渡り、大きな Big を字にする 2 乗の時間（7^7^7 で約 12 秒）を払わない。
// ゴールと同じセル写しで節を載せる。
// テスト: tests/cpp/bigint_copy_test.cpp の check_scratch（Big の節とゴールの写し）

#include "lgt_priv.hpp"
#include "mosa/heap_option.hpp"

#include "internal.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mosa {
namespace {

Cell copy_atom(Impl& dst, const Impl& src, Cell cell) {
  const auto name = src.atoms.name(static_cast<std::uint32_t>(cell.raw() >> 3));
  return dst.heap.atom(dst.atoms.intern(name));
}

Cell copy_number(Impl& dst, const Impl& src, Cell cell) {
  if (cell.tag() == Tag::Float) return dst.heap.floating(src.heap.float_value(cell));
  if (cell.tag() == Tag::Big) return dst.heap.big(src.heap.big_value(cell));
  return dst.heap.integer(src.heap.integer_value(cell));
}

struct CopyTask {
  bool build = false;
  Cell cell{};
  Cell hole{};
};

void build_copied(Impl& src, Impl& dst, const CopyTask& task, std::vector<Cell>& values) {
  Cell real;
  if (task.cell.tag() == Tag::Lis) {
    const Cell tail = values.back();
    values.pop_back();
    const Cell head = values.back();
    values.pop_back();
    real = dst.heap.list(head, tail);
  } else {
    const auto arity = src.heap.functor_arity(task.cell);
    const std::size_t base = values.size() - arity;
    const auto name = src.atoms.name(src.heap.functor_atom(task.cell));
    real = dst.heap.structure(dst.atoms.intern(name), std::span<const Cell>(values.data() + base, arity));
    values.resize(base);
  }
  dst.heap.bind(task.hole, real);
  values.push_back(task.hole);
}

// 1 MiB のスタックで深い項や長いリストを写せるよう明示的スタックで反復し、共有・循環も O(1) の表で辿る（ADR 0011）。
Cell copy_goal(Impl& src, Impl& dst, Cell root, std::unordered_map<std::uint64_t, Cell>& seen) {
  std::vector<CopyTask> todo{{false, root, {}}};
  std::vector<Cell> values;
  while (!todo.empty()) {
    const CopyTask task = todo.back();
    todo.pop_back();
    if (task.build) {
      build_copied(src, dst, task, values);
      continue;
    }
    const Cell cell = src.heap.deref(task.cell);
    if (src.heap.unbound(cell)) {
      const auto [it, fresh] = seen.emplace(cell.raw(), Cell{});
      if (fresh) it->second = dst.heap.fresh_ref();
      values.push_back(it->second);
    } else if (cell.tag() == Tag::Atom) {
      values.push_back(copy_atom(dst, src, cell));
    } else if (is_integer_tag(cell.tag()) || cell.tag() == Tag::Float) {
      // Big を下の空のセルにすると、写した節とゴールが黙って別の項になる（ADR 0025）。
      values.push_back(copy_number(dst, src, cell));
    } else if (cell.tag() != Tag::Lis && cell.tag() != Tag::Str) {
      values.push_back(Cell{});
    } else {
      const auto [it, fresh] = seen.emplace(cell.raw(), Cell{});
      if (!fresh) {
        values.push_back(it->second);
        continue;
      }
      it->second = dst.heap.fresh_ref();
      todo.push_back(CopyTask{true, cell, it->second});
      if (cell.tag() == Tag::Lis) {
        todo.push_back(CopyTask{false, src.heap.list_tail(cell), {}});
        todo.push_back(CopyTask{false, src.heap.list_head(cell), {}});
      } else {
        for (std::uint16_t index = src.heap.functor_arity(cell); index > 0; --index) {
          todo.push_back(CopyTask{false, src.heap.arg(cell, static_cast<std::uint16_t>(index - 1)), {}});
        }
      }
    }
  }
  return values.empty() ? Cell{} : values.back();
}

Stop copied_stop(Machine& scratch, Cell goal) {
  Impl& machine = engine_impl(scratch);
  // RootScope は要らない。この run_loop は scratch の外の問い合わせの中ではなく、scratch の
  // ヒープの値で run_loop の後に読むものも無い（goal は launch までで使い終わり、水位は stack の cleanup が持つ）。
  // 元の機械は動かないので、写しの元のセルも動かない。
  Entry cleanup;
  cleanup.pick = Pick::Cleanup;
  cleanup.heap_mark = machine.heap.size();
  cleanup.trail_mark = machine.trail.slots.size();
  cleanup.extras_mark = machine.extras.size();
  machine.stack.push_back(std::move(cleanup));
  count_vectors(machine);
  const Compiled compiled = compile_goal(machine.heap, goal);
  launch(machine, compiled.term, kNoFrame, 0, compiled.env, machine.user_module);
  return run_loop(machine);
}

// 例外の項は scratch と一緒に消えるので、字面にして元の機械で読み直す。読めない項は数え違えず打ち切りにする。
LgtScratch carried_back(Machine& main, Machine& scratch, const Stop& stop) {
  LgtScratch ran;
  if (stop.kind == StopKind::Success) ran.kind = LgtScratchKind::Ok;
  if (stop.kind == StopKind::Success || stop.kind == StopKind::Failure) return ran;
  ran.kind = LgtScratchKind::Stopped;
  ran.stop.kind = stop.kind;
  ran.stop.halt_code = stop.halt_code;
  if (stop.kind != StopKind::Exception) return ran;
  const std::string text =
      write_term(scratch.heap(), scratch.operators(), stop.exception, lgt_write_options(), {});
  const LgtParsed parsed = lgt_parse_term(main, text);
  if (!parsed.ok) ran.kind = LgtScratchKind::Dead;
  ran.stop.exception = parsed.term;
  return ran;
}

bool keep_predicate(const Impl& src, const Predicate& predicate) {
  // 組込は Machine::create の分岐のまま。述語表へ重ねると二重になる。
  if (is_builtin_procedure(src, predicate.name, predicate.arity) || predicate.abolished) return false;
  return predicate.dynamic || live_count(predicate) > 0;
}

bool compile_copied(Impl& src, Impl& dst, const Clause& clause, Clause& out) {
  std::vector<Cell> slots;
  const Cell head = ir_to_term(src, clause.head, slots, false, shared_terms(clause));
  const Cell body = ir_to_term(src, *clause.body, slots, true, shared_terms(clause));
  std::unordered_map<std::uint64_t, Cell> seen;
  const Cell copied_head = copy_goal(src, dst, head, seen);
  const Cell copied_body = copy_goal(src, dst, body, seen);
  const std::array<Cell, 2> args{copied_head, copied_body};
  const Cell term = dst.heap.structure(dst.atoms.intern(":-"), args);
  // assert した節の共有の項（ADR 0022）は写した項でも共有のまま。写し先でも共有の項にしないと木に広げる（M30 の Codex
  // 敵対的レビュー 1 回目）。
  if (clause.shared) return compile_asserted(dst.heap, term, out);
  return compile_clause(dst.heap, term, out);
}

void plant_predicate(Impl& src, Impl& dst, const Predicate& predicate) {
  Predicate made;
  made.module = dst.atoms.intern(src.atoms.name(predicate.module));
  made.name = dst.atoms.intern(src.atoms.name(predicate.name));
  made.arity = predicate.arity;
  made.dynamic = predicate.dynamic;
  made.dynamic_declared = predicate.dynamic_declared;
  made.meta_declared = predicate.meta_declared;
  for (MetaArg arg : predicate.meta) {
    // None の mode はアトムの番号。複製先の表で引き直す。
    if (arg.kind == MetaArg::Kind::None) arg.mode = dst.atoms.intern(src.atoms.name(arg.mode));
    made.meta.push_back(arg);
  }
  made.seen = predicate.seen;
  for (const Clause& clause : predicate.clauses) {
    // 死んだ節は元の機械の開いた走査のためだけにある。写した先には走査が無い。
    if (clause.dead()) continue;
    Clause copied;
    if (!compile_copied(src, dst, clause, copied)) continue;
    // 写した先の番号は新しく振る。元の機械の走査の番号は写した先では使わない。世代は 0 にする。写した先は作った
    // ばかりで開いた走査が無く、これからの走査はどれも 0 以上の世代で始まって、この節を見る。
    append_clause(made, std::move(copied), 0);
  }
  if (made.clauses.empty() && !made.dynamic) return;
  add_predicate(dst, std::move(made));
}

void plant_user_clauses(Impl& src, Impl& dst) {
  const auto mark = src.heap.size();
  try {
    for (const Predicate& predicate : src.predicates) {
      if (!keep_predicate(src, predicate)) continue;
      plant_predicate(src, dst, predicate);
    }
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    // 表明の一時項だけ戻す。開いている query の水位より後ろを残さない。
    src.heap.truncate(mark);
    throw;
  }
  src.heap.truncate(mark);
}

}  // namespace

LgtScratch lgt_run_copied_goal(Machine& main, Machine& scratch, Cell goal) {
  Impl& src = engine_impl(main);
  Impl& dst = engine_impl(scratch);
  plant_user_clauses(src, dst);
  std::unordered_map<std::uint64_t, Cell> seen;
  const Cell copied = copy_goal(src, dst, goal, seen);
  return carried_back(main, scratch, copied_stop(scratch, copied));
}

}  // namespace mosa
