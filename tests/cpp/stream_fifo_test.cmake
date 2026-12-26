# BUG-13B (P1-01)。名前付きパイプ（FIFO）を read で開いた状態で write を開いても、
# drain_open_readers が通常ファイル以外を EOF まで読み込もうとしてブロックしないことを確かめる。
# 使い方: cmake -DMOSA=<mosa> -DWORK=<一時ディレクトリ> -P stream_fifo_test.cmake

if(NOT MOSA OR NOT WORK)
  message(FATAL_ERROR "MOSA and WORK are required")
endif()

file(MAKE_DIRECTORY "${WORK}")
set(fifo "${WORK}/p1_01_fifo")
file(REMOVE "${fifo}")

# 外部の書き込み側を開いたまま（exec 3<>"$fifo"）にして、read 後に write を開く。
# 修正前は drain_open_readers が FIFO を EOF まで読もうとして CTest の TIMEOUT で止まる。
execute_process(
  COMMAND /bin/sh -c "fifo=\"$1\"; mosa=\"$2\"; mkfifo \"$fifo\" || exit 2; exec 3<>\"$fifo\"; \"$mosa\" -g \"open('$fifo', read, R, [type(binary)]), open('$fifo', write, W, [type(binary)]), close(W), close(R), halt.\"; rc=$?; exec 3>&-; exit $rc"
    -- "${fifo}" "${MOSA}"
  TIMEOUT 5
  RESULT_VARIABLE code
  OUTPUT_VARIABLE out
  ERROR_VARIABLE err)

file(REMOVE "${fifo}")

if(NOT code EQUAL 0)
  message(FATAL_ERROR "stream_fifo failed (code=${code}): out=[${out}] err=[${err}]")
endif()
