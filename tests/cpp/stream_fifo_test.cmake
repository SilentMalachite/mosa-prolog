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

# 再レビュー指摘 1。相手端不在の FIFO に対する無効オプション（reposition(true)・読取 alias 重複・append）は
# ブロッキング open を呼ばずに即座に期待エラーを返すことを確かめる。
set(fifo_reject "${WORK}/re_m1_fifo_reject")
file(REMOVE "${fifo_reject}")
set(re_m1_goal "catch((open('${fifo_reject}', write, _, [reposition(true)]), fail), error(PE1, _), PE1 == permission_error(open, source_sink, '${fifo_reject}')), catch((open('${fifo_reject}', read, _, [reposition(true)]), fail), error(PE2, _), PE2 == permission_error(open, source_sink, '${fifo_reject}')), catch((open('${fifo_reject}', read, _, [alias(user_input)]), fail), error(PE3, _), PE3 == permission_error(open, source_sink, alias(user_input))), catch((open('${fifo_reject}', append, _), fail), error(PE4, _), PE4 == permission_error(open, source_sink, '${fifo_reject}')), halt.")

execute_process(
  COMMAND /bin/sh -c "fifo=\"$1\"; mosa=\"$2\"; goal=\"$3\"; mkfifo \"$fifo\" || exit 2; \"$mosa\" -g \"$goal\""
    -- "${fifo_reject}" "${MOSA}" "${re_m1_goal}"
  TIMEOUT 5
  RESULT_VARIABLE code_reject
  OUTPUT_VARIABLE out_reject
  ERROR_VARIABLE err_reject)

file(REMOVE "${fifo_reject}")

if(NOT code_reject EQUAL 0)
  message(FATAL_ERROR "stream_fifo immediate reject failed (code=${code_reject}): out=[${out_reject}] err=[${err_reject}]")
endif()

# H-2 と再レビュー指摘 1。並行リーダーで cat 待機中に無効オプション（reposition(true)・append）を拒否しても
# 偽 EOF を送らず、続く同一 O_WRONLY ハンドルの連続 flush_output で重複・欠落が起きないことを確かめる。
set(fifo3 "${WORK}/h2_fifo_flush")
set(fifo3_out "${WORK}/h2_fifo_flush.out")
file(REMOVE "${fifo3}" "${fifo3_out}")
set(h2_goal "catch((open('${fifo3}', write, _, [reposition(true)]), fail), error(PE, _), PE == permission_error(open, source_sink, '${fifo3}')), catch((open('${fifo3}', append, _), fail), error(AE, _), AE == permission_error(open, source_sink, '${fifo3}')), open('${fifo3}', write, W), stream_property(W, reposition(false)), write(W, 'alpha,'), flush_output(W), write(W, 'beta,'), flush_output(W), write(W, 'gamma'), close(W), halt.")

execute_process(
  COMMAND /bin/sh -c "fifo=\"$1\"; out=\"$2\"; mosa=\"$3\"; goal=\"$4\"; mkfifo \"$fifo\" || exit 2; cat \"$fifo\" > \"$out\" & rpid=$!; sleep 0.05; \"$mosa\" -g \"$goal\"; rc=$?; if [ $rc -ne 0 ]; then kill \"$rpid\" 2>/dev/null; fi; wait \"$rpid\"; rrc=$?; if [ $rc -ne 0 ]; then exit $rc; fi; exit $rrc"
    -- "${fifo3}" "${fifo3_out}" "${MOSA}" "${h2_goal}"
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

# 再レビュー指摘 2。FIFO への途中 EPIPE（部分書込失敗）後に reader 2 を接続して再 flush_output しても、
# on_disk が書込済みバイト数だけ進み、重複も欠落もなく 524,296 B が完全一致することを確かめる。
# head -c は stdio 先読みで 65,536 B 超を消費して捨てる環境があるため、dd bs=1 で厳密に 65,536 B だけ読む。
set(fifo5 "${WORK}/re_m2_fifo_partial")
set(fifo5_ack1 "${WORK}/re_m2_fifo_ack1")
set(fifo5_ack2 "${WORK}/re_m2_fifo_ack2")
set(fifo5_part1 "${WORK}/re_m2_fifo_part1")
set(fifo5_part2 "${WORK}/re_m2_fifo_part2")
file(REMOVE "${fifo5}" "${fifo5_ack1}" "${fifo5_ack2}" "${fifo5_part1}" "${fifo5_part2}")
string(REPEAT "A" 1024 h5_a1k)
string(REPEAT "B" 1024 h5_b1k)
string(REPEAT "C" 1024 h5_c1k)
string(REPEAT "D" 1024 h5_d1k)
set(h5_loop "((A=1;A=2;A=3;A=4),(B=1;B=2;B=3;B=4),(C=1;C=2;C=3;C=4),(D=1;D=2))")
set(h5_goal "open('${fifo5}', write, W), write(W, 'HEAD'), forall(${h5_loop}, write(W, '${h5_a1k}')), forall(${h5_loop}, write(W, '${h5_b1k}')), forall(${h5_loop}, write(W, '${h5_c1k}')), forall(${h5_loop}, write(W, '${h5_d1k}')), write(W, 'TAIL'), catch((flush_output(W), fail), error(Err, _), Err == system_error), open('${fifo5_ack1}', write, A1), write(A1, ok), nl(A1), close(A1), open('${fifo5_ack2}', read, A2, [type(binary)]), get_byte(A2, _), close(A2), flush_output(W), close(W), halt.")

execute_process(
  COMMAND /bin/sh -c "fifo=\"$1\"; ack1=\"$2\"; ack2=\"$3\"; part1=\"$4\"; part2=\"$5\"; mosa=\"$6\"; goal=\"$7\"; mkfifo \"$fifo\" \"$ack1\" \"$ack2\" || exit 2; (dd bs=1 count=65536 < \"$fifo\" > \"$part1\" 2>/dev/null && IFS= read -r _ < \"$ack1\" && exec 4<\"$fifo\" && printf 'ok\n' > \"$ack2\" && cat <&4 > \"$part2\" && exec 4<&-) & rpid=$!; \"$mosa\" -g \"$goal\"; rc=$?; if [ $rc -ne 0 ]; then kill \"$rpid\" 2>/dev/null; fi; wait \"$rpid\"; rrc=$?; if [ $rc -ne 0 ]; then exit $rc; fi; exit $rrc"
    -- "${fifo5}" "${fifo5_ack1}" "${fifo5_ack2}" "${fifo5_part1}" "${fifo5_part2}" "${MOSA}" "${h5_goal}"
  TIMEOUT 5
  RESULT_VARIABLE code5
  OUTPUT_VARIABLE out5
  ERROR_VARIABLE err5)

set(h5_p1_size 0)
set(h5_p2_size 0)
set(h5_got "")
if(EXISTS "${fifo5_part1}")
  file(SIZE "${fifo5_part1}" h5_p1_size)
  file(READ "${fifo5_part1}" h5_p1_text)
endif()
if(EXISTS "${fifo5_part2}")
  file(SIZE "${fifo5_part2}" h5_p2_size)
  file(READ "${fifo5_part2}" h5_p2_text)
endif()
set(h5_got "${h5_p1_text}${h5_p2_text}")
file(REMOVE "${fifo5}" "${fifo5_ack1}" "${fifo5_ack2}" "${fifo5_part1}" "${fifo5_part2}")

string(REPEAT "A" 131072 h5_exp_a)
string(REPEAT "B" 131072 h5_exp_b)
string(REPEAT "C" 131072 h5_exp_c)
string(REPEAT "D" 131072 h5_exp_d)
set(h5_expected "HEAD${h5_exp_a}${h5_exp_b}${h5_exp_c}${h5_exp_d}TAIL")

if(NOT code5 EQUAL 0 OR NOT h5_p1_size EQUAL 65536 OR NOT h5_got STREQUAL "${h5_expected}")
  math(EXPR h5_total "${h5_p1_size} + ${h5_p2_size}")
  message(FATAL_ERROR "stream_fifo partial write failed (code=${code5}, p1=${h5_p1_size}, p2=${h5_p2_size}, total=${h5_total}): out=[${out5}] err=[${err5}]")
endif()
