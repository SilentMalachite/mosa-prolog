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
    write_codes(Stream, Codes).

% アトム表は GC の対象外なので、ストリームに書く文書全体をアトムにしない。
write_codes(_, []).
write_codes(S, [C|Cs]) :-
    put_code(S, C),
    write_codes(S, Cs).

% 読み込みの DCG は入力位置を受け渡す。位置を公開しない標準入力などでは
% json_read/2 の呼び出し開始から数える。先読みでは位置を進めない。
read_json(S, PI, Value) :-
    (   nonvar(S), stream_property(S, position(stream_position(N, L, C)))
    ->  Start = at(S, PI, L, C, N)
    ;   Start = at(S, PI, 1, 1, 0)
    ),
    skip_space(Start, In),
    (   PI == json_read/2, peek_char(S, end_of_file)
    ->  Value = end_of_file
    ;   read_value(Value, In, Out),
        value_end(Out)
    ).

% ストリームは次の値との区切りを残し、アトムとコード列は末尾まで検査する。
value_end(Out) :-
    Out = at(S, PI, _, _, _),
    (   PI == json_read/2
    ->  peek_char(S, C),
        ( C == end_of_file -> true ; space(C) -> true ; unexpected(Out, _) )
    ;   skip_space(Out, End),
        ( peek_char(S, end_of_file) -> true ; unexpected(End, _) )
    ).

syntax_at(at(S, PI, L, C, N), Reason, Token) :-
    Extra = syntax(stream(S, L, C, N), Token),
    throw(error(syntax_error(Reason), context(PI, Extra))).

unexpected(In, _) :-
    In = at(S, _, _, _, _),
    peek_char(S, C),
    ( C == end_of_file -> Token = '' ; Token = C ),
    syntax_at(In, json, Token).

space(' ').
space('\t').
space('\n').
space('\r').

skip_space(In, Out) :-
    In = at(S, _, _, _, _),
    peek_char(S, C),
    ( space(C) -> advance(In, Next), skip_space(Next, Out) ; Out = In ).

% chars.cpp と同じく、改行は LF のみで、列と通算位置はスカラー値で数える。
advance(at(S, PI, L, C, N), at(S, PI, L1, C1, N1)) :-
    get_code(S, Code),
    N1 is N + 1,
    ( Code =:= 10 -> L1 is L + 1, C1 = 1 ; L1 = L, C1 is C + 1 ).

look(Code, In, In) :-
    In = at(S, _, _, _, _),
    peek_code(S, Code).

take(Char, In, Out) :-
    In = at(S, _, _, _, _),
    peek_char(S, Char),
    advance(In, Out).

expect(Char) --> ( take(Char) -> [] ; unexpected ).

read_value(Value) -->
    (   take('{') -> { Value = object(Pairs) }, collection('}', Pairs)
    ;   take('[') -> collection(']', Value)
    ;   take('"') -> { Value = string(A) }, string_body(A)
    ;   take(t) -> expect(r), expect(u), expect(e), { Value = true }
    ;   take(f) -> expect(a), expect(l), expect(s), expect(e), { Value = false }
    ;   take(n) -> expect(u), expect(l), expect(l), { Value = null }
    ;   read_number(Value)
    ).

collection(End, Items) -->
    skip_space,
    ( take(End) -> { Items = [] } ; items(End, Items) ).

% コンマの直後には必ず要素が要る。キーの順序と重複はそのまま残す。
items(End, [Item|Rest]) -->
    (   { End == '}' }
    ->  expect('"'), string_body(Key), skip_space, expect(':'), skip_space,
        { Item = Key-Value }
    ;   { Item = Value }
    ),
    read_value(Value),
    skip_space,
    (   take(',')
    ->  skip_space, items(End, Rest)
    ;   expect(End), { Rest = [] }
    ).

string_body(Atom) -->
    string_codes(Codes),
    { atom_codes(Atom, Codes) }.

string_codes(Codes) -->
    look(C),
    (   { C =:= 0'" } -> advance, { Codes = [] }
    ;   { C < 32 } -> unexpected
    ;   { Codes = [Code|Rest] },
        ( { C =:= 0'\\ } -> escaped(Code) ; advance, { Code = C } ),
        string_codes(Rest)
    ).

% バックスラッシュの位置を残し、孤立サロゲートの次の文字を誤って報告しない。
escaped(Code, Start, End) :-
    advance(Start, Next),
    (   take(u, Next, Hex)
    ->  hex_quad(Unit, Digits, Hex, After),
        unicode_scalar(Unit, Digits, Start, Code, After, End)
    ;   take('/', Next, End) -> Code = 0'/
    ;   look(Escape, Next, Next), short_escape(Escape, Code) -> advance(Next, End)
    ;   unexpected(Next, End)
    ).

% スラッシュは読み込むときだけエスケープを認め、ほかは出力でも同じ表を引く。
short_escape(0'", 0'").
short_escape(0'\\, 0'\\).
short_escape(0'b, 8).
short_escape(0'f, 12).
short_escape(0'n, 10).
short_escape(0'r, 13).
short_escape(0't, 9).

% RFC 8259 §8.2。通常の文字はここで確定し、選択点を文字ごとに積まない。
unicode_scalar(Unit, Digits, Start, Code) -->
    (   { Unit < 0xd800 ; Unit > 0xdfff }
    ->  { Code = Unit }
    ;   { Unit =< 0xdbff }, take('\\'), take(u), hex_quad(Low, _),
        { Low >= 0xdc00, Low =< 0xdfff }
    ->  { Code is 0x10000 + (Unit - 0xd800) * 1024 + Low - 0xdc00 }
    ;   { atom_codes(Token, [0'\\,0'u|Digits]), syntax_at(Start, json, Token) }
    ).

hex_quad(Unit, [W,X,Y,Z]) -->
    hex_digit(W, A), hex_digit(X, B), hex_digit(Y, C), hex_digit(Z, D),
    { Unit is ((A * 16 + B) * 16 + C) * 16 + D }.

hex_digit(C, N) -->
    look(C),
    (   { decimal(C) } -> { N is C - 0'0 }
    ;   { C >= 0'a, C =< 0'f } -> { N is C - 0'a + 10 }
    ;   { C >= 0'A, C =< 0'F } -> { N is C - 0'A + 10 }
    ;   unexpected
    ),
    advance.

% Prolog 固有の数表記を通さないよう、先に JSON の字句だけを切り出す。
read_number(Number, Start, End) :-
    integer_part(Int, Start, After),
    (   take('.', After, Point)
    ->  required_digits(Ds, Exp, Point, E),
        exponent(Exp, E, End),
        float_value(Start, Int, [0'.|Ds], [0'.|Ds], Number)
    ;   exponent(Exp, After, End),
        (   Exp == []
        ->  number_codes(Number, Int)
        ;   float_value(Start, Int, [0'.,0'0|Exp], Exp, Number)
        )
    ).

integer_part(Int) -->
    ( take('-') -> { Int = [0'-|Body] } ; { Int = Body } ),
    (   take('0') -> { Body = [0'0] }
    ;   required_digits(Body, [])
    ).

exponent(Exp) -->
    look(C),
    (   { C =:= 0'e ; C =:= 0'E }
    ->  advance, { Exp = [C|Sign] },
        (   take('-') -> { Sign = [0'-|Tail] }
        ;   take('+') -> { Sign = [0'+|Tail] }
        ;   { Sign = Tail }
        ),
        required_digits(Tail, [])
    ;   { Exp = [] }
    ).

% number_codes/2 に補った .0 は例外の字面に含めず、公開述語と数の開始位置を伝える。
float_value(Start, Int, Suffix, Original, Number) :-
    append(Int, Suffix, Codes),
    catch(number_codes(Number, Codes), error(syntax_error(Reason), _),
          (append(Int, Original, Raw), atom_codes(Token, Raw), syntax_at(Start, Reason, Token))).

decimal(C) :-
    C >= 0'0, C =< 0'9.

required_digits([D|Ds], Tail) -->
    look(D),
    ( { decimal(D) } -> advance, digits(Ds, Tail) ; unexpected ).

digits(Codes, Tail) -->
    look(D),
    (   { decimal(D) }
    ->  advance, { Codes = [D|Ds] }, digits(Ds, Tail)
    ;   { Codes = Tail }
    ).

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
% 入力は具体化済みで各要素の表現は一意。次の要素まで前の選択点を残さない。
emit_items([Item|Rest], Kind) -->
    emit_item(Kind, Item), !,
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
