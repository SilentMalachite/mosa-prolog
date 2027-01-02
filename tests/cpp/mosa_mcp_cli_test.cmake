# mosa-mcp CLI のスモークテスト（stdout 非汚染・--help・不正引数）。
# 使い方: cmake -DMOSA_MCP=<exe> -DWORK=<tmp dir> -P mosa_mcp_cli_test.cmake

file(MAKE_DIRECTORY "${WORK}")

# --help は 0 で終了し、使い方を出力する。
execute_process(COMMAND "${MOSA_MCP}" --help
  OUTPUT_VARIABLE help_out ERROR_VARIABLE help_err RESULT_VARIABLE help_code TIMEOUT 60 ENCODING UTF-8)
if(NOT help_code EQUAL 0 OR NOT help_out MATCHES "mosa-mcp")
  message(FATAL_ERROR "mosa-mcp --help failed: code=[${help_code}] out=[${help_out}] err=[${help_err}]")
endif()

# 不正引数は非 0 で終了する。
execute_process(COMMAND "${MOSA_MCP}" --unknown-flag
  OUTPUT_VARIABLE bad_out ERROR_VARIABLE bad_err RESULT_VARIABLE bad_code TIMEOUT 60 ENCODING UTF-8)
if(bad_code EQUAL 0)
  message(FATAL_ERROR "mosa-mcp --unknown-flag should fail")
endif()

# write('LEAK') を含むクエリでも stdout が純粋な JSON-RPC 行だけであることを検証する。
set(req_file "${WORK}/requests.jsonl")
file(WRITE "${req_file}"
  "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\"}}\n"
  "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n"
  "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"reason\",\"arguments\":{\"kb\":\"p :- write('LEAK'), nl.\",\"query\":\"p\"}}}\n")

execute_process(COMMAND "${MOSA_MCP}"
  INPUT_FILE "${req_file}"
  OUTPUT_VARIABLE rpc_out ERROR_VARIABLE rpc_err RESULT_VARIABLE rpc_code TIMEOUT 60 ENCODING UTF-8)
if(NOT rpc_code EQUAL 0)
  message(FATAL_ERROR "mosa-mcp stdio failed: code=[${rpc_code}] out=[${rpc_out}] err=[${rpc_err}]")
endif()

string(REPLACE "\r" "" rpc_out "${rpc_out}")
string(STRIP "${rpc_out}" rpc_out)
string(REPLACE "\n" ";" lines "${rpc_out}")
list(LENGTH lines line_count)
if(NOT line_count EQUAL 2)
  message(FATAL_ERROR "expected exactly 2 JSON-RPC lines, got ${line_count}:\n${rpc_out}")
endif()
list(GET lines 0 line0)
list(GET lines 1 line1)
if(NOT line0 MATCHES "^\\{\"jsonrpc\":\"2\\.0\",\"id\":1," OR NOT line1 MATCHES "^\\{\"jsonrpc\":\"2\\.0\",\"id\":2,")
  message(FATAL_ERROR "stdout polluted or malformed JSON-RPC:\n${rpc_out}")
endif()
if(NOT line1 MATCHES "LEAK\\\\n")
  message(FATAL_ERROR "expected captured stdout LEAK\\n inside JSON payload:\n${line1}")
endif()

# check_kb のシングルトン変数検査は library(...) 本体とライブラリ内 include を除外し、ユーザー KB のみ警告する。
set(fake_lib "${WORK}/fake_lib")
file(REMOVE_RECURSE "${fake_lib}")
file(MAKE_DIRECTORY "${fake_lib}")
file(WRITE "${fake_lib}/sing_inc.pl" "inc_p(IncLone) :- true.\n")
file(WRITE "${fake_lib}/sing_lib.pl" ":- module(sing_lib, [lib_p/1]).\n:- include('sing_inc.pl').\nlib_p(LibLone) :- inc_p(1).\n")
set(lib_req "${WORK}/lib_singleton.jsonl")
file(WRITE "${lib_req}"
  "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\"}}\n"
  "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"check_kb\",\"arguments\":{\"kb\":\":- use_module(library(sing_lib)).\\nuser_p(UserLone) :- lib_p(1).\\n\"}}}\n")
set(saved_mosa_lib "$ENV{MOSA_LIB}")
set(ENV{MOSA_LIB} "${fake_lib}")
execute_process(COMMAND "${MOSA_MCP}"
  INPUT_FILE "${lib_req}"
  OUTPUT_VARIABLE lib_out ERROR_VARIABLE lib_err RESULT_VARIABLE lib_code TIMEOUT 60 ENCODING UTF-8)
set(ENV{MOSA_LIB} "${saved_mosa_lib}")
if(NOT lib_code EQUAL 0)
  message(FATAL_ERROR "mosa-mcp check_kb library singleton test failed: code=[${lib_code}] err=[${lib_err}]")
endif()
if(NOT lib_out MATCHES "UserLone")
  message(FATAL_ERROR "expected UserLone singleton warning in check_kb output:\n${lib_out}")
endif()
if(lib_out MATCHES "LibLone" OR lib_out MATCHES "IncLone")
  message(FATAL_ERROR "library singleton warnings must be excluded from check_kb:\n${lib_out}")
endif()
