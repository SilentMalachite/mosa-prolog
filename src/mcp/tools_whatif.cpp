#include "tools.hpp"

#include "../machine/dcg.hpp"
#include "../machine/internal.hpp"
#include "../module/module.hpp"
#include "mosa/heap_option.hpp"
#include "mosa/reader.hpp"
#include "mosa/syntax_error.hpp"
#include "mosa/unify.hpp"
#include "sandbox.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mosa::mcp {
namespace {

bool parse_string_list_arg(const JsonValue& args, std::string_view key, std::vector<std::string>& out,
                           std::string& error) {
  const JsonValue* val = args.find(key);
  if (val == nullptr || val->is_null()) return true;
  if (!val->is_array()) {
    error = std::string{key} + " must be an array of strings";
    return false;
  }
  for (const JsonValue& item : val->as_array()) {
    if (!item.is_string()) {
      error = std::string{key} + " entries must be strings";
      return false;
    }
    out.push_back(item.as_string());
  }
  return true;
}

bool parse_optional_string(const JsonValue& args, std::string_view key, std::string& out, std::string& error) {
  const JsonValue* val = args.find(key);
  if (val == nullptr || val->is_null()) return true;
  if (!val->is_string()) {
    error = std::string{key} + " must be a string";
    return false;
  }
  out = val->as_string();
  return true;
}

bool split_clause_term(Machine::Impl& state, Cell term, Cell& head, Cell& body) {
  term = state.heap.deref(term);
  if (term.tag() == Tag::Str && state.heap.functor_arity(term) == 2 &&
      state.atoms.name(state.heap.functor_atom(term)) == ":-") {
    head = state.heap.deref(state.heap.arg(term, 0));
    body = state.heap.deref(state.heap.arg(term, 1));
    return true;
  }
  head = term;
  body = state.heap.atom(state.atoms.intern("true"));
  return false;
}

bool valid_rule_body(Machine::Impl& state, Cell term, Cell body) {
  if (state.heap.unbound(body)) return true;
  if (body.tag() != Tag::Atom && body.tag() != Tag::Str && body.tag() != Tag::Lis) return false;
  Clause compiled;
  if (!compile_clause(state.heap, term, compiled)) return false;
  return goal_leaves_all(*compiled.body, [](IrTag tag) { return !is_number_ir(tag); });
}

bool head_key_of(Machine::Impl& state, Cell head, std::uint32_t module, PredKey& key) {
  head = state.heap.deref(head);
  key.module = module;
  if (head.tag() == Tag::Atom) {
    key.name = static_cast<std::uint32_t>(head.raw() >> 3);
    key.arity = 0;
    return true;
  }
  if (head.tag() == Tag::Lis) {
    key.name = state.atoms.intern(".");
    key.arity = 2;
    return true;
  }
  if (head.tag() == Tag::Str) {
    key.name = state.heap.functor_atom(head);
    key.arity = state.heap.functor_arity(head);
    return true;
  }
  return false;
}

void unwind_trail(Trail& trail) {
  while (!trail.slots.empty()) {
    auto* slot = trail.slots.back();
    trail.slots.pop_back();
    *slot = std::bit_cast<std::uint64_t>(slot);
  }
}

bool clause_matches(Machine::Impl& state, const Clause& clause, Cell pat_head, Cell pat_body) {
  const std::size_t mark = state.heap.size();
  const std::span<const SharedTerm> shared =
      clause.shared ? std::span<const SharedTerm>{clause.shared->terms} : std::span<const SharedTerm>{};
  std::vector<Cell> slots;
  const Cell c_head = ir_to_term(state, clause.head, slots, false, shared);
  const Cell c_body =
      clause.body ? ir_to_term(state, *clause.body, slots, true, shared) : state.heap.atom(state.atoms.intern("true"));
  // trail.mark を nullptr のままにすることで、heap_mark = mark より下にある pat_head/pat_body の束縛も確実に記録・復元される。
  // 2 回目の unify には trail.slots.size() を渡し、1 回目の head 単一化で積んだトレイルを消さない。
  Trail trail;
  const bool matched = unify(state.heap, trail, 0, mark, c_head, pat_head) &&
                       unify(state.heap, trail, trail.slots.size(), mark, c_body, pat_body);
  unwind_trail(trail);
  state.heap.truncate(mark);
  return matched;
}

bool is_builtin_or_system(const Machine::Impl& state, const PredKey& key) {
  return key.module == state.system_module || is_builtin_procedure(state, key.name, key.arity) ||
         neck_static(state, key.name, key.arity);
}

bool apply_remove_predicates(McpMachine& mcp, const std::vector<std::string>& specs, std::size_t& removed,
                             std::string& error) {
  Machine::Impl& state = mcp.impl();
  for (const std::string& raw : specs) {
    const NormalizedTerm normalized = normalize_term_text(state, raw);
    if (normalized.text.empty()) {
      error = "invalid predicate indicator: " + raw;
      return false;
    }
    const std::size_t mark = state.heap.size();
    Reader reader(normalized.text, state.heap, op_view(state, mcp.kb_module()), current_double_quotes(state),
                  &state.char_conv);
    reader.set_conversion_end(normalized.conversion_end);
    reader.set_fullwidth(state.japanese_punct);
    const ReadOutcome parsed = reader.single();
    if (!parsed.term) {
      state.heap.truncate(mark);
      error = "invalid predicate indicator: " + raw;
      return false;
    }
    Cell term = state.heap.deref(parsed.term->term);
    std::uint32_t module = mcp.kb_module();
    PredKey key{module, 0, 0};
    // read_indicator で Name/Arity・Name//Arity・IntBox・Big・負数・kMaxArity を ISO 準拠で検証する。
    if (strip_module(state, term, module).has_value() || read_indicator(state, term, key).has_value()) {
      state.heap.truncate(mark);
      error = "invalid predicate indicator: " + raw;
      return false;
    }
    key.module = module;
    state.heap.truncate(mark);
    // モジュールから user へ取り込まれた述語も owned_pred で所有元へ解決する（別名取り込みも含む）。
    Predicate* pred = owned_pred(state, key.module, key.name, key.arity);
    if (is_builtin_or_system(state, key)) {
      error = "cannot remove built-in or system predicate: " + raw;
      return false;
    }
    if (pred != nullptr && !pred->abolished) {
      removed += pred->live;
      // 静的述語も未定義状態（abolish 相当）にして current_predicate/1 や unknown=error と整合させる。
      abolish_stale(state, {key}, {});
    }
    // 宣言のみで節 0 件の multifile / discontiguous 述語も宣言表から外し未定義へ戻す。
    std::erase_if(state.declared, [key](const SharedPred& item) {
      return item.module == key.module && item.name == key.name && item.arity == key.arity;
    });
  }
  return true;
}

bool parse_clause_pattern(McpMachine& mcp, const std::string& raw, Cell& pat_head, Cell& pat_body, PredKey& key,
                          Predicate*& pred, std::string& error) {
  Machine::Impl& state = mcp.impl();
  const NormalizedTerm norm = normalize_term_text(state, raw);
  if (norm.text.empty()) {
    error = "invalid clause in remove_clauses: empty";
    return false;
  }
  Reader reader(norm.text, state.heap, op_view(state, mcp.kb_module()), current_double_quotes(state), &state.char_conv);
  reader.set_conversion_end(norm.conversion_end);
  reader.set_fullwidth(state.japanese_punct);
  const ReadOutcome parsed = reader.single();
  if (parsed.failure) {
    error = "invalid clause in remove_clauses: " + message_text(state, syntax_key(parsed.failure->reason));
    return false;
  }
  if (!parsed.term) {
    error = "invalid clause in remove_clauses";
    return false;
  }
  Cell term = parsed.term->term;
  if (is_rule_arrow(state.heap, term)) {
    const DcgOut translated = dcg_rule(state, term);
    if (translated.formal) {
      error = "invalid DCG rule in remove_clauses";
      return false;
    }
    term = translated.term;
  }
  std::uint32_t module = mcp.kb_module();
  if (strip_clause(state, term, module).has_value()) {
    error = "invalid module qualifier in remove_clauses";
    return false;
  }
  // load.cpp と同じく M:(H --> B) や M:(:- G) は節として受理しない。
  if (is_rule_arrow(state.heap, term) || is_directive(state.heap, term)) {
    error = "invalid clause in remove_clauses";
    return false;
  }
  const bool is_rule = split_clause_term(state, term, pat_head, pat_body);
  if (!head_key_of(state, pat_head, module, key)) {
    error = "clause head must be callable in remove_clauses";
    return false;
  }
  if (is_rule && !valid_rule_body(state, term, pat_body)) {
    error = "clause body must be callable in remove_clauses";
    return false;
  }
  pred = owned_pred(state, key.module, key.name, key.arity);
  if (is_builtin_or_system(state, key)) {
    error = "cannot remove clauses from built-in or system predicate: " + raw;
    return false;
  }
  pat_head = named_head(state, pat_head, key.name);
  return true;
}

bool apply_remove_clauses(McpMachine& mcp, const std::vector<std::string>& clauses, std::size_t& removed,
                          std::string& error) {
  Machine::Impl& state = mcp.impl();
  for (const std::string& raw : clauses) {
    const std::size_t mark = state.heap.size();
    Cell pat_head{};
    Cell pat_body{};
    PredKey key{};
    Predicate* pred = nullptr;
    if (!parse_clause_pattern(mcp, raw, pat_head, pat_body, key, pred, error)) {
      state.heap.truncate(mark);
      return false;
    }
    if (pred != nullptr && !pred->abolished) {
      std::vector<std::size_t> matched_ids;
      for (const Clause& existing : pred->clauses) {
        if (!existing.dead() && clause_matches(state, existing, pat_head, pat_body)) matched_ids.push_back(existing.id);
      }
      if (!matched_ids.empty()) {
        detach_native(state, *pred);
        for (const std::size_t id : matched_ids) erase_clause_id(*pred, id);
        removed += matched_ids.size();
        ++state.db_generation;
      }
    }
    state.heap.truncate(mark);
  }
  return true;
}

std::vector<std::string> answer_list(const JsonValue& result) {
  std::vector<std::string> out;
  const JsonValue* sols = result.find("solutions");
  if (sols == nullptr || !sols->is_array()) return out;
  for (const JsonValue& sol : sols->as_array()) {
    if (auto ans = sol.get_string("answer")) out.emplace_back(*ans);
  }
  return out;
}

void push_unique_json(std::vector<std::string>& seen, JsonValue& arr, const std::string& item) {
  if (std::find(seen.begin(), seen.end(), item) != seen.end()) return;
  seen.push_back(item);
  arr.push(item);
}

void add_diff_fields(const JsonValue& base, const JsonValue& hypo, JsonValue& out) {
  const auto b_status = base.get_string("status").value_or("");
  const auto h_status = hypo.get_string("status").value_or("");
  const auto b_ans = answer_list(base);
  const auto h_ans = answer_list(hypo);
  JsonValue gained = JsonValue::array();
  JsonValue lost = JsonValue::array();
  std::vector<std::string> seen_gained;
  std::vector<std::string> seen_lost;
  for (const auto& ans : h_ans) {
    if (std::find(b_ans.begin(), b_ans.end(), ans) == b_ans.end()) push_unique_json(seen_gained, gained, ans);
  }
  for (const auto& ans : b_ans) {
    if (std::find(h_ans.begin(), h_ans.end(), ans) == h_ans.end()) push_unique_json(seen_lost, lost, ans);
  }
  out.set("changed", b_status != h_status || b_ans != h_ans);
  out.set("gained_answers", std::move(gained));
  out.set("lost_answers", std::move(lost));
}

JsonValue make_overlay_error(std::string_view message) {
  JsonValue err = JsonValue::object();
  err.set("kind", "overlay_error");
  err.set("message", message);
  JsonValue payload = JsonValue::object();
  payload.set("status", "overlay_error");
  payload.set("error", std::move(err));
  return payload;
}

struct WhatIfRequest {
  CommonOptions opts;
  std::string raw_query;
  std::string add_src;
  std::string replace_src;
  std::vector<std::string> rem_clauses;
  std::vector<std::string> rem_preds;
  std::int64_t limit = 10;
  std::int64_t max_nodes = 500;
  bool include_proof = true;
};

JsonValue make_load_failed_payload(std::string_view query, const McpMachine& machine, const LoadStatus& loaded) {
  JsonValue payload = JsonValue::object();
  payload.set("status", load_failure_status(machine));
  payload.set("query", query);
  payload.set("error", load_error_entry(machine, loaded));
  machine.attach_stdout_fields(payload);
  return payload;
}

JsonValue make_overlay_load_error(std::string_view query, const McpMachine& machine, const LoadStatus& loaded) {
  if (machine.step_limit_hit() || machine.impl().halt_now) return make_load_failed_payload(query, machine, loaded);
  const std::string msg = loaded.message.empty() ? std::string{machine.machine().diagnostic()} : loaded.message;
  JsonValue payload = make_overlay_error(msg);
  payload.set("query", query);
  machine.attach_stdout_fields(payload);
  return payload;
}

JsonValue execute_what_if(const WhatIfRequest& req, const McpServerConfig& config,
                          std::unique_ptr<McpMachine>& active_machine) {
  active_machine = std::make_unique<McpMachine>(req.opts, config);
  const LoadStatus base_loaded = active_machine->load_kb(req.opts);
  if (!base_loaded.ok) return make_load_failed_payload(req.raw_query, *active_machine, base_loaded);
  JsonValue baseline = run_reason_on(*active_machine, req.raw_query, req.limit, req.include_proof, req.max_nodes, false,
                                     req.opts.max_steps);
  active_machine = std::make_unique<McpMachine>(req.opts, config);
  const LoadStatus hypo_loaded = active_machine->load_kb(req.opts);
  if (!hypo_loaded.ok) return make_load_failed_payload(req.raw_query, *active_machine, hypo_loaded);
  std::size_t removed_count = 0;
  std::size_t added_count = 0;
  std::string mod_err;
  if (!apply_remove_predicates(*active_machine, req.rem_preds, removed_count, mod_err) ||
      !apply_remove_clauses(*active_machine, req.rem_clauses, removed_count, mod_err)) {
    JsonValue payload = make_overlay_error(mod_err);
    payload.set("query", req.raw_query);
    active_machine->attach_stdout_fields(payload);
    return payload;
  }
  if (!req.replace_src.empty()) {
    std::size_t rep_removed = 0;
    std::size_t rep_added = 0;
    const LoadStatus rep = load_source_replace(active_machine->impl(), req.replace_src, req.opts.kb_dir, {},
                                               &rep_removed, &rep_added, active_machine->kb_module());
    if (!rep.ok) return make_overlay_load_error(req.raw_query, *active_machine, rep);
    removed_count += rep_removed;
    added_count += rep_added;
  }
  if (!req.add_src.empty()) {
    std::size_t add_added = 0;
    const LoadStatus added = load_source_overlay(active_machine->impl(), req.add_src, req.opts.kb_dir, {}, &add_added,
                                                 active_machine->kb_module());
    if (!added.ok) return make_overlay_load_error(req.raw_query, *active_machine, added);
    added_count += add_added;
  }
  JsonValue hypothetical = run_reason_on(*active_machine, req.raw_query, req.limit, req.include_proof, req.max_nodes,
                                         false, req.opts.max_steps);
  JsonValue payload = JsonValue::object();
  payload.set("status", "ok");
  payload.set("query", req.raw_query);
  payload.set("removed_clause_count", static_cast<std::int64_t>(removed_count));
  payload.set("added_clause_count", static_cast<std::int64_t>(added_count));
  add_diff_fields(baseline, hypothetical, payload);
  payload.set("baseline", std::move(baseline));
  payload.set("hypothetical", std::move(hypothetical));
  return payload;
}

}  // namespace

ToolCallResult tool_what_if(const JsonValue& args, const McpServerConfig& config) {
  WhatIfRequest req;
  std::string err;
  if (!parse_common_options(args, config, req.opts, err) || !require_string_arg(args, "query", req.raw_query, err) ||
      !parse_optional_string(args, "add_clauses", req.add_src, err) ||
      !parse_optional_string(args, "replace_clauses", req.replace_src, err) ||
      !parse_string_list_arg(args, "remove_clauses", req.rem_clauses, err) ||
      !parse_string_list_arg(args, "remove_predicates", req.rem_preds, err) ||
      !optional_int_clamped(args, "limit", 10, 1, 100, req.limit, err) ||
      !optional_bool_arg(args, "include_proof", true, req.include_proof, err) ||
      !optional_int_clamped(args, "max_proof_nodes", 500, 1, 5000, req.max_nodes, err)) {
    return {true, err, {}};
  }
  std::unique_ptr<McpMachine> active_machine;
  try {
    return {false, {}, execute_what_if(req, config, active_machine)};
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    return {false, {}, heap_limit_whatif_payload(req.raw_query, active_machine.get())};
  }
}

}  // namespace mosa::mcp
