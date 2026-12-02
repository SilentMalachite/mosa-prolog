# 2,000 個の第1引数キーを持つ静的述語で、先頭キーと末尾キーの呼び出し時間がほぼ同じ（O(1)）であること。
# 使い方: cmake -DMOSAC=<mosac> -DWORK=<一時ディレクトリ> -DCXX=<コンパイラ。空なら mosac の既定>
#   -DEXE_SUFFIX=<.exe など> -DMOSA_LIB=<lib/> -P dispatch_scale_test.cmake

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

set(ENV{MOSA_WERROR} 1)
set(compiler_env)
if(CXX)
  set(compiler_env "MOSA_CXX=${CXX}")
endif()

function(fail what)
  message(FATAL_ERROR "mosac_dispatch_scale: ${what}: code=[${code}] out=[${out}] err=[${err}]")
endfunction()

set(facts "")
foreach(index RANGE 0 1999)
  string(APPEND facts "f(k${index}, ${index}).\n")
endforeach()

file(WRITE "${WORK}/scale.pl"
  ":- initialization(main, main).\n"
  "${facts}"
  "rep(_).\n"
  "rep(N) :- N > 1, N1 is N - 1, rep(N1).\n"
  "bench(Key, Expected) :-\n"
  "    rep(1000),\n"
  "    rep(300),\n"
  "    f(Key, Val),\n"
  "    ( Val =:= Expected -> fail ; halt(1) ).\n"
  "bench(_, _).\n"
  "main :-\n"
  "    ( f(k0, 0), f(k1999, 1999) -> true ; halt(1) ),\n"
  "    statistics(walltime, _),\n"
  "    bench(k0, 0),\n"
  "    statistics(walltime, [_, DtFirst]),\n"
  "    bench(k1999, 1999),\n"
  "    statistics(walltime, [_, DtLast]),\n"
  "    write('DT_FIRST='), write(DtFirst), nl,\n"
  "    write('DT_LAST='), write(DtLast), nl.\n")

execute_process(COMMAND "${CMAKE_COMMAND}" -E env ${compiler_env} "MOSA_LIB=${MOSA_LIB}" "${MOSAC}" emit scale.pl -o emitted
  WORKING_DIRECTORY "${WORK}"
  OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE code TIMEOUT 120 ENCODING UTF-8)
if(NOT code EQUAL 0)
  fail("mosac emit")
endif()
file(READ "${WORK}/emitted/u0.cpp" emitted_source)
string(FIND "${emitted_source}" "rt::lookup_dispatch(" lookup_at)
if(lookup_at EQUAL -1)
  message(FATAL_ERROR "mosac_dispatch_scale: rt::lookup_dispatch( was not emitted for 2,000-key predicate")
endif()

execute_process(COMMAND "${CMAKE_COMMAND}" -E env ${compiler_env} "MOSA_LIB=${MOSA_LIB}" "${MOSAC}" build scale.pl -o scale
  WORKING_DIRECTORY "${WORK}"
  OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE code TIMEOUT 300 ENCODING UTF-8)
if(NOT code EQUAL 0 OR NOT EXISTS "${WORK}/scale${EXE_SUFFIX}")
  fail("mosac build")
endif()

execute_process(COMMAND "${WORK}/scale${EXE_SUFFIX}"
  WORKING_DIRECTORY "${WORK}"
  OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE code TIMEOUT 120 ENCODING UTF-8)
if(NOT code EQUAL 0)
  fail("run scale")
endif()
string(REPLACE "\r\n" "\n" out "${out}")
if(NOT out MATCHES "DT_FIRST=([0-9]+)\nDT_LAST=([0-9]+)\n")
  fail("unexpected output format")
endif()
set(dt_first "${CMAKE_MATCH_1}")
set(dt_last "${CMAKE_MATCH_2}")
math(EXPR limit "3 * ${dt_first} + 30")
message(STATUS "mosac_dispatch_scale: Dt_first=${dt_first} ms, Dt_last=${dt_last} ms, limit=${limit} ms")
if(dt_last GREATER limit)
  message(FATAL_ERROR "mosac_dispatch_scale: Dt_last (${dt_last} ms) > 3 * Dt_first + 30 (${limit} ms)")
endif()
