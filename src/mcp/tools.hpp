#pragma once

// mosa-mcp が公開する 4 ツール（check_kb / reason / diagnose / what_if）の宣言（ADR 0033）。

#include "json.hpp"
#include "mcp.hpp"

#include <string>

namespace mosa::mcp {

struct ToolCallResult {
  bool invalid_params = false;
  std::string param_error;
  JsonValue payload;
};

[[nodiscard]] ToolCallResult tool_check_kb(const JsonValue& args, const McpServerConfig& config);
[[nodiscard]] ToolCallResult tool_reason(const JsonValue& args, const McpServerConfig& config);
[[nodiscard]] ToolCallResult tool_diagnose(const JsonValue& args, const McpServerConfig& config);
[[nodiscard]] ToolCallResult tool_what_if(const JsonValue& args, const McpServerConfig& config);

// reason / what_if 共通の推論実行ヘルパ。
[[nodiscard]] JsonValue run_reason_on(class McpMachine& mcp_machine, std::string_view raw_query, std::int64_t limit,
                                      bool include_proof, std::int64_t max_nodes, bool include_builtins,
                                      std::uint64_t max_steps);

}  // namespace mosa::mcp
