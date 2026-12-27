# SPEC 第4節。UTF-8 をパイプで渡すと、read/1 と write/1 を通ってもバイト列が変わらない。
# Windows の CI でも流し、コードページに左右されないことを確かめる。
# 使い方: cmake -DMOSA=<mosa> -DWORK=<一時ディレクトリ> -P mosa_utf8_pipe_test.cmake

file(MAKE_DIRECTORY "${WORK}")
set(input "${WORK}/mosa_utf8_pipe_input.txt")
file(WRITE "${input}" "親(太郎). \n")
# 上限は止まった mosa を落とすためで速さは見ない。20 秒では Windows の CI が何十秒も止まる間に打ち切られた（run 44442297643、transcript_test.cmake と同じ）。
# ENCODING UTF-8: 子は UTF-8 で書く。Windows の既定は CMP0176（3.31）が NEW でなければ AUTO で、コンソールのコードページで読み、932 などでは化ける。
execute_process(COMMAND "${MOSA}" -g "read(X), write(X), nl." -t halt
  INPUT_FILE "${input}"
  OUTPUT_VARIABLE out
  ERROR_VARIABLE err
  RESULT_VARIABLE code
  TIMEOUT 180 ENCODING UTF-8)
file(REMOVE "${input}")
string(FIND "${out}" "親(太郎)\n" at)
if(NOT code EQUAL 0 OR at EQUAL -1)
  message(FATAL_ERROR "utf8 pipe: code=${code} out=[${out}] err=[${err}]")
endif()

# BUG-04: コメント内の不正 UTF-8 バイトを含む入力をパイプで流し、後続行が消えずに読めることを確かめる。
# Windows の CRLF 変換やコードページに左右されないよう、mosa 自身のバイナリ出力で正確なバイト列を作る。
function(write_binary_fixture path bytes_csv)
  string(REPLACE "\\" "\\\\" escaped "${path}")
  string(REPLACE "'" "''" escaped "${escaped}")
  set(goal "open('${escaped}', write, S, [type(binary)]), ")
  foreach(byte IN LISTS bytes_csv)
    string(APPEND goal "put_byte(S, ${byte}), ")
  endforeach()
  string(APPEND goal "close(S).")
  execute_process(COMMAND "${MOSA}" -g "${goal}" -t halt
    OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE code TIMEOUT 60 ENCODING UTF-8)
  if(NOT code EQUAL 0)
    message(FATAL_ERROR "write_binary_fixture failed: code=${code} out=[${out}] err=[${err}]")
  endif()
endfunction()

function(check_bad_comment_pipe label fixture goal expected)
  execute_process(COMMAND "${MOSA}" -g "${goal}" -t halt
    INPUT_FILE "${fixture}"
    OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE code TIMEOUT 60 ENCODING UTF-8)
  string(FIND "${out}" "${expected}" pos)
  if(NOT code EQUAL 0 OR NOT pos EQUAL 0)
    message(FATAL_ERROR "utf8 pipe ${label}: code=${code} out=[${out}] err=[${err}]")
  endif()
endfunction()

set(line_bad "${WORK}/mosa_utf8_pipe_line_bad.bin")
set(block_bad "${WORK}/mosa_utf8_pipe_block_bad.bin")
# "% \x80 '\na.\n'b'.\n"
write_binary_fixture("${line_bad}" "37;32;128;32;39;10;97;46;10;39;98;39;46;10")
# "/* \x80 ' */ a.\n'b'.\n"
write_binary_fixture("${block_bad}" "47;42;32;128;32;39;32;42;47;32;97;46;10;39;98;39;46;10")

set(err_goal "catch(read(_), error(representation_error(character), _), true), read(Y), write(got(Y)), nl.")
set(rep_goal "set_prolog_flag(invalid_utf8, replace), read(X), read(Y), write(got(X-Y)), nl.")
check_bad_comment_pipe("line comment error" "${line_bad}" "${err_goal}" "got(b)\n")
check_bad_comment_pipe("line comment replace" "${line_bad}" "${rep_goal}" "got(a-b)\n")
check_bad_comment_pipe("block comment error" "${block_bad}" "${err_goal}" "got(b)\n")
check_bad_comment_pipe("block comment replace" "${block_bad}" "${rep_goal}" "got(a-b)\n")
file(REMOVE "${line_bad}" "${block_bad}")
