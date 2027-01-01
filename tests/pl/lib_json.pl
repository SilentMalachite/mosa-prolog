:- use_module(library(json)).

% キーの順序と重複、空の配列・オブジェクト・文字列の区別を保つ。
test(json_nested, json_atom(V, ' \t{ "a" : [ true, false, null, {"":[]} ], "a":{} }\r\n'),
     solutions([V = object([a-[true,false,null,object([''-[]])],a-object([])])])).
test(json_compact, json_atom(object([a-[1,string('')],a-object([])]), A),
     solutions([A = '{"a":[1,""],"a":{}}'])).
test(json_strings, json_atom(V, '["true","null","[]",[]]'),
     solutions([V = [string(true),string(null),string('[]'),[]]])).
test(json_empty_array, (json_atom([], A), json_atom(V, A)), solutions([(A = '[]', V = [])])).
test(json_codes_both, (json_codes(object([id-7]), Cs), json_codes(V, Cs)),
     solutions([(Cs = "{\"id\":7}", V = object([id-7]))])).
test(json_pattern, json_atom(object([id-X]), '{"id":42}'), solutions([X = 42])).
test(json_mismatch, json_atom(false, true), fail).
test(json_numbers, json_atom(V, '[-0,10,-2.75,1e2,-5E-1,0.25e+2,18446744073709551617]'),
     solutions([V = [0,10,-2.75,100.0,-0.5,25.0,18446744073709551617]])).
test(json_number_roundtrip, (V = [1.0,1.0e-9,-42,18446744073709551617],
     json_atom(V, A), json_atom(W, A), W == V), true).
test(json_escapes, (json_atom(string(A), '"\\"\\\\\\/\\b\\f\\n\\r\\t\\u0000\\u001F"'),
     atom_codes(A, Cs)), solutions([Cs = [34,92,47,8,12,10,13,9,0,31]])).
test(json_escape_out, (atom_codes(A, [34,92,47,8,12,10,13,9,0,31]), json_atom(string(A), S)),
     solutions([S = '"\\"\\\\/\\b\\f\\n\\r\\t\\u0000\\u001f"'])).
test(json_escape_key, (V = object(['a"b'-string('c\\d')]), json_atom(V, A), json_atom(V, A)),
     solutions([A = '{"a\\"b":"c\\\\d"}'])).
test(json_surrogate_pair, json_atom(string(A), '"\\uD83d\\ude00"'), solutions([A = '😀'])).

% 入力ストリームでは空白で区切った値を一つずつ読む。出力は改行を足さない。
test(json_read_many, setup_call_cleanup(open_string(' 1\n[null] "x" ', S),
     (json_read(S, A), peek_char(S, '\n'), json_read(S, B), json_read(S, C), json_read(S, D)),
     close(S)), solutions([(A = 1, B = [null], C = string(x), D = end_of_file)])).
test(json_read_bad, setup_call_cleanup(open_string('truex', S), json_read(S, _), close(S)),
     error(syntax_error(json))).
% 選択点が残ると、読み終えた時点ではまだ後始末が走らない。
test(json_escape_det, (setup_call_cleanup(open_string('"\\u0041\\u0042"', S),
     json_read(S, V), (close(S), Done = yes)), Done == yes, V == string('AB')), true).
test(json_write_stream, with_output_to(atom(A),
     (current_output(S), json_write(S, object([a-true])))), solutions([A = '{"a":true}'])).
test(json_write_codes, with_output_to(atom(A),
     (current_output(S), json_write(S, [string('😀\n'),0,false]), json_write(S, null))),
     solutions([A = '["😀\\n",0,false]null'])).
test(json_no_partial_write, with_output_to(atom(A),
     (current_output(S), catch(json_write(S, [1,bad]), error(type_error(json_value, _), _), true))),
     solutions([A = ''])).

test(json_empty, json_atom(_, ''), error(syntax_error(json))).
test(json_empty_codes, json_codes(_, []), error(syntax_error(json))).
test(json_trailing, json_atom(_, '1 2'), error(syntax_error(json))).
test(json_non_json_space, json_atom(_, '\u00a0null'), error(syntax_error(json))).
test(json_bad_literal, json_atom(_, 'True'), error(syntax_error(json))).
test(json_array_comma, json_atom(_, '[1,]'), error(syntax_error(json))).
test(json_object_comma, json_atom(_, '{"a":1,}'), error(syntax_error(json))).
test(json_key, json_atom(_, '{a:1}'), error(syntax_error(json))).
test(json_colon, json_atom(_, '{"a" 1}'), error(syntax_error(json))).
test(json_unclosed, json_atom(_, '[{"a":null}'), error(syntax_error(json))).
test(json_unterminated_string, json_atom(_, '"x'), error(syntax_error(json))).
test(json_raw_control, json_atom(_, '"x\ny"'), error(syntax_error(json))).
test(json_bad_escape, json_atom(_, '"\\x20"'), error(syntax_error(json))).
test(json_bad_hex, json_atom(_, '"\\u00gg"'), error(syntax_error(json))).
test(json_high_only, json_atom(_, '"\\uD800"'), error(syntax_error(json))).
test(json_low_only, json_atom(_, '"\\uDFFF"'), error(syntax_error(json))).
test(json_wrong_pair, json_atom(_, '"\\uD800\\u0041"'), error(syntax_error(json))).
test(json_leading_zero, json_atom(_, '-01'), error(syntax_error(json))).
test(json_leading_plus, json_atom(_, '+1'), error(syntax_error(json))).
test(json_no_integer, json_atom(_, '.1'), error(syntax_error(json))).
test(json_no_fraction, json_atom(_, '1.e2'), error(syntax_error(json))).
test(json_no_exponent, json_atom(_, '1e+'), error(syntax_error(json))).
test(json_overflow, json_atom(_, '1e400'), error(syntax_error(float_overflow))).

% read.pl の syntax_spot_lf と同じく、診断で利用者に示す位置と字面を確かめる。
test(json_overflow_spot, (catch(json_atom(_, '[\n "😀", -1E+400]'),
     error(syntax_error(float_overflow), context(PI, syntax(stream(_,L,P,C),T))), true),
     [PI,L,P,C,T] == [json_atom/2,2,7,8,'-1E+400']), true).
test(json_surrogate_spot, (catch(json_codes(_, "\"\\uDc00abc\""),
     error(syntax_error(json), context(_, syntax(stream(_,L,P,C),T))), true),
     [L,P,C,T] == [1,2,1,'\\uDc00']), true).
test(json_high_spot, (catch(json_atom(_, '{"\\ud800\\u0041":0}'),
     error(syntax_error(json), context(_, syntax(stream(_,L,P,C),T))), true),
     [L,P,C,T] == [1,3,2,'\\ud800']), true).
test(json_read_spot, setup_call_cleanup(open_string('0\n [1,]', S),
     (json_read(S, 0), catch(json_read(S, _),
      error(syntax_error(json), context(_, syntax(stream(S,L,P,C),T))), true),
      [L,P,C,T] == [2,5,6,']']), close(S)), true).

test(json_unbound, json_atom(_, _), error(instantiation_error)).
test(json_partial, json_codes([1|_], _), error(instantiation_error)).
test(json_cyclic, (X = [X], json_atom(X, _)), error(resource_error(cyclic_term))).
test(json_bad_key, json_atom(object([1-null]), _), error(type_error(json_value, _))).
test(json_bad_string, json_atom(string(1), _), error(type_error(json_value, _))).
test(json_bad_list, json_atom([1|x], _), error(type_error(json_value, _))).
test(json_bad_object, json_atom(object(x), _), error(type_error(json_value, _))).
test(json_bad_pair, json_atom(object([x]), _), error(type_error(json_value, _))).
test(json_bad_object_tail, json_atom(object([a-1|x]), _), error(type_error(json_value, _))).
test(json_inf, json_atom(1.0Inf, _), error(type_error(json_value, _))).
test(json_nan, json_codes(1.5NaN, _), error(type_error(json_value, _))).

% Unicode・数値の境界値と決定性。
test(json_surrogate_bounds,
     (json_atom([string(A),string(B)], '["\\uD800\\uDC00","\\uDBFF\\uDFFF"]'),
      atom_codes(A, [0x10000]), atom_codes(B, [0x10ffff])), true).
test(json_del_char,
     (atom_codes(A, [127]), json_atom(string(A), J), json_atom(string(B), J), A == B), true).
test(json_neg_zero_roundtrip, (json_atom(V, '-0.0'), json_atom(V, A), A == '-0.0'), true).
test(json_underflow, (json_atom(V, '[1e-400,-1e-400,0e400]'), json_atom(V, A), A == '[0.0,-0.0,0.0]'), true).
test(json_write_det,
     (setup_call_cleanup(true,
       with_output_to(atom(A), (current_output(S), json_write(S, object([a-[1,true,string('x\n')],b-object([])])))),
       Done = yes),
      Done == yes, A == '{"a":[1,true,"x\\n"],"b":{}}'), true).
test(json_atom_write_det,
     (setup_call_cleanup(true,
       json_atom(object([a-[1,true,string('x\n')],b-object([])]), A),
       Done = yes),
      Done == yes, A == '{"a":[1,true,"x\\n"],"b":{}}'), true).

% EOF 消費と eof_action(error/reset) の振る舞い（read/2 と揃える）。
drain_stream(S) :-
    get_char(S, C),
    ( C == end_of_file -> true ; drain_stream(S) ).

write_tmp_text(Path, Text) :-
    setup_call_cleanup(open(Path, write, W), write(W, Text), close(W)).

test(json_read_eof_past,
     setup_call_cleanup(open_string('', S),
      (json_read(S, V), V == end_of_file, stream_property(S, end_of_stream(past))),
      close(S)), true).
test(json_read_eof_error,
     (Path = 'tests/tmp/json_eof_err.json',
      write_tmp_text(Path, ' '),
      setup_call_cleanup(open(Path, read, S, [eof_action(error)]),
       (json_read(S, A),
        catch(json_read(S, _), error(permission_error(input, past_end_of_stream, S), context(PI, _)), true),
        A == end_of_file, PI == json_read/2),
       close(S))), true).
test(json_read_eof_reset,
     (Path = 'tests/tmp/json_eof_reset.json',
      write_tmp_text(Path, ' 1 '),
      setup_call_cleanup(open(Path, read, S, [eof_action(reset)]),
       (json_read(S, A), json_read(S, B), json_read(S, C),
        stream_property(S, position(Pos))),
       close(S)),
      Pos == stream_position(2, 1, 3)),
     solutions([(A = 1, B = end_of_file, C = 1)])).
test(json_read_eof_reset_spot,
     (Path = 'tests/tmp/json_eof_reset_spot.json',
      write_tmp_text(Path, ' [1,]'),
      setup_call_cleanup(open(Path, read, S, [eof_action(reset)]),
       (drain_stream(S),
        catch(json_read(S, _),
         error(syntax_error(json), context(PI, syntax(stream(S, L, P, C), T))), true),
        [PI, L, P, C, T] == [json_read/2, 1, 5, 4, ']']),
       close(S))), true).

% 公開述語ごとの例外 context(PI, _) の一貫性。
test(json_atom_bad_type,
     (catch(json_atom(_, 123), error(type_error(atom, 123), context(PI, _)), true), PI == json_atom/2), true).
test(json_codes_bad_type,
     (catch(json_codes(_, not_list), error(type_error(list, not_list), context(PI, _)), true), PI == json_codes/2), true).
test(json_codes_improper,
     (catch(json_codes(_, [49|x]), error(type_error(list, [49|x]), context(PI, _)), true), PI == json_codes/2), true).
test(json_codes_partial_in,
     (catch(json_codes(_, [49|_]), error(instantiation_error, context(PI, _)), true), PI == json_codes/2), true).
test(json_codes_cyclic_in,
     (X = [49|X], catch(json_codes(_, X), error(type_error(list, _), context(PI, _)), true), PI == json_codes/2), true).
test(json_codes_bad_elem,
     (catch(json_codes(_, [a]), error(type_error(integer, a), context(PI, _)), true), PI == json_codes/2), true).
test(json_codes_surrogate_in,
     (catch(json_codes(_, [0xd800]), error(representation_error(character_code), context(PI, _)), true), PI == json_codes/2), true).
test(json_read_bad_stream,
     (catch(json_read(123, _), error(domain_error(stream_or_alias, 123), context(PI, _)), true), PI == json_read/2), true).
test(json_read_var_stream,
     (catch(json_read(_, _), error(instantiation_error, context(PI, _)), true), PI == json_read/2), true).
test(json_read_output_stream,
     (catch(json_read(user_output, _), error(permission_error(input, stream, user_output), context(PI, _)), true), PI == json_read/2), true).
test(json_read_binary_stream,
     (Path = 'tests/tmp/json_bin_r.bin',
      setup_call_cleanup(open(Path, write, W, [type(binary)]), true, close(W)),
      setup_call_cleanup(open(Path, read, S, [type(binary)]),
       (catch(json_read(S, _), error(permission_error(input, binary_stream, S), context(PI, _)), true),
        PI == json_read/2),
       close(S))), true).
test(json_write_bad_stream,
     (catch(json_write(123, true), error(domain_error(stream_or_alias, 123), context(PI, _)), true), PI == json_write/2), true).
test(json_write_var_stream,
     (catch(json_write(_, true), error(instantiation_error, context(PI, _)), true), PI == json_write/2), true).
test(json_write_input_stream,
     (catch(json_write(user_input, true), error(permission_error(output, stream, user_input), context(PI, _)), true), PI == json_write/2), true).
test(json_write_binary_stream,
     (Path = 'tests/tmp/json_bin_w.bin',
      setup_call_cleanup(open(Path, write, S, [type(binary)]),
       (catch(json_write(S, true), error(permission_error(output, binary_stream, S), context(PI, _)), true),
        PI == json_write/2),
       close(S))), true).
test(json_write_stream_before_value,
     (catch(json_write(123, bad), error(domain_error(stream_or_alias, 123), context(PI, _)), true), PI == json_write/2), true).

% 自己区切り値の連続読み込みと json_write/2 との対称性、非自己区切り値の境界検査。
test(json_read_adjacent_values,
     setup_call_cleanup(open_string('{"a":1}{"b":2}[3]"hi"null{"c":4}1[5]true"ok"', S),
      (json_read(S, A), json_read(S, B), json_read(S, C), json_read(S, D),
       json_read(S, E), json_read(S, F), json_read(S, G), json_read(S, H),
       json_read(S, I), json_read(S, J), json_read(S, K)),
      close(S)),
     solutions([(A = object([a-1]), B = object([b-2]), C = [3], D = string(hi),
                 E = null, F = object([c-4]), G = 1, H = [5], I = true, J = string(ok), K = end_of_file)])).
test(json_read_write_adjacent_roundtrip,
     (with_output_to(atom(Text),
       (current_output(O),
        json_write(O, [string('😀\n'),0,false]),
        json_write(O, null),
        json_write(O, object([k-1])))),
      setup_call_cleanup(open_string(Text, S),
       (json_read(S, A), json_read(S, B), json_read(S, C), json_read(S, D)),
       close(S))),
     solutions([(A = [string('😀\n'),0,false], B = null, C = object([k-1]), D = end_of_file)])).
test(json_read_adjacent_after_obj_bad,
     setup_call_cleanup(open_string('{"a":1}x', S),
      (json_read(S, V),
       catch(json_read(S, _), error(syntax_error(json), context(PI, syntax(stream(S,L,P,C),T))), true),
       [V,PI,L,P,C,T] == [object([a-1]),json_read/2,1,8,7,x]),
      close(S)), true).
test(json_atom_adjacent_error, json_atom(_, '{"a":1}{"b":2}'), error(syntax_error(json))).
test(json_codes_adjacent_error, json_codes(_, "[1][2]"), error(syntax_error(json))).
test(json_read_num_bad_sep,
     setup_call_cleanup(open_string('123x', S), json_read(S, _), close(S)),
     error(syntax_error(json))).
test(json_read_num_minus_sep,
     setup_call_cleanup(open_string('123-4', S), json_read(S, _), close(S)),
     error(syntax_error(json))).
test(json_read_num_bracket_sep,
     setup_call_cleanup(open_string('123]', S), json_read(S, _), close(S)),
     error(syntax_error(json))).
test(json_read_true_digit_sep,
     setup_call_cleanup(open_string('true1', S), json_read(S, _), close(S)),
     error(syntax_error(json))).
test(json_read_self_delim_eof_error,
     (Path = 'tests/tmp/json_sd_eof_err.json',
      write_tmp_text(Path, '{"a":1}'),
      setup_call_cleanup(open(Path, read, S, [eof_action(error)]),
       (json_read(S, A), json_read(S, B),
        catch(json_read(S, _), error(permission_error(input, past_end_of_stream, S), context(PI, _)), true),
        A == object([a-1]), B == end_of_file, PI == json_read/2),
       close(S))), true).
test(json_read_self_delim_eof_reset,
     (Path = 'tests/tmp/json_sd_eof_reset.json',
      write_tmp_text(Path, '{"a":1}'),
      setup_call_cleanup(open(Path, read, S, [eof_action(reset)]),
       (json_read(S, A), json_read(S, B), json_read(S, C)),
       close(S))),
     solutions([(A = object([a-1]), B = end_of_file, C = object([a-1]))])).

% 文字列中の構文エラー位置と字面。
test(json_raw_control_spot,
     (catch(json_atom(_, '"x\ny"'),
       error(syntax_error(json), context(PI, syntax(stream(_,L,P,C),T))), true),
      [PI,L,P,C,T] == [json_atom/2,1,3,2,'\n']), true).
test(json_unterminated_string_spot,
     (catch(json_atom(_, '"x'),
       error(syntax_error(json), context(PI, syntax(stream(_,L,P,C),T))), true),
      [PI,L,P,C,T] == [json_atom/2,1,3,2,'']), true).
test(json_bad_escape_spot,
     (catch(json_atom(_, '"\\x20"'),
       error(syntax_error(json), context(PI, syntax(stream(_,L,P,C),T))), true),
      [PI,L,P,C,T] == [json_atom/2,1,3,2,x]), true).
test(json_dangling_backslash_spot,
     (catch(json_atom(_, '"\\'),
       error(syntax_error(json), context(PI, syntax(stream(_,L,P,C),T))), true),
      [PI,L,P,C,T] == [json_atom/2,1,3,2,'']), true).

% 閉じたストリーム、不正 UTF-8、位置を持たないストリームの回帰テスト。
write_tmp_bytes(Path, Bytes) :-
    setup_call_cleanup(open(Path, write, W, [type(binary)]), write_bytes(Bytes, W), close(W)).

write_bytes([], _).
write_bytes([B|Bs], W) :-
    put_byte(W, B),
    write_bytes(Bs, W).

test(json_read_closed_stream,
     (open_string('1', S), close(S),
      catch(json_read(S, _), error(existence_error(stream, S), context(PI, _)), true),
      PI == json_read/2), true).
test(json_write_closed_stream,
     (Path = 'tests/tmp/json_closed_w.json',
      open(Path, write, S), close(S),
      catch(json_write(S, true), error(existence_error(stream, S), context(PI, _)), true),
      PI == json_write/2), true).
test(json_read_invalid_utf8_error,
     (Path = 'tests/tmp/json_bad_utf8_err.json',
      write_tmp_bytes(Path, [34,128,34]),
      setup_call_cleanup(open(Path, read, S),
       (catch(json_read(S, _), error(representation_error(character), context(PI, _)), true),
        PI == json_read/2),
       close(S))), true).
test(json_read_invalid_utf8_replace,
     (Path = 'tests/tmp/json_bad_utf8_rep.json',
      write_tmp_bytes(Path, [34,128,34]),
      current_prolog_flag(invalid_utf8, Old),
      setup_call_cleanup(set_prolog_flag(invalid_utf8, replace),
       setup_call_cleanup(open(Path, read, S),
        (json_read(S, string(A)), atom_codes(A, [0xfffd])),
        close(S)),
       set_prolog_flag(invalid_utf8, Old))), true).
test(json_read_no_position_spot,
     (Path = 'tests/tmp/json_nopos.json',
      write_tmp_text(Path, '0\n [1,]'),
      setup_call_cleanup(open(Path, read, S, [reposition(false)]),
       (\+ stream_property(S, position(_)),
        json_read(S, 0),
        catch(json_read(S, _),
         error(syntax_error(json), context(PI, syntax(stream(S,L,P,C),T))), true),
        [PI,L,P,C,T] == [json_read/2,2,5,5,']']),
       close(S))), true).
