// ProofRecorder の失敗診断部（ADR 0033）。否定極性、未定義述語例外の帰属判定、
// findall/bagof/setof 内部失敗の保留・昇格を担当する。proof.cpp の 800 行上限に備えて分離。
#include "proof.hpp"

#include "../machine/internal.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

namespace mosa::mcp {
namespace {

void push_unique(std::vector<std::string>& out, const std::string& item) {
  if (std::find(out.begin(), out.end(), item) == out.end()) out.push_back(item);
}

// 規則節（body != true）を 1 つも持たない述語（事実のみ、または生きた節が 0 件の空述語）なら真。
bool has_no_rule_clauses(const Predicate& predicate) {
  for (const Clause& clause : predicate.clauses) {
    if (clause.dead()) continue;
    if (clause.body && clause.body->tag != IrTag::True) return false;
  }
  return true;
}

bool is_library_pred(const Machine::Impl& machine, const Predicate& predicate) {
  const Module* mod = find_module(machine, predicate.module);
  return mod != nullptr && mod->library;
}

std::string classify_miss_reason(Machine::Impl& machine, const Goal& goal) {
  const auto [predicate, builtin] = resolve_user(machine, goal.module, goal.name, goal.arity);
  if (builtin) return "builtin_failed";
  if (predicate == nullptr || predicate->abolished) {
    return declared_only(machine, goal.module, goal.name, goal.arity) ? "no_matching_fact" : "undefined_predicate";
  }
  if (is_library_pred(machine, *predicate)) return "library_failed";
  return has_no_rule_clauses(*predicate) ? "no_matching_fact" : "no_matching_clause_head";
}

bool matches_pi(const Machine::Impl& machine, Cell term, std::uint32_t name, std::uint16_t arity) {
  term = machine.heap.deref(term);
  if (term.tag() != Tag::Str || machine.heap.functor_arity(term) != 2 ||
      machine.atoms.name(machine.heap.functor_atom(term)) != "/") {
    return false;
  }
  const Cell fn = machine.heap.deref(machine.heap.arg(term, 0));
  const Cell ar = machine.heap.deref(machine.heap.arg(term, 1));
  if (fn.tag() != Tag::Atom || static_cast<std::uint32_t>(fn.raw() >> 3) != name) return false;
  if (!is_integer_tag(ar.tag()) || ar.tag() == Tag::Big) return false;
  return machine.heap.integer_value(ar) == static_cast<std::int64_t>(arity);
}

// enter_user が生成する error(existence_error(procedure, Culprit), _) が当該ゴール自身を指すか照合する。
bool is_existence_procedure_for_goal(const Machine::Impl& machine, const Cell* ball, const Goal& goal) {
  if (ball == nullptr) return false;
  const Cell outer = machine.heap.deref(*ball);
  if (outer.tag() != Tag::Str || machine.heap.functor_arity(outer) != 2 ||
      machine.atoms.name(machine.heap.functor_atom(outer)) != "error") {
    return false;
  }
  const Cell formal = machine.heap.deref(machine.heap.arg(outer, 0));
  if (formal.tag() != Tag::Str || machine.heap.functor_arity(formal) != 2 ||
      machine.atoms.name(machine.heap.functor_atom(formal)) != "existence_error") {
    return false;
  }
  const Cell type = machine.heap.deref(machine.heap.arg(formal, 0));
  if (type.tag() != Tag::Atom || machine.atoms.name(static_cast<std::uint32_t>(type.raw() >> 3)) != "procedure") {
    return false;
  }
  const Cell culprit = machine.heap.deref(machine.heap.arg(formal, 1));
  if (goal.module == machine.user_module) return matches_pi(machine, culprit, goal.name, goal.arity);
  if (culprit.tag() != Tag::Str || machine.heap.functor_arity(culprit) != 2 ||
      machine.atoms.name(machine.heap.functor_atom(culprit)) != ":") {
    return false;
  }
  const Cell mod = machine.heap.deref(machine.heap.arg(culprit, 0));
  if (mod.tag() != Tag::Atom || static_cast<std::uint32_t>(mod.raw() >> 3) != goal.module) return false;
  return matches_pi(machine, machine.heap.arg(culprit, 1), goal.name, goal.arity);
}

}  // namespace

// \+/1 と forall/2（外側および内側 '$not'/1）はいずれも Pick::Negation をスタックに積むため、
// 親フレームの直後から自フレーム手前までの Pick::Negation 数を足すだけで任意の入れ子極性を O(1) で得る。
std::size_t ProofRecorder::compute_negation_depth(const Machine::Impl& machine, std::size_t box_index,
                                                  const ActiveFrame* parent) const {
  if (!diagnose_mode_) return 0;
  std::size_t depth = parent != nullptr ? parent->negation_depth : 0;
  const std::size_t start = parent != nullptr ? parent->box_index + 1 : 0;
  const std::size_t end = std::min(box_index, machine.stack.size());
  for (std::size_t i = start; i < end; ++i) {
    if (machine.stack[i].pick == Pick::Negation) ++depth;
  }
  return depth;
}

ProofRecorder::CollectSession* ProofRecorder::find_collecting_session(std::size_t below_depth) {
  for (auto it = active_collects_.rbegin(); it != active_collects_.rend(); ++it) {
    if (it->first >= below_depth) continue;
    const auto cit = collects_.find(it->second);
    if (cit != collects_.end() && cit->second.collecting) return &cit->second;
  }
  return nullptr;
}

void ProofRecorder::append_global_failure(const FailureAttempt& item) {
  if (failures_.size() >= max_trace_nodes_) {
    trace_truncated_ = true;
    return;
  }
  failures_.push_back(item);
  if (item.reason == "no_matching_fact" || item.reason == "undefined_predicate") push_unique(missing_facts_, item.goal);
  else if (item.reason == "negation_disproved") push_unique(blocking_negations_, item.goal);
}

void ProofRecorder::flush_collect_failures(CollectSession& session) {
  if (!diagnose_mode_) return;
  if (CollectSession* outer = find_collecting_session(session.base_depth)) {
    for (const FailureAttempt& item : session.pending_failures) {
      if (outer->pending_failures.size() >= max_trace_nodes_) {
        outer->pending_truncated = true;
        break;
      }
      outer->pending_failures.push_back(item);
    }
    if (session.pending_truncated) outer->pending_truncated = true;
    return;
  }
  for (const FailureAttempt& item : session.pending_failures) append_global_failure(item);
  if (session.pending_truncated) trace_truncated_ = true;
}

void ProofRecorder::promote_aborted_collects(std::size_t box_index) {
  while (!active_collects_.empty() && active_collects_.back().first > box_index) {
    const std::uint64_t cid = active_collects_.back().second;
    active_collects_.pop_back();
    const auto cit = collects_.find(cid);
    if (cit == collects_.end()) continue;
    CollectSession session = std::move(cit->second);
    collects_.erase(cit);
    if (session.collecting) flush_collect_failures(session);
  }
}

void ProofRecorder::record_failure(std::size_t box_index, const std::string& goal, const std::string& predicate,
                                   const std::string& reason, std::size_t clause_tried) {
  if (!diagnose_mode_) return;
  FailureAttempt item{goal, predicate, reason, clause_tried};
  // 収集中の findall/bagof/setof の内部失敗は保留し、0 解失敗の bagof/setof や未捕捉例外時のみ昇格する。
  if (CollectSession* session = find_collecting_session(box_index)) {
    if (session->pending_failures.size() >= max_trace_nodes_) {
      session->pending_truncated = true;
      return;
    }
    session->pending_failures.push_back(std::move(item));
    return;
  }
  append_global_failure(item);
}

void ProofRecorder::handle_fail(Machine::Impl& machine, std::size_t box_index) {
  const std::uint64_t id = machine.stack[box_index].next;
  const auto it = frames_.find(id);
  if (it == frames_.end()) return;
  // 奇数重の否定（\+/1、forall/2 の Cond 等）の内側での失敗は否定を成功させる原因であり不足事実ではない。
  if (diagnose_mode_ && (it->second.negation_depth % 2 == 0)) {
    const ActiveFrame& frame = it->second;
    std::string reason;
    if (frame.is_negation) reason = "negation_disproved";
    else if (frame.is_builtin) reason = "builtin_failed";
    else if (frame.meta.is_library) reason = "library_failed";
    else if (frame.diag_entered_any_clause) reason = "subgoal_failed";
    else reason = classify_miss_reason(machine, read_goal(machine, machine.stack[box_index].redo_goal));
    record_failure(box_index, frame.goal_at_call, frame.meta.predicate, reason, frame.diag_last_clause);
  }
  erase_frame(id);
}

void ProofRecorder::handle_exception(Machine::Impl& machine, std::size_t box_index, const Cell* ball) {
  // この箱より上に積まれた収集セッションが例外で破壊された場合、内部の未定義例外等を先に昇格させる。
  promote_aborted_collects(box_index);
  const std::uint64_t id = machine.stack[box_index].next;
  const auto it = frames_.find(id);
  if (it == frames_.end()) return;
  if (diagnose_mode_ && (it->second.negation_depth % 2 == 0)) {
    const ActiveFrame& frame = it->second;
    const Goal goal = read_goal(machine, machine.stack[box_index].redo_goal);
    bool own_undef = false;
    if (!frame.is_builtin && !frame.is_negation && !frame.meta.is_library && !frame.diag_entered_any_clause &&
        is_existence_procedure_for_goal(machine, ball, goal)) {
      const auto [pred, builtin] = resolve_user(machine, goal.module, goal.name, goal.arity);
      own_undef = !builtin && (pred == nullptr || pred->abolished);
    }
    const std::string reason = own_undef ? "undefined_predicate" : "exception";
    record_failure(box_index, frame.goal_at_call, frame.meta.predicate, reason, frame.diag_last_clause);
  }
  erase_frame(id);
}

JsonValue ProofRecorder::failure_attempts_json() const {
  JsonValue out = JsonValue::array();
  for (const auto& item : failures_) {
    JsonValue obj = JsonValue::object();
    obj.set("goal", item.goal);
    obj.set("predicate", item.predicate);
    obj.set("reason", item.reason);
    if (item.clause_tried > 0) obj.set("clause_tried", static_cast<std::int64_t>(item.clause_tried));
    out.push(std::move(obj));
  }
  return out;
}

JsonValue ProofRecorder::missing_facts_json() const {
  JsonValue out = JsonValue::array();
  for (const auto& f : missing_facts_) out.push(f);
  return out;
}

JsonValue ProofRecorder::blocking_negations_json() const {
  JsonValue out = JsonValue::array();
  for (const auto& n : blocking_negations_) out.push(n);
  return out;
}

}  // namespace mosa::mcp
