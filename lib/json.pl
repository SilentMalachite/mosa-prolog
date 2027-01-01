% library(json)（RFC 8259）。テストは tests/pl/lib_json.pl と tests/pl/japanese.pl。
% [] は原子 '[]' でもある。文字列を string/1 で包み、配列や true、false、null と区別する。
:- module(json, [json_atom/2, json_codes/2, json_read/2, json_write/2]).
:- set_prolog_flag(double_quotes, codes).
:- use_module(library(lists), [append/3]).

% 第2引数が変数なら書く。読むときは文書全体を確かめてから呼び手のパターンと照合する。
json_atom(Value, Atom) :-
    (   var(Atom)
    ->  encode(Value, json_atom/2, Codes),
        atom_codes(Atom, Codes)
    ;   atom_codes(Atom, Codes),
        document(Codes, json_atom/2, Value)
    ).

json_codes(Value, Codes) :-
    (   var(Codes)
    ->  encode(Value, json_codes/2, Codes)
    ;   ( Codes == [] ; Codes = [_|_] )
    ->  document(Codes, json_codes/2, Value)
    ;   throw(error(type_error(list, Codes), context(json_codes/2, _)))
    ).

document(Codes, PI, Value) :-
    setup_call_cleanup(open_string(Codes, Stream),
                       read_json(Stream, PI, Parsed),
                       close(Stream)),
    Value = Parsed.

json_read(Stream, Value) :-
    read_json(Stream, json_read/2, Parsed),
    Value = Parsed.

json_write(Stream, Value) :-
    encode(Value, json_write/2, Codes),
    atom_codes(Text, Codes),
    write(Stream, Text).

% ストリームでは次の値の手前で止める。アトムとコード列は前後の空白を除いてちょうど1個。
read_json(S, PI, Value) :-
    skip_space(S),
    (   PI == json_read/2, peek_char(S, end_of_file)
    ->  Value = end_of_file
    ;   read_value(S, Value), value_end(S, PI)
    ->  true
    ;   json_error(S, PI)
    ).

value_end(S, json_read/2) :-
    !,
    peek_char(S, C),
    ( C == end_of_file ; space(C) ).
value_end(S, _) :-
    skip_space(S),
    peek_char(S, end_of_file).

json_error(S, PI) :-
    (   stream_property(S, position(stream_position(N, Line, Col)))
    ->  peek_char(S, C),
        ( C == end_of_file -> Token = '' ; Token = C ),
        Extra = syntax(stream(S, Line, Col, N), Token)
    ;   true
    ),
    throw(error(syntax_error(json), context(PI, Extra))).

space(' ').
space('\t').
space('\n').
space('\r').

skip_space(S) :-
    peek_char(S, C),
    ( space(C) -> get_char(S, _), skip_space(S) ; true ).

% get_char/2 は照合に失敗しても1文字進むので、区切りは先読みする。
take(S, C) :-
    peek_char(S, C),
    get_char(S, _).

read_value(S, Value) :-
    (   take(S, '{') -> Value = object(Pairs), collection(S, '}', Pairs)
    ;   take(S, '[') -> collection(S, ']', Value)
    ;   take(S, '"') -> Value = string(A), string_body(S, A)
    ;   take(S, t) -> Value = true, take(S, r), take(S, u), take(S, e)
    ;   take(S, f) -> Value = false, take(S, a), take(S, l), take(S, s), take(S, e)
    ;   take(S, n) -> Value = null, take(S, u), take(S, l), take(S, l)
    ;   read_number(S, Value)
    ).

collection(S, End, Items) :-
    skip_space(S),
    ( take(S, End) -> Items = [] ; items(S, End, Items) ).

% コンマの直後には必ず要素が要る。キーの順序と重複はそのまま残す。
items(S, End, [Item|Rest]) :-
    (   End == '}'
    ->  take(S, '"'), string_body(S, Key), skip_space(S), take(S, ':'), skip_space(S),
        Item = Key-Value
    ;   Item = Value
    ),
    read_value(S, Value),
    skip_space(S),
    (   take(S, ',')
    ->  skip_space(S), items(S, End, Rest)
    ;   take(S, End), Rest = []
    ).

string_body(S, Atom) :-
    string_codes(S, Codes),
    atom_codes(Atom, Codes).

string_codes(S, Codes) :-
    peek_code(S, C),
    C >= 32,
    get_code(S, _),
    (   C =:= 0'"
    ->  Codes = []
    ;   Codes = [Code|Rest],
        ( C =:= 0'\\ -> escaped(S, Code) ; Code = C ),
        string_codes(S, Rest)
    ).

escaped(S, Code) :-
    (   take(S, u)
    ->  hex_quad(S, Unit), unicode_scalar(S, Unit, Code)
    ;   peek_code(S, Escape),
        ( Escape =:= 0'/ -> Code = 0'/ ; short_escape(Escape, Code) ),
        get_code(S, _)
    ).

% スラッシュは読み込むときだけエスケープを認め、ほかは出力でも同じ表を引く。
short_escape(0'", 0'").
short_escape(0'\\, 0'\\).
short_escape(0'b, 8).
short_escape(0'f, 12).
short_escape(0'n, 10).
short_escape(0'r, 13).
short_escape(0't, 9).

% RFC 8259 §8.2。Mosa の文字は Unicode スカラー値なので孤立サロゲートは受け取らない。
unicode_scalar(S, Unit, Code) :-
    (   Unit >= 0xd800, Unit =< 0xdbff
    ->  take(S, '\\'), take(S, u), hex_quad(S, Low),
        Low >= 0xdc00, Low =< 0xdfff,
        Code is 0x10000 + (Unit - 0xd800) * 1024 + Low - 0xdc00
    ;   ( Unit < 0xd800 ; Unit > 0xdfff ),
        Code = Unit
    ).

hex_quad(S, Unit) :-
    hex_digit(S, A), hex_digit(S, B), hex_digit(S, C), hex_digit(S, D),
    Unit is ((A * 16 + B) * 16 + C) * 16 + D.

hex_digit(S, N) :-
    peek_code(S, C),
    (   decimal(C) -> N is C - 0'0
    ;   C >= 0'a, C =< 0'f -> N is C - 0'a + 10
    ;   C >= 0'A, C =< 0'F, N is C - 0'A + 10
    ),
    get_code(S, _).

% Prolog 固有の数表記を通さないよう、先に JSON の字句だけを切り出す。
read_number(S, Number) :-
    ( take(S, '-') -> Codes = [0'-|Int] ; Codes = Int ),
    Int = [First|Rest],
    digit(S, First),
    ( First =:= 0'0 -> Rest = Fraction ; digits(S, Rest, Fraction) ),
    (   take(S, '.')
    ->  Fraction = [0'.,D|Ds], digit(S, D), digits(S, Ds, Exp)
    ;   % number_codes/2 は指数部の前に小数点を要する。
        ( peek_char(S, e) ; peek_char(S, 'E') )
    ->  Fraction = [0'.,0'0|Exp]
    ;   Fraction = Exp
    ),
    (   ( take(S, e) ; take(S, 'E') )
    ->  Exp = [0'e|Sign],
        ( take(S, '-') -> Sign = [0'-|Tail] ; take(S, '+') -> Sign = [0'+|Tail] ; Sign = Tail ),
        Tail = [E|Es], digit(S, E), digits(S, Es, [])
    ;   Exp = []
    ),
    number_codes(Number, Codes).

decimal(C) :-
    C >= 0'0, C =< 0'9.

digit(S, D) :-
    peek_code(S, D),
    decimal(D),
    get_code(S, _).

digits(S, Codes, Tail) :-
    ( digit(S, D) -> Codes = [D|Ds], digits(S, Ds, Tail) ; Codes = Tail ).

% 不正な要素に出会っても途中まで書き込まないよう、先に全体をコード列にする。
encode(Value, PI, Codes) :-
    (   acyclic_term(Value)
    ->  true
    ;   throw(error(resource_error(cyclic_term), context(PI, _)))
    ),
    (   ground(Value)
    ->  true
    ;   throw(error(instantiation_error, context(PI, _)))
    ),
    (   emit_value(Value, Codes, [])
    ->  true
    ;   throw(error(type_error(json_value, Value), context(PI, _)))
    ).

emit_value(true) --> "true".
emit_value(false) --> "false".
emit_value(null) --> "null".
emit_value(string(A)) --> emit_string(A).
emit_value(object(Pairs)) --> "{", emit_items(Pairs, object), "}".
emit_value(Items) --> { is_list(Items) }, "[", emit_items(Items, array), "]".
emit_value(N, Codes, Tail) :-
    ( integer(N) ; float(N), abs(N) < inf ),
    number_codes(N, Digits),
    append(Digits, Tail, Codes).

emit_items([], _) --> [].
emit_items([Item|Rest], Kind) -->
    emit_item(Kind, Item),
    ( { Rest == [] } -> [] ; ",", emit_items(Rest, Kind) ).

emit_item(object, Key-Value) --> emit_string(Key), ":", emit_value(Value).
emit_item(array, Value) --> emit_value(Value).

emit_string(A) -->
    { atom(A), atom_codes(A, Codes) },
    [0'"], emit_chars(Codes), [0'"].

emit_chars([]) --> [].
emit_chars([C|Cs]) -->
    (   { short_escape(Escape, C) } -> [0'\\, Escape]
    ;   { C < 32 } -> "\\u00", { High is C // 16, Low is C mod 16 }, hex_out(High), hex_out(Low)
    ;   [C]
    ),
    emit_chars(Cs).

hex_out(N) -->
    { ( N < 10 -> C is 0'0 + N ; C is 0'a + N - 10 ) },
    [C].
