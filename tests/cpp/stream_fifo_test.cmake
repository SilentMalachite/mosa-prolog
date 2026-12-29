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

# BUG-13B (P1-03 後半)。FIFO の read open 完了前にパスを通常ファイルへ差し替えても、
# fstat(fd) で FIFO と判定されるため後続の write open が FIFO を先読みして停止しない。
set(fifo2 "${WORK}/p1_03_fifo")
set(fifo_keep "${WORK}/p1_03_fifo_keep")
set(reg "${WORK}/p1_03_reg")
file(REMOVE "${fifo2}" "${fifo_keep}" "${reg}")
file(WRITE "${reg}" "regular-data")

execute_process(
  COMMAND /bin/sh -c "fifo=\"$1\"; keep=\"$2\"; reg=\"$3\"; mosa=\"$4\"; mkfifo \"$fifo\" || exit 2; ln \"$fifo\" \"$keep\" || exit 3; \"$mosa\" -g \"open('$fifo', read, R, [type(binary)]), open('$fifo', write, W, [type(binary)]), close(W), close(R), halt.\" & pid=$!; sleep 0.1; mv \"$reg\" \"$fifo\" || exit 4; exec 3<>\"$keep\"; wait \"$pid\"; rc=$?; exec 3>&-; exit $rc"
    -- "${fifo2}" "${fifo_keep}" "${reg}" "${MOSA}"
  TIMEOUT 5
  RESULT_VARIABLE code2
  OUTPUT_VARIABLE out2
  ERROR_VARIABLE err2)

file(REMOVE "${fifo2}" "${fifo_keep}" "${reg}")

if(NOT code2 EQUAL 0)
  message(FATAL_ERROR "stream_fifo swap failed (code=${code2}): out=[${out2}] err=[${err2}]")
endif()

# H-2。同一プロセスで FIFO を write/read 並行オープンし、連続 flush_output で早期 EOF や先頭全量重複が起きないことを確かめる。
set(fifo3 "${WORK}/h2_fifo_flush")
file(REMOVE "${fifo3}")
# テキスト read の open は BOM 判定で先頭 3 バイトを先読みするため、先に write/flush してから read を開いてブロックを防ぐ。
set(h2_goal "open('${fifo3}', write, W), write(W, 'alpha,'), flush_output(W), open('${fifo3}', read, R), get_char(R, A1), get_char(R, A2), get_char(R, A3), get_char(R, A4), get_char(R, A5), get_char(R, A6), [A1,A2,A3,A4,A5,A6] == [a,l,p,h,a,','], write(W, 'beta,'), flush_output(W), write(W, 'gamma'), close(W), get_char(R, B1), get_char(R, B2), get_char(R, B3), get_char(R, B4), get_char(R, B5), get_char(R, G1), get_char(R, G2), get_char(R, G3), get_char(R, G4), get_char(R, G5), get_char(R, E), [B1,B2,B3,B4,B5,G1,G2,G3,G4,G5,E] == [b,e,t,a,',',g,a,m,m,a,end_of_file], close(R), halt.")

execute_process(
  COMMAND /bin/sh -c "fifo=\"$1\"; mosa=\"$2\"; goal=\"$3\"; mkfifo \"$fifo\" || exit 2; \"$mosa\" -g \"$goal\"; rc=$?; exit $rc"
    -- "${fifo3}" "${MOSA}" "${h2_goal}"
  TIMEOUT 5
  RESULT_VARIABLE code3
  OUTPUT_VARIABLE out3
  ERROR_VARIABLE err3)

file(REMOVE "${fifo3}")

if(NOT code3 EQUAL 0)
  message(FATAL_ERROR "stream_fifo continuous flush failed (code=${code3}): out=[${out3}] err=[${err3}]")
endif()
