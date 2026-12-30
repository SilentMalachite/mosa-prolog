# L-9b。file_digest と tree_digest が FIFO（非通常ファイル）でブロックせず即座に失敗することを確かめる。
# 使い方: cmake -DCACHE_DIGEST=<cache_digest_test> -DWORK=<一時ディレクトリ> -P cache_digest_fifo_test.cmake

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/tree")
file(WRITE "${WORK}/tree/a.hpp" "A")
execute_process(COMMAND /bin/sh -c "mkfifo \"$1\"" -- "${WORK}/tree/pipe"
  RESULT_VARIABLE made_fifo
  OUTPUT_VARIABLE mk_out
  ERROR_VARIABLE mk_err)
if(NOT made_fifo EQUAL 0)
  message(FATAL_ERROR "mkfifo failed: code=${made_fifo} out=[${mk_out}] err=[${mk_err}]")
endif()
execute_process(COMMAND "${CACHE_DIGEST}" --reject-special "${WORK}/tree/pipe"
  OUTPUT_VARIABLE out
  ERROR_VARIABLE err
  RESULT_VARIABLE code
  TIMEOUT 30 ENCODING UTF-8)
file(REMOVE_RECURSE "${WORK}")
if(NOT code EQUAL 0)
  message(FATAL_ERROR "cache_digest_fifo failed: code=${code} out=[${out}] err=[${err}]")
endif()
