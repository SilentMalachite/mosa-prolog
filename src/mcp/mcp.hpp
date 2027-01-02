#pragma once

// mosa-mcp サーバの内部入口（ADR 0033）。stdio 上で改行区切り JSON-RPC 2.0 の MCP メッセージを処理する。

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <vector>

namespace mosa {

// heap_limit は Machine::create と同じ語数（sizeof(uint64_t) 単位）。既定値は 64 MiB。
inline constexpr std::size_t kDefaultMcpHeapLimit = 64ULL * 1024 * 1024 / sizeof(std::uint64_t);
// JSON-RPC 1 行の既定最大バイト数（16 MiB）。0 のときは既定値（またはヒープ予算の大きい方）を使う。
inline constexpr std::size_t kDefaultMaxRpcLineBytes = 16ULL * 1024 * 1024;

struct McpServerConfig {
  std::size_t heap_limit = kDefaultMcpHeapLimit;
  std::uint64_t default_max_steps = 100000;
  std::vector<std::filesystem::path> allowed_dirs;
  std::size_t max_line_bytes = 0;
};

// EOF で正常終了（0）を返す。入出力は UTF-8 改行区切り JSON-RPC 2.0。
[[nodiscard]] int run_mcp_stdio(std::istream& in, std::ostream& out, const McpServerConfig& config);

}  // namespace mosa
