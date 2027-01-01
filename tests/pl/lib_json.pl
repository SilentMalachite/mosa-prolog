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
test(json_inf, json_atom(1.0Inf, _), error(type_error(json_value, _))).
test(json_nan, json_codes(1.5NaN, _), error(type_error(json_value, _))).
