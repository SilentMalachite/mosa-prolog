// lgt_exec の束縛スナップショット・保存値貼り戻し・例外判定・結果変換。
// lgt_exec.cpp が 800 行上限に近づいたため分離した。

#include "lgt_exec_priv.hpp"

#include "mosa/writer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mosa::lgt_exec {
namespace {

Cell parse_saved(Machine& machine, std::string_view text, bool& ok) {
  const LgtParsed parsed = lgt_parse_term(machine, text);
  ok = parsed.ok;
  return parsed.term;
}

bool proper_list(const Heap& heap, Cell cell, std::vector<Cell>& args) {
  cell = heap.deref(cell);
  while (cell.tag() == Tag::Lis) {
    args.push_back(heap.list_head(cell));
    cell = heap.deref(heap.list_tail(cell));
  }
  if (cell.tag() != Tag::Atom) return false;
  return heap.atoms().name(static_cast<std::uint32_t>(cell.raw() >> 3)) == "[]";
}

struct SwapOut {
  Cell cell;
  bool changed;
};

Cell rebuild_swapped(Heap& heap, Cell raw, const std::vector<SwapOut>& vals, std::size_t base, std::size_t arity,
                     bool& changed) {
  changed = false;
  for (std::size_t i = base; i < vals.size(); ++i) changed = changed || vals[i].changed;
  if (!changed) return raw;
  if (raw.tag() == Tag::Lis) return heap.list(vals[base].cell, vals[base + 1].cell);
  std::vector<Cell> args;
  args.reserve(arity);
  for (std::size_t i = base; i < vals.size(); ++i) args.push_back(vals[i].cell);
  return heap.structure(heap.functor_atom(raw), args);
}

Cell swap_saved(Machine& machine, Cell root, const std::vector<VarName>& names, const std::vector<Saved>& saved) {
  if (saved.empty() || names.empty()) return machine.heap().deref(root);
  struct Frame {
    bool build;
    Cell cell;
  };
  std::unordered_set<std::uint64_t> active;
  std::vector<Frame> todo{{false, root}};
  std::vector<SwapOut> vals;
  while (!todo.empty()) {
    const auto [build, raw] = todo.back();
    todo.pop_back();
    Heap& heap = machine.heap();
    if (build) {
      active.erase(raw.raw());
      const std::size_t arity = raw.tag() == Tag::Lis ? 2 : heap.functor_arity(raw);
      const std::size_t base = vals.size() - arity;
      bool changed = false;
      const Cell res = rebuild_swapped(heap, raw, vals, base, arity, changed);
      vals.resize(base);
      vals.push_back(SwapOut{res, changed});
      continue;
    }
    const Cell cell = heap.deref(raw);
    if (heap.unbound(cell)) {
      const Saved* slot = nullptr;
      for (const VarName& v : names) {
        if (v.cell.raw() == cell.raw()) {
          slot = find_saved(saved, v.name);
          break;
        }
      }
      bool ok = false;
      const Cell term = slot != nullptr ? parse_saved(machine, slot->term, ok) : cell;
      vals.push_back(ok ? SwapOut{term, true} : SwapOut{cell, false});
    } else if ((cell.tag() != Tag::Lis && cell.tag() != Tag::Str) || !active.insert(cell.raw()).second) {
      vals.push_back(SwapOut{cell, false});
    } else {
      todo.push_back(Frame{true, cell});
      if (cell.tag() == Tag::Lis) {
        todo.push_back(Frame{false, heap.list_tail(cell)});
        todo.push_back(Frame{false, heap.list_head(cell)});
      } else {
        for (std::uint16_t i = heap.functor_arity(cell); i > 0; --i) {
          todo.push_back(Frame{false, heap.arg(cell, static_cast<std::uint16_t>(i - 1))});
        }
      }
    }
  }
  return vals.back().cell;
}

struct SavedText {
  Machine* machine = nullptr;
  const std::vector<VarName>* names = nullptr;
  const std::vector<Saved>* saved = nullptr;
};

// 読み直すと _GN が分かれる。今の演算子で読めない字面は、変数のまま残す。
WriteCut paste_saved(void* context, Cell term, std::string& out, WriteHeld& /*held*/) {
  const auto* text = static_cast<const SavedText*>(context);
  if (text == nullptr || text->machine == nullptr || term.tag() != Tag::Ref) return WriteCut::Keep;
  for (const VarName& var : *text->names) {
    if (var.cell.raw() != term.raw()) continue;
    const Saved* slot = find_saved(*text->saved, var.name);
    if (slot == nullptr) return WriteCut::Keep;
    // 未束縛のまま 1 度しか出ない変数は _ と写る。(_) を貼ると名前の変数と別の変数になり、後のゴールの束縛が名前の
    // 変数に届かない（レビュー R-M17）。名前のまま残す。別名にした変数は _A のような名前で写るので、ここに来ない。
    if (slot->term == "_") return WriteCut::Keep;
    bool ok = false;
    parse_saved(*text->machine, slot->term, ok);
    if (!ok) return WriteCut::Keep;
    out = "(" + slot->term + ")";
    return WriteCut::Swap;
  }
  return WriteCut::Keep;
}

// 字面は saved から読む。後戻りで saved を戻すと、外れた枝の ^^ の名前はそこから消えるので、読み直さない。
// 字面を名前と一緒に別に持つと、(^^file_path(foo, P), fail ; true) の後でも P が束縛されて戻った（レビュー M-54）。
void remint(Machine& machine, Env& env) {
  for (const std::string& name : env.minted) {
    const Saved* slot = find_saved(env.saved, name);
    if (slot == nullptr || slot->term.empty()) continue;
    const LgtParsed parsed = lgt_parse_term(machine, slot->term);
    if (!parsed.ok) continue;
    set_binding(env.bindings, name, parsed.term);
  }
}

bool error_ball(const Heap& heap, Cell ball, Cell formal) {
  ball = heap.deref(ball);
  const bool shaped = ball.tag() == Tag::Str && heap.functor_arity(ball) == 2 &&
                      heap.atoms().name(heap.functor_atom(ball)) == "error";
  if (!shaped) return false;
  // Context は比べない。許された Formal が実際の Formal を包摂すれば足りる。
  return lgt_subsumes(heap, formal, heap.arg(ball, 0));
}

bool expects_throw(LgtKind kind) { return kind == LgtKind::Error || kind == LgtKind::Errors || kind == LgtKind::Ball; }

// 次の query はヒープを捨てる。自由なままの Stream は別の犯人まで包摂するので、残した字面を戻す。
// errors/1 のときだけ列を歩く。error/1 の項がリストでも、候補の一つにはしない。
// ball/1 は error(Formal, _) に限らず、投げられた項そのものを包摂で比べる（judge_query の thrown_ok と同じ）。
bool thrown_expected(Machine& machine, const Env& env, const LgtWant& want) {
  // Tri::Throw は halt でも立つ。そのとき exception は空の番地なので、読むとプロセスが落ちる（レビュー C-04）。
  // 投げられた項が無ければ期待に当たらず、呼び手が halt(N) を実際として書く。
  if (env.stop.kind != StopKind::Exception) return false;
  const LgtParsed parsed = lgt_parse_term(machine, want.detail);
  if (!parsed.ok) return false;
  const Cell expected = swap_saved(machine, parsed.term, parsed.names, env.saved);
  const Heap& heap = machine.heap();
  if (want.kind == LgtKind::Ball) return lgt_subsumes(heap, expected, env.stop.exception);
  if (want.kind == LgtKind::Error) return error_ball(heap, env.stop.exception, expected);
  Cell list = heap.deref(expected);
  while (list.tag() == Tag::Lis) {
    if (error_ball(heap, env.stop.exception, heap.list_head(list))) return true;
    list = heap.deref(heap.list_tail(list));
  }
  return false;
}

}  // namespace

// 成功は呼び手が先に見る。失敗だけが No で、ほかの止まり方は Throw。
Tri stopped(StopKind kind) { return kind == StopKind::Failure ? Tri::No : Tri::Throw; }

Tri scratch_tri(LgtScratchKind kind) {
  switch (kind) {
    case LgtScratchKind::Ok: return Tri::Ok;
    case LgtScratchKind::No: return Tri::No;
    case LgtScratchKind::Stopped: return Tri::Throw;
    case LgtScratchKind::Dead: return Tri::Dead;
  }
  return Tri::Dead;
}

void remember_saved(std::vector<Saved>& saved, std::string name, std::string term) {
  if (name.empty()) return;
  for (Saved& slot : saved) {
    if (slot.name != name) continue;
    slot.term = std::move(term);
    return;
  }
  saved.push_back(Saved{std::move(name), std::move(term)});
}

const Saved* find_saved(const std::vector<Saved>& saved, std::string_view name) {
  for (const Saved& slot : saved) {
    if (slot.name == name) return &slot;
  }
  return nullptr;
}

std::string goal_with_saved(Machine& machine, std::string_view goal, const std::vector<Saved>& saved) {
  if (saved.empty()) return std::string{goal};
  const LgtParsed parsed = lgt_parse_term(machine, goal);
  if (!parsed.ok) return std::string{goal};
  SavedText text{&machine, &parsed.names, &saved};
  return write_term(machine.heap(), machine.operators(), parsed.term, lgt_write_options(), parsed.names, paste_saved,
                    &text);
}

void restore_saved(Machine& machine, Env& env) {
  for (const Saved& slot : env.saved) {
    bool found = false;
    for (const Binding& binding : env.bindings) {
      if (binding.name != slot.name) continue;
      found = true;
      break;
    }
    if (found) continue;
    bool ok = false;
    const Cell term = parse_saved(machine, slot.term, ok);
    if (!ok) continue;
    env.bindings.push_back(Binding{slot.name, term});
  }
}

// 別々に書くと、束縛をまたぐ同じ自由変数が _ になり、読み戻すと別セルになる。
void snapshot_bundle(Machine& machine, Env& env) {
  env.bundle_names.clear();
  std::vector<Cell> cells;
  cells.reserve(env.bindings.size());
  for (const Binding& binding : env.bindings) {
    env.bundle_names.push_back(binding.name);
    cells.push_back(binding.variable);
  }
  Cell tail = machine.heap().atom(machine.atoms().intern("[]"));
  for (auto it = cells.rbegin(); it != cells.rend(); ++it) tail = machine.heap().list(*it, tail);
  env.bundle = write_term(machine.heap(), machine.operators(), tail, lgt_write_options(), {});
}

void rehydrate_bindings(Machine& machine, Env& env) {
  const LgtParsed parsed = lgt_parse_term(machine, env.bundle);
  std::vector<Cell> args;
  if (!parsed.ok || !proper_list(machine.heap(), parsed.term, args) || args.size() != env.bundle_names.size()) {
    // 読めない束縛は消さない。黙って落とすと、共有を見る判定が偽のまま残る。
    env.note = "bindings";
    env.tri = Tri::Dead;
    return;
  }
  std::vector<Binding> fresh;
  fresh.reserve(args.size());
  for (std::size_t index = 0; index < args.size(); ++index) {
    fresh.push_back(Binding{env.bundle_names[index], args[index]});
  }
  env.bindings = std::move(fresh);
}

void remember_stop(Machine& machine, const Stop& stop, Env& env) {
  env.bindings = stop.bindings;
  // 決定的な成功の次も、同じ機械で入出力を続ける。選択点が残るときだけ別機械で見る。
  env.live = stop.more;
  // 束縛ごとに書くと、一度しか出ない変数が _ になり、次の == が共有を見ない。
  snapshot_bundle(machine, env);
  const LgtParsed parsed = lgt_parse_term(machine, env.bundle);
  std::vector<Cell> args;
  if (parsed.ok && proper_list(machine.heap(), parsed.term, args) && args.size() == env.bundle_names.size()) {
    for (std::size_t index = 0; index < args.size(); ++index) {
      remember_saved(env.saved, env.bundle_names[index],
                     write_term(machine.heap(), machine.operators(), args[index], lgt_write_options(), parsed.names));
    }
    return;
  }
  for (const Binding& binding : stop.bindings) {
    remember_saved(env.saved, binding.name,
                   write_term(machine.heap(), machine.operators(), binding.variable, lgt_write_options(), {}));
  }
}

// 後の問いの束縛は、その問いに出た変数だけ。前の問いで束縛した変数は字面で貼ったので出てこない。後の判定と、解を
// 開いたままスクラッチで流す問いが見るよう、写しから足す（レビュー R-L19）。前は X = 1 の X が後の variant/2 から消えた。
void remember_all(Machine& machine, const Stop& stop, Env& env) {
  remember_stop(machine, stop, env);
  restore_saved(machine, env);
}

// 印の変数を束縛と写しから消す。写しに残ると、同じ節点を次に動かすときに goal_with_saved が前の値を貼り、
// (else) = then のような query になる（レビュー RV-I02）。
void forget_marker(Env& env, const std::string& marker) {
  std::erase_if(env.saved, [&](const Saved& slot) { return slot.name == marker; });
  std::erase_if(env.bindings, [&](const Binding& binding) { return binding.name == marker; });
}

bool marker_says_else(const Machine& machine, const Env& env, const std::string& marker) {
  const Heap& heap = machine.heap();
  for (const Binding& binding : env.bindings) {
    if (binding.name != marker) continue;
    const Cell value = heap.deref(binding.variable);
    return value.tag() == Tag::Atom && heap.atoms().name(static_cast<std::uint32_t>(value.raw() >> 3)) == "else";
  }
  return false;
}

void set_binding(std::vector<Binding>& bindings, const std::string& name, Cell value) {
  for (Binding& binding : bindings) {
    if (binding.name != name) continue;
    binding.variable = value;
    return;
  }
  bindings.push_back(Binding{name, value});
}

// 値の入った出力引数を単一化すると、中の変数がいくつも束縛されうる。どれも同じく残す（レビュー M-54）。
void remember_super(Machine& machine, const LgtSuper& ran, Env& env) {
  for (const LgtBound& bound : ran.bindings) {
    // 次の query がヒープを捨てても、表明の項を文字列で残す。
    remember_saved(env.saved, bound.name,
                   write_term(machine.heap(), machine.operators(), bound.value, lgt_write_options(), {}));
    if (std::find(env.minted.begin(), env.minted.end(), bound.name) == env.minted.end()) {
      env.minted.push_back(bound.name);
    }
    set_binding(env.bindings, bound.name, bound.value);
  }
}

LgtEnd from_env(Machine& machine, LgtWant want, Env& env) {
  LgtEnd end;
  if (env.tri == Tri::Dead) return lgt_aborted();
  if (env.tri == Tri::Abort) {
    end.actual = env.note.empty() ? "assertion" : env.note;
    return end;
  }
  if (want.kind == LgtKind::False) {
    if (env.tri == Tri::Throw) end.actual = lgt_actual_of(machine, env.stop);
    else if (env.tri == Tri::No) end.pass = true;
    else end.actual = "true";
    return end;
  }
  if (env.tri == Tri::Throw) {
    if (expects_throw(want.kind) && thrown_expected(machine, env, want)) {
      end.pass = true;
      end.actual = lgt_actual_of(machine, env.stop);
      return end;
    }
    return lgt_failed_step(machine, LgtStep{false, env.stop});
  }
  if (env.tri != Tri::Ok) {
    if (want.kind == LgtKind::All && env.tri == Tri::No) end.pass = true;
    else end.actual = "fail";
    return end;
  }
  // 投げるはずの本体が成功した。lgt_finish に回すと期待の項をゴールとして走らせ、ball(true) が通る（レビュー H-37）。
  if (expects_throw(want.kind)) {
    end.actual = "true";
    return end;
  }
  restore_saved(machine, env);
  remint(machine, env);
  if (want.kind == LgtKind::True) {
    end.pass = true;
    if (want.keep) end.kept = env.saved;
    return end;
  }
  Stop synthetic;
  synthetic.kind = StopKind::Success;
  synthetic.bindings = env.bindings;
  end = lgt_finish(machine, want, synthetic);
  // 本体の束縛は字面の写しにある。cleanup(Goal) に貼る（レビュー M-50）。exists が後の解で成り立ったなら、lgt_finish は
  // その解の束縛を kept に写してある。その写しは最後の query の変数だけなので、本体の写しに重ねる。前は本体の最初の
  // 解の写しで上書きし、cleanup が成り立たなかった解を見た（レビュー RV-m03）。
  if (want.keep) {
    std::vector<Saved> kept = env.saved;
    for (const Saved& slot : end.kept) remember_saved(kept, slot.name, slot.term);
    end.kept = std::move(kept);
  }
  return end;
}

}  // namespace mosa::lgt_exec

namespace mosa {

std::vector<LgtValue> lgt_values_of(Machine& machine, const std::vector<Binding>& bindings) {
  Stop stop;
  stop.kind = StopKind::Success;
  stop.bindings = bindings;
  lgt_exec::Env env;
  lgt_exec::remember_stop(machine, stop, env);
  return env.saved;
}

std::string lgt_paste_values(Machine& machine, std::string_view goal, const std::vector<LgtValue>& values) {
  return lgt_exec::goal_with_saved(machine, goal, values);
}

}  // namespace mosa
