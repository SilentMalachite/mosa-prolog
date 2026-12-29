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

# H-2。並行リーダーで FIFO を読みつつ同一 O_WRONLY ハンドルで連続 flush_output し、重複・欠落が起きないことと
# 非通常ファイルの reposition(false) 既定および reposition(true) 拒否を確かめる。
set(fifo3 "${WORK}/h2_fifo_flush")
set(fifo3_out "${WORK}/h2_fifo_flush.out")
file(REMOVE "${fifo3}" "${fifo3_out}")
# reposition(true) 拒否は書込 fd を閉じて EOF を送るため、cat 起動前に別リーダー保持下で単独確認する。
set(h2_repo_goal "catch((open('${fifo3}', write, _, [reposition(true)]), fail), error(PE, _), PE == permission_error(open, source_sink, '${fifo3}')), halt.")
set(h2_goal "open('${fifo3}', write, W), stream_property(W, reposition(false)), write(W, 'alpha,'), flush_output(W), write(W, 'beta,'), flush_output(W), write(W, 'gamma'), close(W), halt.")

execute_process(
  COMMAND /bin/sh -c "fifo=\"$1\"; out=\"$2\"; mosa=\"$3\"; repo_goal=\"$4\"; goal=\"$5\"; mkfifo \"$fifo\" || exit 2; exec 3<>\"$fifo\"; \"$mosa\" -g \"$repo_goal\"; rc=$?; exec 3>&-; if [ $rc -ne 0 ]; then exit $rc; fi; cat \"$fifo\" > \"$out\" & rpid=$!; \"$mosa\" -g \"$goal\"; rc=$?; wait \"$rpid\"; rrc=$?; if [ $rc -ne 0 ]; then exit $rc; fi; exit $rrc"
    -- "${fifo3}" "${fifo3_out}" "${MOSA}" "${h2_repo_goal}" "${h2_goal}"
  TIMEOUT 5
  RESULT_VARIABLE code3
  OUTPUT_VARIABLE out3
  ERROR_VARIABLE err3)

set(h2_got "")
if(EXISTS "${fifo3_out}")
  file(READ "${fifo3_out}" h2_got)
endif()
file(REMOVE "${fifo3}" "${fifo3_out}")

if(NOT code3 EQUAL 0 OR NOT h2_got STREQUAL "alpha,beta,gamma")
  message(FATAL_ERROR "stream_fifo continuous flush failed (code=${code3}, got=[${h2_got}]): out=[${out3}] err=[${err3}]")
endif()

# H-2。リーダーが読取端を閉じた後に 256 KiB 書込＋flush_output しても、O_RDWR のデッドロックや SIGPIPE 死にならず
# system_error が返ることを確かめる。
set(fifo4 "${WORK}/h2_fifo_epipe")
set(fifo4_ack "${WORK}/h2_fifo_epipe_ack")
file(REMOVE "${fifo4}" "${fifo4_ack}")
string(REPEAT "x" 1024 h2_chunk)
set(h2_epipe_goal "open('${fifo4}', write, W), write(W, go), nl(W), flush_output(W), open('${fifo4_ack}', read, Ack, [type(binary)]), get_byte(Ack, _), close(Ack), forall(((A=1;A=2;A=3;A=4),(B=1;B=2;B=3;B=4),(C=1;C=2;C=3;C=4),(D=1;D=2;D=3;D=4)), write(W, '${h2_chunk}')), catch((flush_output(W), fail), error(Err, _), Err == system_error), close(W, [force(true)]), halt.")

execute_process(
  COMMAND /bin/sh -c "fifo=\"$1\"; ack=\"$2\"; mosa=\"$3\"; goal=\"$4\"; mkfifo \"$fifo\" \"$ack\" || exit 2; (IFS= read -r _ < \"$fifo\"; printf 'done\n' > \"$ack\") & rpid=$!; \"$mosa\" -g \"$goal\"; rc=$?; if [ $rc -ne 0 ]; then kill \"$rpid\" 2>/dev/null; fi; wait \"$rpid\" 2>/dev/null; exit $rc"
    -- "${fifo4}" "${fifo4_ack}" "${MOSA}" "${h2_epipe_goal}"
  TIMEOUT 5
  RESULT_VARIABLE code4
  OUTPUT_VARIABLE out4
  ERROR_VARIABLE err4)

file(REMOVE "${fifo4}" "${fifo4_ack}")

if(NOT code4 EQUAL 0)
  message(FATAL_ERROR "stream_fifo epipe failed (code=${code4}): out=[${out4}] err=[${err4}]")
endif()
