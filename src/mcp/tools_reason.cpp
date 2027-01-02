#include "tools.hpp"

#include "../machine/internal.hpp"
#include "mosa/heap.hpp"
#include "mosa/heap_option.hpp"
#include "proof.hpp"
#include "sandbox.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace mosa::mcp {
namespace {

struct TraceGuard {
  Machine::Impl& state;
  explicit TraceGuard(Machine::Impl& s, TraceObserver* observer) : state(s) { state.trace_observer = observer; }
  ~TraceGuard() { state.trace_observer = nullptr; }
  TraceGuard(const TraceGuard&) = delete;
  TraceGuard& operator=(const TraceGuard&) = delete;
};

JsonValue make_error_response(std::string_view status, std::string_view query, const McpMachine& mcp_machine,
                              JsonValue err_obj) {
  JsonValue payload = JsonValue::object();
  payload.set("status", status);
  payload.set("query", query);
  payload.set("solution_count", static_cast<std::int64_t>(0));
  payload.set("has_more", false);
  payload.set("solutions", JsonValue::array());
  payload.set("steps", static_cast<std::int64_t>(mcp_machine.steps_used()));
  payload.set("error", std::move(err_obj));
  mcp_machine.attach_stdout_fields(payload);
  return payload;
}

JsonValue make_syntax_error_obj(const QueryCheck& check) {
  JsonValue err = JsonValue::object();
  err.set("kind", "syntax_error");
  err.set("line", static_cast<std::int64_t>(check.line));
  err.set("column", static_cast<std::int64_t>(check.column));
  err.set("message", check.message);
  return err;
}

std::string summarize_proved(bool ja, std::string_view query, std::size_t facts, std::size_t rules) {
  if (ja) {
    return std::string{query} + " は成立しました（使用した事実: " + std::to_string(facts) + "、規則: " +
           std::to_string(rules) + "）。";
  }
  return std::string{query} + " was proved (facts used: " + std::to_string(facts) + ", rules used: " +
         std::to_string(rules) + ").";
}

std::string summarize_disproved(bool ja, std::string_view query, std::size_t missing, std::size_t negs,
                                std::size_t attempts) {
  if (ja) {
    return std::string{query} + " は不成立でした（不足の可能性がある事実/述語: " + std::to_string(missing) +
           "、否定による阻害: " + std::to_string(negs) + "、失敗試行: " + std::to_string(attempts) + "）。";
  }
  return std::string{query} + " was disproved (missing facts/predicates: " + std::to_string(missing) +
         ", blocking negations: " + std::to_string(negs) + ", failed attempts: " + std::to_string(attempts) + ").";
}

std::string summarize_stopped(bool ja, std::string_view query, std::string_view status) {
  if (status == "step_limit_exceeded") {
    return ja ? std::string{query} + " の診断は推論ステップ上限に達したため中断しました。"
              : "Diagnosis of " + std::string{query} + " stopped because the step limit was exceeded.";
  }
  if (status == "heap_limit_exceeded") {
    return ja ? std::string{query} + " の診断はヒープ上限に達したため中断しました。"
              : "Diagnosis of " + std::string{query} + " stopped because the heap limit was exceeded.";
  }
  if (status == "exception") {
    return ja ? std::string{query} + " の診断は例外の送出により中断しました。"
              : "Diagnosis of " + std::string{query} + " stopped due to an exception.";
  }
  if (status == "halted") {
    return ja ? std::string{query} + " の診断は halt の呼び出しにより中断しました。"
              : "Diagnosis of " + std::string{query} + " stopped because halt was called.";
  }
  return ja ? std::string{query} + " の診断は中断しました。" : "Diagnosis of " + std::string{query} + " was aborted.";
}

struct RunOutcome {
  std::string status;
  bool has_more = false;
  JsonValue solutions = JsonValue::array();
  JsonValue error;
  bool has_error = false;
};

void record_stop_status(McpMachine& mcp_machine, const Stop& stop, RunOutcome& out) {
  out.has_more = false;
  if (stop.kind == StopKind::Failure) {
    out.status = out.solutions.as_array().empty() ? "false" : "proved";
  } else if (stop.kind == StopKind::Exception) {
    out.status = "exception";
    out.error = format_exception_json(mcp_machine.machine(), stop);
    out.has_error = true;
  } else if (stop.kind == StopKind::Halt) {
    out.status = "halted";
    out.error = JsonValue::object();
    out.error.set("code", static_cast<std::int64_t>(stop.halt_code));
    out.has_error = true;
  } else {
    out.status = mcp_machine.step_limit_hit() ? "step_limit_exceeded" : "aborted";
  }
}

RunOutcome collect_solutions(McpMachine& mcp_machine, std::string_view normalized, std::size_t conversion_end,
                             std::string_view raw_query, std::int64_t limit, ProofRecorder* recorder) {
  RunOutcome out;
  try {
    Stop stop;
    {
      TraceGuard guard(mcp_machine.impl(), recorder);
      stop = query_text(mcp_machine.machine(), normalized, conversion_end);
      while (stop.kind == StopKind::Success) {
        JsonValue sol = JsonValue::object();
        append_solution_fields(mcp_machine.machine(), stop, sol);
        if (recorder != nullptr) {
          sol.set("proof", recorder->snapshot_proof_json(raw_query));
          sol.set("facts_used", recorder->facts_used_json());
          sol.set("rules_used", recorder->rules_used_json());
        }
        out.solutions.push(std::move(sol));
        out.has_more = stop.more;
        if (static_cast<std::int64_t>(out.solutions.as_array().size()) >= limit || !stop.more) {
          out.status = "proved";
          break;
        }
        stop = mcp_machine.machine().next();
      }
    }
    if (out.status == "proved") {
      // limit 打ち切り後も setup_call_cleanup/3 の後始末を実行する（ADR 0016）。証明採取後かつ観測解除後に閉じる。
      if (has_cleanup_entries(mcp_machine.impl(), 0)) {
        const Stop closed = close_query(mcp_machine.impl());
        if (closed.kind == StopKind::Exception || closed.kind == StopKind::Halt || closed.kind == StopKind::Abort) {
          record_stop_status(mcp_machine, closed, out);
        }
      }
      return out;
    }
    record_stop_status(mcp_machine, stop, out);
  } catch (const ResourceLimit& lim) {
    out.status = "heap_limit_exceeded";
    out.has_more = false;
    out.error = JsonValue::object();
    out.error.set("kind", "heap_limit_exceeded");
    out.error.set("message", std::string{lim.what()});
    out.has_error = true;
  }
  return out;
}

bool parse_diagnose_mode(const JsonValue& args, std::string& mode, std::string& error) {
  const JsonValue* val = args.find("mode");
  if (val == nullptr || val->is_null()) {
    mode = "auto";
    return true;
  }
  if (!val->is_string()) {
    error = "mode must be a string";
    return false;
  }
  const std::string& s = val->as_string();
  if (s == "auto" || s == "why" || s == "why_not" || s == "what_needs") {
    mode = s;
    return true;
  }
  error = "mode must be 'auto', 'why', 'why_not', or 'what_needs'";
  return false;
}

void fill_diagnose_result(const McpMachine& mcp_machine, std::string_view raw_query, std::string_view mode,
                          const RunOutcome& outcome, const ProofRecorder& recorder, JsonValue& payload) {
  if (outcome.status == "proved") {
    const JsonValue& first = outcome.solutions.as_array().front();
    const JsonValue* facts = first.find("facts_used");
    const JsonValue* rules = first.find("rules_used");
    const std::size_t n_facts = facts != nullptr ? facts->as_array().size() : 0;
    const std::size_t n_rules = rules != nullptr ? rules->as_array().size() : 0;
    payload.set("status", "proved");
    payload.set("mode_used", "why");
    if (const auto* ans = first.find("answer")) payload.set("answer", *ans);
    if (const auto* binds = first.find("bindings")) payload.set("bindings", *binds);
    if (const auto* proof = first.find("proof")) payload.set("proof", *proof);
    if (facts != nullptr) payload.set("facts_used", *facts);
    if (rules != nullptr) payload.set("rules_used", *rules);
    payload.set("summary", summarize_proved(mcp_machine.is_ja(), raw_query, n_facts, n_rules));
    return;
  }
  JsonValue attempts = recorder.failure_attempts_json();
  JsonValue missing = recorder.missing_facts_json();
  JsonValue negs = recorder.blocking_negations_json();
  payload.set("status", outcome.status == "false" ? "disproved" : outcome.status);
  payload.set("mode_used", mode == "what_needs" ? "what_needs" : "why_not");
  if (outcome.status == "false") {
    payload.set("summary", summarize_disproved(mcp_machine.is_ja(), raw_query, missing.as_array().size(),
                                               negs.as_array().size(), attempts.as_array().size()));
  } else {
    payload.set("summary", summarize_stopped(mcp_machine.is_ja(), raw_query, outcome.status));
  }
  payload.set("failed_attempts", std::move(attempts));
  payload.set("missing_facts", std::move(missing));
  payload.set("blocking_negations", std::move(negs));
  payload.set("trace_truncated", recorder.trace_truncated());
  if (outcome.has_error) payload.set("error", outcome.error);
}

}  // namespace

JsonValue run_reason_on(McpMachine& mcp_machine, std::string_view raw_query, std::int64_t limit, bool include_proof,
                        std::int64_t max_nodes, bool include_builtins, std::uint64_t max_steps) {
  const QueryCheck check = prepare_query(mcp_machine, raw_query);
  if (!check.ok) {
    return make_error_response("syntax_error", raw_query, mcp_machine, make_syntax_error_obj(check));
  }
  ProofRecorder recorder(static_cast<std::size_t>(max_nodes), include_builtins, false);
  mcp_machine.reset_steps(max_steps);
  RunOutcome outcome = collect_solutions(mcp_machine, check.normalized, check.conversion_end, raw_query, limit,
                                         include_proof ? &recorder : nullptr);
  JsonValue payload = JsonValue::object();
  payload.set("status", outcome.status);
  payload.set("query", raw_query);
  payload.set("solution_count", static_cast<std::int64_t>(outcome.solutions.as_array().size()));
  payload.set("has_more", outcome.has_more);
  payload.set("solutions", std::move(outcome.solutions));
  payload.set("steps", static_cast<std::int64_t>(mcp_machine.steps_used()));
  if (outcome.has_error) payload.set("error", std::move(outcome.error));
  mcp_machine.attach_stdout_fields(payload);
  return payload;
}

ToolCallResult tool_reason(const JsonValue& args, const McpServerConfig& config) {
  CommonOptions opts;
  std::string err;
  std::string raw_query;
  std::int64_t limit = 10;
  std::int64_t max_nodes = 500;
  bool include_proof = true;
  bool include_builtins = false;
  if (!parse_common_options(args, config, opts, err) || !require_string_arg(args, "query", raw_query, err) ||
      !optional_int_clamped(args, "limit", 10, 1, 100, limit, err) ||
      !optional_bool_arg(args, "include_proof", true, include_proof, err) ||
      !optional_int_clamped(args, "max_proof_nodes", 500, 1, 5000, max_nodes, err) ||
      !optional_bool_arg(args, "include_builtins", false, include_builtins, err)) {
    return {true, err, {}};
  }
  std::unique_ptr<McpMachine> mcp_machine;
  try {
    mcp_machine = std::make_unique<McpMachine>(opts, config);
    const LoadStatus loaded = mcp_machine->load_kb(opts);
    if (!loaded.ok) {
      return {false, {},
              make_error_response(load_failure_status(*mcp_machine), raw_query, *mcp_machine,
                                  load_error_entry(*mcp_machine, loaded))};
    }
    return {false, {},
            run_reason_on(*mcp_machine, raw_query, limit, include_proof, max_nodes, include_builtins, opts.max_steps)};
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    return {false, {}, heap_limit_query_payload(raw_query, mcp_machine.get())};
  }
}

ToolCallResult tool_diagnose(const JsonValue& args, const McpServerConfig& config) {
  CommonOptions opts;
  std::string err;
  std::string raw_query;
  std::string mode;
  std::int64_t max_trace = 200;
  std::int64_t max_nodes = 500;
  if (!parse_common_options(args, config, opts, err) || !require_string_arg(args, "query", raw_query, err) ||
      !parse_diagnose_mode(args, mode, err) ||
      !optional_int_clamped(args, "max_trace_nodes", 200, 1, 2000, max_trace, err) ||
      !optional_int_clamped(args, "max_proof_nodes", 500, 1, 5000, max_nodes, err)) {
    return {true, err, {}};
  }
  std::unique_ptr<McpMachine> mcp_machine;
  try {
    mcp_machine = std::make_unique<McpMachine>(opts, config);
    const LoadStatus loaded = mcp_machine->load_kb(opts);
    if (!loaded.ok) {
      return {false, {},
              make_error_response(load_failure_status(*mcp_machine), raw_query, *mcp_machine,
                                  load_error_entry(*mcp_machine, loaded))};
    }
    const QueryCheck check = prepare_query(*mcp_machine, raw_query);
    if (!check.ok) {
      return {false, {}, make_error_response("syntax_error", raw_query, *mcp_machine, make_syntax_error_obj(check))};
    }
    ProofRecorder recorder(static_cast<std::size_t>(max_nodes), false, true, static_cast<std::size_t>(max_trace));
    mcp_machine->reset_steps(opts.max_steps);
    RunOutcome outcome =
        collect_solutions(*mcp_machine, check.normalized, check.conversion_end, raw_query, 1, &recorder);
    JsonValue payload = JsonValue::object();
    payload.set("query", raw_query);
    payload.set("steps", static_cast<std::int64_t>(mcp_machine->steps_used()));
    fill_diagnose_result(*mcp_machine, raw_query, mode, outcome, recorder, payload);
    mcp_machine->attach_stdout_fields(payload);
    return {false, {}, std::move(payload)};
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    return {false, {}, heap_limit_diagnose_payload(raw_query, mode, mcp_machine.get())};
  }
}

}  // namespace mosa::mcp
