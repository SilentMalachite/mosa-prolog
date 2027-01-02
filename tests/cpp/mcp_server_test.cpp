// run_mcp_stdio の JSON-RPC 2.0 ライフサイクルと --allow-dir 境界テスト（ADR 0033）。
#include "harness.hpp"
#include "mcp/json.hpp"
#include "mcp/mcp.hpp"
#include "mosa/path_text.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using mosa::McpServerConfig;
using mosa::run_mcp_stdio;
using mosa::utf8_from_path;
using mosa::mcp::JsonValue;
using mosa::mcp::parse_json;

std::string utf8_slash_path(const std::filesystem::path& path) {
  std::string text = utf8_from_path(path);
  std::replace(text.begin(), text.end(), '\\', '/');
  return text;
}

std::vector<JsonValue> run_lines(const std::string& input, const McpServerConfig& config) {
  std::istringstream in(input);
  std::ostringstream out;
  const int code = run_mcp_stdio(in, out, config);
  mosa_test::check(code == 0, "run_mcp_stdio exits 0");
  std::vector<JsonValue> replies;
  std::istringstream reader(out.str());
  std::string line;
  while (std::getline(reader, line)) {
    const auto parsed = parse_json(line);
    mosa_test::check(parsed.value.has_value(), "every reply line is valid JSON");
    if (parsed.value) replies.push_back(std::move(*parsed.value));
  }
  return replies;
}

void test_lifecycle_and_versions() {
  McpServerConfig cfg;
  const std::string session =
      R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})" "\n"
      R"({"jsonrpc":"2.0","method":"notifications/initialized"})" "\n"
      R"({"jsonrpc":"2.0","id":2,"method":"ping"})" "\n"
      R"({"jsonrpc":"2.0","id":3,"method":"tools/list"})" "\n"
      R"json({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"reason","arguments":{"kb":"p(1).","query":"p(X)"}}})json" "\n"
      R"({"jsonrpc":"2.0","id":5,"method":"unknown/method"})" "\n"
      R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"no_such_tool","arguments":{}}})" "\n"
      "{bad json\n"
      "[]\n";
  const auto replies = run_lines(session, cfg);
  // notification は応答しないので 8 件返る。
  mosa_test::check(replies.size() == 8, "8 replies for 8 requests + 1 notification");
  mosa_test::check(replies[0].find("result")->get_string("protocolVersion") == "2025-06-18",
                   "negotiated 2025-06-18");
  mosa_test::check(replies[1].find("result") != nullptr, "ping returns result");
  const JsonValue* tools = replies[2].find("result")->find("tools");
  mosa_test::check(tools != nullptr && tools->as_array().size() == 4, "4 MCP tools listed");
  bool what_if_has_max_nodes = false;
  if (tools != nullptr) {
    for (const JsonValue& t : tools->as_array()) {
      if (t.get_string("name") != "what_if") continue;
      const JsonValue* props = t.find("inputSchema")->find("properties");
      what_if_has_max_nodes = props != nullptr && props->find("max_proof_nodes") != nullptr;
    }
  }
  mosa_test::check(what_if_has_max_nodes, "what_if schema exposes max_proof_nodes");
  mosa_test::check(replies[3].find("result")->find("structuredContent") != nullptr,
                   "2025-06-18 returns structuredContent");
  mosa_test::check(replies[4].find("error")->get_int("code") == -32601, "unknown method is -32601");
  mosa_test::check(replies[5].find("error")->get_int("code") == -32602, "unknown tool is -32602");
  mosa_test::check(replies[6].find("error")->get_int("code") == -32700, "bad JSON is -32700");
  mosa_test::check(replies[7].find("error")->get_int("code") == -32600, "non-object request is -32600");

  const auto legacy = run_lines(
      R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05"}})" "\n"
      R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"check_kb","arguments":{"kb":"a."}}})" "\n",
      cfg);
  mosa_test::check(legacy[0].find("result")->get_string("protocolVersion") == "2024-11-05", "legacy negotiated");
  mosa_test::check(legacy[1].find("result")->find("structuredContent") == nullptr,
                   "legacy omits structuredContent");

  const auto fallback = run_lines(
      R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2099-01-01"}})" "\n", cfg);
  mosa_test::check(fallback[0].find("result")->get_string("protocolVersion") == "2025-03-26", "fallback negotiated");
}

void test_allow_dir_boundary() {
  namespace fs = std::filesystem;
  const fs::path base = fs::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "mcp_allow_test";
  fs::remove_all(base);
  const fs::path allowed = base / "allowed";
  const fs::path sibling = base / "allowed_secret";
  fs::create_directories(allowed);
  fs::create_directories(sibling);
  {
    std::ofstream f(allowed / "ok.pl");
    f << "greet(hello).\n";
  }
  {
    std::ofstream f(sibling / "secret.pl");
    f << "secret(yes).\n";
  }
  McpServerConfig cfg;
  cfg.allowed_dirs.push_back(fs::weakly_canonical(allowed));
  const std::string ok_path = mosa::mcp::dump_json(JsonValue(utf8_from_path(allowed / "ok.pl")));
  const std::string trav_path =
      mosa::mcp::dump_json(JsonValue(utf8_from_path(allowed / ".." / "allowed_secret" / "secret.pl")));
  std::ostringstream req;
  req << R"json({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"reason","arguments":{"kb_file":)json"
      << ok_path << R"json(,"query":"greet(X)"}}})json" << '\n';
  req << R"json({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"reason","arguments":{"kb_file":)json"
      << trav_path << R"json(,"query":"secret(X)"}}})json" << '\n';
  const auto replies = run_lines(req.str(), cfg);
  mosa_test::check(replies.size() == 2, "two allow-dir replies");
  mosa_test::check(replies[0].find("result") != nullptr &&
                       replies[0].find("result")->find("content")->as_array()[0].get_string("text").value_or("").find("hello") !=
                           std::string::npos,
                   "allowed kb_file succeeds");
  mosa_test::check(replies[1].find("error") != nullptr && replies[1].find("error")->get_int("code") == -32602,
                   "traversal outside allow-dir rejected");
  fs::remove_all(base);
}

void test_jsonrpc_validation_and_line_limit() {
  McpServerConfig cfg;
  cfg.max_line_bytes = 256;
  std::string huge_line(500, 'a');
  const std::string reqs =
      "{}\n"
      R"({"jsonrpc":"2.0"})" "\n"
      R"({"jsonrpc":"1.0","id":1,"method":"ping"})" "\n"
      R"({"jsonrpc":"2.0","id":[1],"method":"ping"})" "\n"
      R"({"jsonrpc":"2.0","id":null,"method":"ping"})" "\n"
      R"({"jsonrpc":"2.0","id":2,"method":"ping","params":123})" "\n" +
      huge_line + "\n" +
      R"({"jsonrpc":"2.0","id":3,"method":"ping"})" "\n";
  const auto replies = run_lines(reqs, cfg);
  mosa_test::check(replies.size() == 8, "all 8 validation/limit messages produce replies");
  if (replies.size() < 8) return;
  mosa_test::check(replies[0].find("id")->is_null() && replies[0].find("error")->get_int("code") == -32600,
                   "empty object is -32600 with null id");
  mosa_test::check(replies[1].find("id")->is_null() && replies[1].find("error")->get_int("code") == -32600,
                   "missing method without id is -32600");
  mosa_test::check(replies[2].get_int("id") == 1 && replies[2].find("error")->get_int("code") == -32600,
                   "jsonrpc 1.0 is -32600");
  mosa_test::check(replies[3].find("id")->is_null() && replies[3].find("error")->get_int("code") == -32600,
                   "array id is -32600 with null id");
  mosa_test::check(replies[4].find("id")->is_null() && replies[4].find("result") != nullptr,
                   "null id ping succeeds");
  mosa_test::check(replies[5].get_int("id") == 2 && replies[5].find("error")->get_int("code") == -32600,
                   "scalar params is -32600");
  mosa_test::check(replies[6].find("id")->is_null() && replies[6].find("error")->get_int("code") == -32600,
                   "oversized line returns -32600");
  mosa_test::check(replies[7].get_int("id") == 3 && replies[7].find("result") != nullptr,
                   "server recovers cleanly after oversized line");
}

void test_sandbox_existence_oracle() {
  namespace fs = std::filesystem;
  const fs::path base = fs::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "mcp_oracle_test";
  fs::remove_all(base);
  const fs::path outside = base / "outside";
  fs::create_directories(outside);
  {
    std::ofstream f(outside / "exists.pl");
    f << "secret(1).\n";
  }
  const fs::path lib_dir = fs::path{MOSA_SOURCE_DIR} / "lib";
  const fs::path rel_exists = fs::relative(outside / "exists", lib_dir);
  const fs::path rel_missing = fs::relative(outside / "missing", lib_dir);
  auto call_kb = [](const std::string& kb) {
    McpServerConfig cfg;
    JsonValue args = JsonValue::object();
    args.set("kb", kb);
    args.set("query", "true");
    JsonValue req = JsonValue::object();
    req.set("jsonrpc", "2.0");
    req.set("id", std::int64_t{1});
    req.set("method", "tools/call");
    JsonValue params = JsonValue::object();
    params.set("name", "reason");
    params.set("arguments", std::move(args));
    req.set("params", std::move(params));
    const auto replies = run_lines(mosa::mcp::dump_json(req) + "\n", cfg);
    mosa_test::check(replies.size() == 1, "single oracle reply");
    return replies.empty()
               ? std::string{}
               : std::string{replies[0].find("result")->find("content")->as_array()[0].get_string("text").value_or("")};
  };
  const std::string inc_exists = call_kb(":- include('" + utf8_slash_path(outside / "exists") + "').\n");
  const std::string inc_missing = call_kb(":- include('" + utf8_slash_path(outside / "missing") + "').\n");
  mosa_test::check(inc_exists.find("exists.pl") == std::string::npos &&
                       inc_missing.find("missing.pl") == std::string::npos,
                   "include outside sandbox does not append .pl to reveal file existence");
  const std::string lib_exists = call_kb(":- use_module(library('" + utf8_slash_path(rel_exists) + "')).\n");
  const std::string lib_missing = call_kb(":- use_module(library('" + utf8_slash_path(rel_missing) + "')).\n");
  mosa_test::check(lib_exists.find("existence_error(source_sink") != std::string::npos &&
                       lib_missing.find("existence_error(source_sink") != std::string::npos &&
                       lib_exists.find("exists.pl") == std::string::npos,
                   "library traversal outside sandbox reports uniform existence_error");
  fs::remove_all(base);
}

}  // namespace

int main() {
  test_lifecycle_and_versions();
  test_allow_dir_boundary();
  test_jsonrpc_validation_and_line_limit();
  test_sandbox_existence_oracle();
  return mosa_test::failures();
}
