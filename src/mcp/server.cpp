#include "mcp.hpp"

#include "json.hpp"
#include "mosa/heap_option.hpp"
#include "mosa/version.hpp"
#include "sandbox.hpp"
#include "tools.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <iostream>
#include <string>
#include <string_view>

namespace mosa {
namespace {

using mcp::JsonValue;

constexpr std::string_view kLatestProtocol = "2025-06-18";
constexpr std::string_view kFallbackProtocol = "2025-03-26";
constexpr std::string_view kLegacyProtocol = "2024-11-05";

std::string negotiate_protocol(std::string_view requested) {
  if (requested == kLatestProtocol || requested == kFallbackProtocol || requested == kLegacyProtocol) {
    return std::string{requested};
  }
  return std::string{kFallbackProtocol};
}

JsonValue make_prop(std::string_view type, std::string_view desc) {
  JsonValue obj = JsonValue::object();
  obj.set("type", type);
  obj.set("description", desc);
  return obj;
}

JsonValue make_string_array_prop(std::string_view desc) {
  JsonValue prop = make_prop("array", desc);
  JsonValue items = JsonValue::object();
  items.set("type", "string");
  prop.set("items", std::move(items));
  return prop;
}

JsonValue make_enum_prop(std::string_view desc, std::initializer_list<std::string_view> values) {
  JsonValue obj = make_prop("string", desc);
  JsonValue arr = JsonValue::array();
  for (std::string_view v : values) arr.push(v);
  obj.set("enum", std::move(arr));
  return obj;
}

void add_common_schema_props(JsonValue& props) {
  props.set("kb", make_prop("string", "ISO Prolog knowledge base source (UTF-8, Japanese identifiers supported)."));
  props.set("kb_file", make_prop("string", "Path to a Prolog file inside --allow-dir (exclusive with kb)."));
  props.set("japanese_punctuation", make_prop("boolean", "Enable full-width punctuation mode (default: false)."));
  props.set("message_language", make_enum_prop("Diagnostic/summary language ('ja' or 'en').", {"ja", "en"}));
  props.set("max_steps", make_prop("integer", "Maximum inference steps (1..10000000, default: server default)."));
  props.set("heap_max_mib", make_prop("integer", "Heap limit in MiB (capped by server --heap-max)."));
}

JsonValue make_tool_annotations() {
  JsonValue ann = JsonValue::object();
  ann.set("readOnlyHint", true);
  ann.set("destructiveHint", false);
  ann.set("idempotentHint", true);
  ann.set("openWorldHint", false);
  return ann;
}

JsonValue make_tool(std::string_view name, std::string_view description, JsonValue props,
                    std::initializer_list<std::string_view> required) {
  JsonValue schema = JsonValue::object();
  schema.set("type", "object");
  schema.set("properties", std::move(props));
  if (required.size() > 0) {
    JsonValue req = JsonValue::array();
    for (std::string_view r : required) req.push(r);
    schema.set("required", std::move(req));
  }
  JsonValue tool = JsonValue::object();
  tool.set("name", name);
  tool.set("description", description);
  tool.set("inputSchema", std::move(schema));
  tool.set("annotations", make_tool_annotations());
  return tool;
}

JsonValue build_check_tool() {
  JsonValue props = JsonValue::object();
  add_common_schema_props(props);
  return make_tool("check_kb",
                   "Validate an ISO Prolog knowledge base (syntax, singletons, undefined calls/exports).",
                   std::move(props), {});
}

JsonValue build_reason_tool() {
  JsonValue props = JsonValue::object();
  add_common_schema_props(props);
  props.set("query", make_prop("string", "Prolog query to prove against the knowledge base."));
  props.set("limit", make_prop("integer", "Maximum number of solutions to return (1..100, default: 10)."));
  props.set("include_proof", make_prop("boolean", "Include exact derivation proof trees (default: true)."));
  props.set("max_proof_nodes", make_prop("integer", "Maximum nodes per proof tree (1..5000, default: 500)."));
  props.set("include_builtins", make_prop("boolean", "Include built-in predicates in proof trees (default: false)."));
  return make_tool("reason",
                   "Deterministically prove a Prolog query and return bindings, false, and proof trees.",
                   std::move(props), {"query"});
}

JsonValue build_diagnose_tool() {
  JsonValue props = JsonValue::object();
  add_common_schema_props(props);
  props.set("query", make_prop("string", "Prolog query to diagnose."));
  props.set("mode", make_enum_prop("Diagnosis mode.", {"auto", "why", "why_not", "what_needs"}));
  props.set("max_trace_nodes", make_prop("integer", "Maximum failed attempts recorded (1..2000, default: 200)."));
  props.set("max_proof_nodes", make_prop("integer", "Maximum nodes in proof tree when proved (default: 500)."));
  return make_tool("diagnose",
                   "Explain why a query succeeded (proof tree) or failed (missing facts, blocking negations).",
                   std::move(props), {"query"});
}

JsonValue build_whatif_tool() {
  JsonValue props = JsonValue::object();
  add_common_schema_props(props);
  props.set("query", make_prop("string", "Prolog query to compare before and after hypothetical changes."));
  props.set("add_clauses", make_prop("string", "Prolog clauses to append without replacing existing clauses."));
  props.set("remove_clauses", make_string_array_prop("Clause strings to remove by matching head/body."));
  props.set("remove_predicates",
            make_string_array_prop("Predicate indicators (name/arity or mod:name/arity) to remove."));
  props.set("replace_clauses", make_prop("string", "Prolog clauses replacing matching predicates."));
  props.set("limit", make_prop("integer", "Maximum solutions for baseline/hypothetical (1..100, default: 10)."));
  props.set("include_proof", make_prop("boolean", "Include proof trees for both runs (default: true)."));
  props.set("max_proof_nodes", make_prop("integer", "Maximum nodes per proof tree (1..5000, default: 500)."));
  return make_tool("what_if",
                   "Run counterfactual reasoning by comparing a baseline KB against temporary clause changes.",
                   std::move(props), {"query"});
}

JsonValue build_tools_list() {
  JsonValue tools = JsonValue::array();
  tools.push(build_check_tool());
  tools.push(build_reason_tool());
  tools.push(build_diagnose_tool());
  tools.push(build_whatif_tool());
  JsonValue result = JsonValue::object();
  result.set("tools", std::move(tools));
  return result;
}

JsonValue jsonrpc_result(const JsonValue& id, JsonValue result) {
  JsonValue resp = JsonValue::object();
  resp.set("jsonrpc", "2.0");
  resp.set("id", id);
  resp.set("result", std::move(result));
  return resp;
}

JsonValue jsonrpc_error(const JsonValue& id, std::int64_t code, std::string_view message) {
  JsonValue err = JsonValue::object();
  err.set("code", code);
  err.set("message", message);
  JsonValue resp = JsonValue::object();
  resp.set("jsonrpc", "2.0");
  resp.set("id", id);
  resp.set("error", std::move(err));
  return resp;
}

JsonValue handle_initialize(const JsonValue& params, std::string& protocol) {
  std::string_view requested = kFallbackProtocol;
  if (params.is_object()) {
    if (auto pv = params.get_string("protocolVersion")) requested = *pv;
  }
  protocol = negotiate_protocol(requested);
  JsonValue caps = JsonValue::object();
  JsonValue tools_cap = JsonValue::object();
  tools_cap.set("listChanged", false);
  caps.set("tools", std::move(tools_cap));
  JsonValue info = JsonValue::object();
  info.set("name", "mosa-prolog");
  info.set("version", std::to_string(kVersionMajor) + "." + std::to_string(kVersionMinor) + "." +
                          std::to_string(kVersionPatch));
  JsonValue result = JsonValue::object();
  result.set("protocolVersion", protocol);
  result.set("capabilities", std::move(caps));
  result.set("serverInfo", std::move(info));
  result.set("instructions",
             "Mosa Prolog provides deterministic, auditable ISO Prolog reasoning. "
             "Use check_kb to verify rules, reason to prove queries with proof trees, "
             "diagnose to inspect why/why_not, and what_if for counterfactual checks.");
  return result;
}

JsonValue handle_tool_call(const JsonValue& id, const JsonValue& params, const McpServerConfig& config,
                           std::string_view protocol) {
  if (!params.is_object()) return jsonrpc_error(id, -32602, "params must be an object");
  const auto name = params.get_string("name");
  if (!name) return jsonrpc_error(id, -32602, "missing tool name");
  const JsonValue empty_args = JsonValue::object();
  const JsonValue* raw_args = params.find("arguments");
  const JsonValue& args = raw_args != nullptr ? *raw_args : empty_args;
  mcp::ToolCallResult outcome;
  try {
    if (*name == "check_kb") outcome = mcp::tool_check_kb(args, config);
    else if (*name == "reason") outcome = mcp::tool_reason(args, config);
    else if (*name == "diagnose") outcome = mcp::tool_diagnose(args, config);
    else if (*name == "what_if") outcome = mcp::tool_what_if(args, config);
    else return jsonrpc_error(id, -32602, "unknown tool");
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    if (*name == "check_kb") outcome.payload = mcp::heap_limit_check_payload();
    else if (*name == "diagnose") outcome.payload = mcp::heap_limit_diagnose_payload("", "auto");
    else if (*name == "what_if") outcome.payload = mcp::heap_limit_whatif_payload("");
    else outcome.payload = mcp::heap_limit_query_payload("");
  }
  if (outcome.invalid_params) return jsonrpc_error(id, -32602, outcome.param_error);
  JsonValue content = JsonValue::array();
  JsonValue text_item = JsonValue::object();
  text_item.set("type", "text");
  text_item.set("text", mcp::dump_json(outcome.payload));
  content.push(std::move(text_item));
  JsonValue result = JsonValue::object();
  result.set("content", std::move(content));
  result.set("isError", false);
  if (protocol == kLatestProtocol) result.set("structuredContent", std::move(outcome.payload));
  return jsonrpc_result(id, std::move(result));
}

void write_line(std::ostream& out, const JsonValue& msg) {
  out << mcp::dump_json(msg) << '\n';
  out.flush();
}

bool is_valid_rpc_id(const JsonValue& id) noexcept {
  return id.is_null() || id.is_int() || id.is_double() || id.is_string();
}

// 1 行あたりの上限バイト数で保護しつつ改行区切りで読み込む。超過行は改行まで読み捨てて too_long=true とする。
bool read_rpc_line(std::istream& in, std::string& line, std::size_t max_bytes, bool& too_long) {
  line.clear();
  too_long = false;
  std::array<char, 4096> buf{};
  bool read_any = false;
  while (in.getline(buf.data(), static_cast<std::streamsize>(buf.size()), '\n') || in.gcount() > 0) {
    read_any = true;
    const auto got = static_cast<std::size_t>(in.gcount());
    const bool hit_newline = !in.fail() && !in.eof();
    const std::size_t len = hit_newline ? got - 1 : got;
    if (!too_long) {
      if (len > max_bytes - line.size()) {
        too_long = true;
        line.clear();
      } else {
        line.append(buf.data(), len);
      }
    }
    if (hit_newline || in.eof()) break;
    if (in.fail()) in.clear();
  }
  return read_any;
}

void dispatch_rpc_message(std::ostream& out, const JsonValue& msg, const McpServerConfig& config,
                          std::string& protocol) {
  if (!msg.is_object()) {
    write_line(out, jsonrpc_error(nullptr, -32600, "Invalid Request"));
    return;
  }
  const JsonValue* raw_id = msg.find("id");
  const bool bad_id = raw_id != nullptr && !is_valid_rpc_id(*raw_id);
  const JsonValue err_id = (raw_id != nullptr && !bad_id) ? *raw_id : JsonValue(nullptr);
  if (bad_id || msg.get_string("jsonrpc") != "2.0") {
    write_line(out, jsonrpc_error(err_id, -32600, "Invalid Request"));
    return;
  }
  const auto method = msg.get_string("method");
  if (!method) {
    write_line(out, jsonrpc_error(err_id, -32600, "Invalid Request"));
    return;
  }
  // 通知（id なし）は応答を返さない。
  if (raw_id == nullptr) return;
  const JsonValue empty = JsonValue::object();
  const JsonValue* params_ptr = msg.find("params");
  if (params_ptr != nullptr && !params_ptr->is_object() && !params_ptr->is_array()) {
    write_line(out, jsonrpc_error(*raw_id, -32600, "Invalid Request"));
    return;
  }
  const JsonValue& params = params_ptr != nullptr ? *params_ptr : empty;
  if (*method == "initialize") write_line(out, jsonrpc_result(*raw_id, handle_initialize(params, protocol)));
  else if (*method == "ping") write_line(out, jsonrpc_result(*raw_id, JsonValue::object()));
  else if (*method == "tools/list") write_line(out, jsonrpc_result(*raw_id, build_tools_list()));
  else if (*method == "tools/call") write_line(out, handle_tool_call(*raw_id, params, config, protocol));
  else write_line(out, jsonrpc_error(*raw_id, -32601, "Method not found"));
}

}  // namespace

int run_mcp_stdio(std::istream& in, std::ostream& out, const McpServerConfig& config) {
  std::string protocol{kFallbackProtocol};
  const std::size_t max_bytes =
      config.max_line_bytes > 0 ? config.max_line_bytes
                                : std::max(kDefaultMaxRpcLineBytes, heap_byte_budget(config.heap_limit));
  std::string line;
  bool too_long = false;
  while (read_rpc_line(in, line, max_bytes, too_long)) {
    if (too_long) {
      write_line(out, jsonrpc_error(nullptr, -32600, "Request too large"));
      continue;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    const mcp::JsonParseResult parsed = mcp::parse_json(line);
    if (!parsed.value) {
      write_line(out, jsonrpc_error(nullptr, -32700, "Parse error"));
      continue;
    }
    dispatch_rpc_message(out, *parsed.value, config, protocol);
  }
  return 0;
}

}  // namespace mosa
