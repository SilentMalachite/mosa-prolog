% library(json)（RFC 8259）。テストは tests/pl/lib_json.pl と tests/pl/japanese.pl。
% [] は原子 '[]' でもある。文字列を string/1 で包み、配列や true、false、null と区別する。
:- module(json, [json_atom/2, json_codes/2, json_read/2, json_write/2]).
:- set_prolog_flag(double_quotes, codes).
:- use_module(library(lists), [append/3]).

% 第2引数が変数なら書く。読むときは文書全体を確かめてから呼び手のパターンと照合する。
% open_string/2 は '[]' 以外のアトムを直接受け取れるので、中間コード列の二重展開を避ける。
json_atom(Value, Atom) :-
    (   var(Atom)
    ->  encode(Value, json_atom/2, Codes),
        atom_codes(Atom, Codes)
    ;   atom(Atom)
    ->  ( Atom == '[]' -> Source = "[]" ; Source = Atom ),
        document(Source, json_atom/2, Value)
    ;   throw(error(type_error(atom, Atom), context(json_atom/2, _)))
    ).

json_codes(Value, Codes) :-
    (   var(Codes)
    ->  encode(Value, json_codes/2, Codes)
    ;   ( Codes == [] ; Codes = [_|_] )
    ->  document(Codes, json_codes/2, Value)
    ;   throw(error(type_error(list, Codes), context(json_codes/2, _)))
    ).

document(Source, PI, Value) :-
    setup_call_cleanup(open_source(Source, PI, Stream),
                       read_source(Stream, PI, Parsed),
                       close(Stream)),
    Value = Parsed.

open_source(Source, PI, Stream) :-
    catch(open_string(Source, Stream),
          error(Formal, _),
          throw(error(Formal, context(PI, _)))).

read_source(Stream, PI, Parsed) :-
    catch(read_json(Stream, PI, Parsed),
          error(Formal, Context),
          rethrow_error(Formal, Context, PI)).

% syntax_at/3 が既に公開述語と位置情報を持っているときは、その Extra を保つ。
rethrow_error(Formal, Context, PI) :-
    (   nonvar(Context), Context = context(PI, _)
    ->  throw(error(Formal, Context))
    ;   throw(error(Formal, context(PI, _)))
    ).

check_text_stream(Stream, Dir, PI) :-
    (   var(Stream)
    ->  throw(error(instantiation_error, context(PI, _)))
    ;   true
    ),
    (   catch(stream_property(Stream, Dir),
              error(Formal, _),
              throw(error(Formal, context(PI, _))))
    ->  true
    ;   throw(error(permission_error(Dir, stream, Stream), context(PI, _)))
    ),
    (   stream_property(Stream, type(text))
    ->  true
    ;   throw(error(permission_error(Dir, binary_stream, Stream), context(PI, _)))
    ).

json_read(Stream, Value) :-
    check_text_stream(Stream, input, json_read/2),
    read_source(Stream, json_read/2, Parsed),
    Value = Parsed.

json_write(Stream, Value) :-
    check_text_stream(Stream, output, json_write/2),
    validate_value(Value, json_write/2),
    catch(write_value(Value, Stream),
          error(Formal, _),
          throw(error(Formal, context(json_write/2, _)))).

% 先読みを先に行い eof_action(error/reset) を処理してから位置を取る。
% 位置を公開しない標準入力などでは json_read/2 の呼び出し開始から数える。
% EOF は get_char/2 で消費し、end_of_stream(past) へ遷移させる。
read_json(S, PI, Value) :-
    peek_char(S, _),
    (   stream_property(S, position(stream_position(N, L, C)))
    ->  Start = at(S, PI, L, C, N)
    ;   Start = at(S, PI, 1, 1, 0)
    ),
    skip_space(Start, In),
    (   PI == json_read/2, peek_char(S, end_of_file)
    ->  get_char(S, _),
        Value = end_of_file
    ;   read_value(Value, In, Out),
        value_end(Value, Out)
    ).

% ストリームは自己区切り値なら先読みせず終え、数・真偽値・null は区切りを残す。
% アトムとコード列は末尾の空白の後に EOF が来るまで検査する。
value_end(Value, Out) :-
    Out = at(S, PI, _, _, _),
    (   PI == json_read/2
    ->  (   self_delimiting(Value)
        ->  true
        ;   peek_char(S, C),
            ( value_sep(C) -> true ; unexpected(Out) )
        )
    ;   skip_space(Out, End),
        ( peek_char(S, end_of_file) -> true ; unexpected(End) )
    ).

self_delimiting(object(_)).
self_delimiting([]).
self_delimiting([_|_]).
self_delimiting(string(_)).

% 8 鍵でフラットハッシュ表に乗る。数・真偽値・null の直後に許す区切りだけ並べる。
value_sep(end_of_file).
value_sep(' ').
value_sep('\t').
value_sep('\n').
value_sep('\r').
value_sep('{').
value_sep('[').
value_sep('"').

syntax_at(at(S, PI, L, C, N), Reason, Token) :-
    Extra = syntax(stream(S, L, C, N), Token),
    throw(error(syntax_error(Reason), context(PI, Extra))).

unexpected(In) :-
    In = at(S, _, _, _, _),
    peek_char(S, C),
    ( C == end_of_file -> Token = '' ; Token = C ),
    syntax_at(In, json, Token).

space_code(32).
space_code(9).
space_code(10).
space_code(13).

skip_space(at(S, PI, L, C, N), Out) :-
    skip_space_loop(S, PI, L, C, N, Out).

% 空白の連続で位置の at/5 を文字ごとに確保しない。
skip_space_loop(S, PI, L, C, N, Out) :-
    peek_code(S, Code),
    (   space_code(Code)
    ->  get_code(S, _),
        N1 is N + 1,
        ( Code =:= 10 -> L1 is L + 1, C1 = 1 ; L1 = L, C1 is C + 1 ),
        skip_space_loop(S, PI, L1, C1, N1, Out)
    ;   Out = at(S, PI, L, C, N)
    ).

% chars.cpp と同じく、改行は LF のみで、列と通算位置はスカラー値で数える。
advance(at(S, PI, L, C, N), at(S, PI, L1, C1, N1)) :-
    get_code(S, Code),
    N1 is N + 1,
    ( Code =:= 10 -> L1 is L + 1, C1 = 1 ; L1 = L, C1 is C + 1 ).

look(Code, at(S, _, _, _, _)) :-
    peek_code(S, Code).

take(Char, In, Out) :-
    In = at(S, _, _, _, _),
    peek_char(S, Char),
    advance(In, Out).

expect(Char, In, Out) :-
    ( take(Char, In, Out) -> true ; unexpected(In) ).

% DCG の { Goal } は call/1 と一時構造体を生むため、読み込みループは通常述語で書く。
read_value(Value, In, Out) :-
    (   take('{', In, After) -> Value = object(Pairs), collection('}', Pairs, After, Out)
    ;   take('[', In, After) -> collection(']', Value, After, Out)
    ;   take('"', In, After) -> Value = string(A), string_body(A, After, Out)
    ;   take(t, In, A1) -> expect(r, A1, A2), expect(u, A2, A3), expect(e, A3, Out), Value = true
    ;   take(f, In, A1) -> expect(a, A1, A2), expect(l, A2, A3), expect(s, A3, A4), expect(e, A4, Out), Value = false
    ;   take(n, In, A1) -> expect(u, A1, A2), expect(l, A2, A3), expect(l, A3, Out), Value = null
    ;   read_number(Value, In, Out)
    ).

collection(End, Items, In, Out) :-
    skip_space(In, After),
    ( take(End, After, Out) -> Items = [] ; items(End, Items, After, Out) ).

% コンマの直後には必ず要素が要る。キーの順序と重複はそのまま残す。
items(End, [Item|Rest], In, Out) :-
    (   End == '}'
    ->  expect('"', In, A1), string_body(Key, A1, A2),
        skip_space(A2, A3), expect(':', A3, A4), skip_space(A4, ValIn),
        Item = Key-Value
    ;   Item = Value,
        ValIn = In
    ),
    read_value(Value, ValIn, A5),
    skip_space(A5, A6),
    (   take(',', A6, A7)
    ->  skip_space(A7, Next),
        items(End, Rest, Next, Out)
    ;   expect(End, A6, Out),
        Rest = []
    ).

string_body(Atom, at(S, PI, L, C, N), Out) :-
    string_codes(Codes, S, PI, L, C, N, Out),
    atom_codes(Atom, Codes).

% 通常文字は第 1 引数インデックスで直接第 3 節へ入り、at/5 の確保と余分な分岐を避ける。
% 制御文字と EOF は string_bad_char/6 へ逃がすため、通常文字に改行は含まれず行番号は変わらない。
string_codes(Codes, S, PI, L, C, N, Out) :-
    get_code(S, Code),
    string_step(Code, Codes, S, PI, L, C, N, Out).

string_step(0'", [], S, PI, L, C, N, at(S, PI, L, C1, N1)) :- !,
    C1 is C + 1, N1 is N + 1.
string_step(0'\\, [Code|Rest], S, PI, L, C, N, Out) :- !,
    C1 is C + 1, N1 is N + 1,
    escaped_after(Code, at(S, PI, L, C, N), at(S, PI, L, C1, N1),
                  at(S, PI, L2, C2, N2)),
    string_codes(Rest, S, PI, L2, C2, N2, Out).
string_step(Code, Codes, S, PI, L, C, N, Out) :-
    (   Code < 32
    ->  string_bad_char(Code, S, PI, L, C, N)
    ;   C1 is C + 1, N1 is N + 1,
        Codes = [Code|Rest],
        string_codes(Rest, S, PI, L, C1, N1, Out)
    ).

string_bad_char(Code, S, PI, L, C, N) :-
    ( Code =:= -1 -> Token = '' ; char_code(Token, Code) ),
    syntax_at(at(S, PI, L, C, N), json, Token).

% バックスラッシュの位置を残し、孤立サロゲートの次の文字を誤って報告しない。
escaped_after(Code, Start, Next, End) :-
    (   take(u, Next, Hex)
    ->  hex_quad(Unit, Digits, Hex, After),
        unicode_scalar(Unit, Digits, Start, Code, After, End)
    ;   look(Escape, Next), escape_in(Escape, Code)
    ->  advance(Next, End)
    ;   unexpected(Next)
    ).

% スラッシュは読み込みだけ認める。入出力の表を分け、どちらも第1引数インデックスを効かせる。
escape_in(0'", 0'").
escape_in(0'\\, 0'\\).
escape_in(0'/, 0'/).
escape_in(0'b, 8).
escape_in(0'f, 12).
escape_in(0'n, 10).
escape_in(0'r, 13).
escape_in(0't, 9).

escape_out(0'", 0'").
escape_out(0'\\, 0'\\).
escape_out(8, 0'b).
escape_out(12, 0'f).
escape_out(10, 0'n).
escape_out(13, 0'r).
escape_out(9, 0't).

% RFC 8259 §8.2。通常の文字はここで確定し、選択点を文字ごとに積まない。
unicode_scalar(Unit, Digits, Start, Code, In, Out) :-
    (   ( Unit < 0xd800 ; Unit > 0xdfff )
    ->  Code = Unit,
        Out = In
    ;   Unit =< 0xdbff, take('\\', In, A1), take(u, A1, A2),
        hex_quad(Low, _, A2, Out), Low >= 0xdc00, Low =< 0xdfff
    ->  Code is 0x10000 + (Unit - 0xd800) * 1024 + Low - 0xdc00
    ;   atom_codes(Token, [0'\\,0'u|Digits]),
        syntax_at(Start, json, Token)
    ).

hex_quad(Unit, [W,X,Y,Z], In, Out) :-
    hex_digit(W, A, In, A1),
    hex_digit(X, B, A1, A2),
    hex_digit(Y, C, A2, A3),
    hex_digit(Z, D, A3, Out),
    Unit is ((A * 16 + B) * 16 + C) * 16 + D.

hex_digit(C, N, In, Out) :-
    look(C, In),
    (   decimal(C) -> N is C - 0'0
    ;   C >= 0'a, C =< 0'f -> N is C - 0'a + 10
    ;   C >= 0'A, C =< 0'F -> N is C - 0'A + 10
    ;   unexpected(In)
    ),
    advance(In, Out).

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

integer_part(Int, In, Out) :-
    (   take('-', In, A1)
    ->  Int = [0'-|Body],
        AfterSign = A1
    ;   Int = Body,
        AfterSign = In
    ),
    (   take('0', AfterSign, Out)
    ->  Body = [0'0]
    ;   required_digits(Body, [], AfterSign, Out)
    ).

exponent(Exp, In, Out) :-
    look(C, In),
    (   ( C =:= 0'e ; C =:= 0'E )
    ->  advance(In, A1),
        Exp = [C|Sign],
        (   take('-', A1, A2) -> Sign = [0'-|Tail]
        ;   take('+', A1, A2) -> Sign = [0'+|Tail]
        ;   Sign = Tail, A2 = A1
        ),
        required_digits(Tail, [], A2, Out)
    ;   Exp = [],
        Out = In
    ).

% number_codes/2 に補った .0 は例外の字面に含めず、公開述語と数の開始位置を伝える。
float_value(Start, Int, Suffix, Original, Number) :-
    append(Int, Suffix, Codes),
    catch(number_codes(Number, Codes), error(syntax_error(Reason), _),
          (append(Int, Original, Raw), atom_codes(Token, Raw), syntax_at(Start, Reason, Token))).

decimal(C) :-
    C >= 0'0, C =< 0'9.

required_digits([D|Ds], Tail, at(S, PI, L, C, N), Out) :-
    peek_code(S, D),
    (   decimal(D)
    ->  get_code(S, _),
        C1 is C + 1, N1 is N + 1,
        digits_loop(Ds, Tail, S, PI, L, C1, N1, Out)
    ;   unexpected(at(S, PI, L, C, N))
    ).

% 長い数の各桁で位置の at/5 を確保しない。数字に改行は無いため行番号は変わらない。
digits_loop(Codes, Tail, S, PI, L, C, N, Out) :-
    peek_code(S, D),
    (   decimal(D)
    ->  get_code(S, _),
        C1 is C + 1, N1 is N + 1,
        Codes = [D|Ds],
        digits_loop(Ds, Tail, S, PI, L, C1, N1, Out)
    ;   Codes = Tail,
        Out = at(S, PI, L, C, N)
    ).

% 不正な要素に出会っても途中まで書き込まないよう、出力前に値全体を検査する。
validate_value(Value, PI) :-
    (   acyclic_term(Value)
    ->  true
    ;   throw(error(resource_error(cyclic_term), context(PI, _)))
    ),
    (   ground(Value)
    ->  true
    ;   throw(error(instantiation_error, context(PI, _)))
    ),
    (   valid_value(Value)
    ->  true
    ;   throw(error(type_error(json_value, Value), context(PI, _)))
    ).

% 数だけ先に判定し、残りは鍵なし節の無い第 1 引数ディスパッチへ委ねて選択点と一時確保を省く。
% 非循環かつ ground が確定済みのため、valid_pairs/1 と valid_array/1 だけで真のリスト検査を兼ねる。
valid_value(Value) :-
    (   number(Value)
    ->  ( integer(Value) -> true ; abs(Value) < inf )
    ;   valid_term(Value)
    ).

valid_term(true).
valid_term(false).
valid_term(null).
valid_term([]).
valid_term(string(A)) :-
    atom(A).
valid_term(object(Pairs)) :-
    valid_pairs(Pairs).
valid_term([Item|Rest]) :-
    valid_value(Item),
    valid_array(Rest).

valid_pairs([]).
valid_pairs([Key-Value|Rest]) :-
    atom(Key),
    valid_value(Value),
    valid_pairs(Rest).

valid_array([]).
valid_array([Item|Rest]) :-
    valid_value(Item),
    valid_array(Rest).

encode(Value, PI, Codes) :-
    validate_value(Value, PI),
    emit_value(Value, Codes, []).

% validate_value/2 で形式が確定しているため、第 1 引数ディスパッチで選択点を積まずに出力する。
emit_value(Value, Codes, Tail) :-
    (   number(Value)
    ->  number_codes(Value, Digits),
        append(Digits, Tail, Codes)
    ;   emit_term(Value, Codes, Tail)
    ).

emit_term(true, [0't,0'r,0'u,0'e|Tail], Tail).
emit_term(false, [0'f,0'a,0'l,0's,0'e|Tail], Tail).
emit_term(null, [0'n,0'u,0'l,0'l|Tail], Tail).
emit_term([], [0'[,0']|Tail], Tail).
emit_term(string(A), Codes, Tail) :-
    emit_string(A, Codes, Tail).
emit_term(object(Pairs), [0'{|C1], Tail) :-
    emit_pairs(Pairs, C1, [0'}|Tail]).
emit_term([Item|Rest], [0'[|C1], Tail) :-
    emit_value(Item, C1, C2),
    emit_array_rest(Rest, C2, [0']|Tail]).

emit_pairs([], Tail, Tail).
emit_pairs([Key-Value|Rest], Codes, Tail) :-
    emit_string(Key, Codes, [0':|C1]),
    emit_value(Value, C1, C2),
    emit_pairs_rest(Rest, C2, Tail).

emit_pairs_rest([], Tail, Tail).
emit_pairs_rest([Key-Value|Rest], [0',|C1], Tail) :-
    emit_string(Key, C1, [0':|C2]),
    emit_value(Value, C2, C3),
    emit_pairs_rest(Rest, C3, Tail).

emit_array_rest([], Tail, Tail).
emit_array_rest([Item|Rest], [0',|C1], Tail) :-
    emit_value(Item, C1, C2),
    emit_array_rest(Rest, C2, Tail).

emit_string(A, [0'"|Codes], Tail) :-
    atom_codes(A, Raw),
    emit_chars(Raw, Codes, [0'"|Tail]).

emit_chars([], Tail, Tail).
emit_chars([C|Cs], Codes, Tail) :-
    (   escape_out(C, Escape)
    ->  Codes = [0'\\, Escape|Rest]
    ;   C < 32
    ->  High is C // 16, Low is C mod 16,
        hex_code(High, H), hex_code(Low, L),
        Codes = [0'\\, 0'u, 0'0, 0'0, H, L|Rest]
    ;   Codes = [C|Rest]
    ),
    emit_chars(Cs, Rest, Tail).

% ストリームへ直接書き出し、文書全体のコード列をヒープに積まない。
write_value(Value, S) :-
    (   number(Value)
    ->  write(S, Value)
    ;   write_term_val(Value, S)
    ).

write_term_val(true, S) :- write(S, true).
write_term_val(false, S) :- write(S, false).
write_term_val(null, S) :- write(S, null).
write_term_val([], S) :- write(S, '[]').
write_term_val(string(A), S) :- write_string(A, S).
write_term_val(object(Pairs), S) :-
    put_code(S, 0'{),
    write_pairs(Pairs, S),
    put_code(S, 0'}).
write_term_val([Item|Rest], S) :-
    put_code(S, 0'[),
    write_value(Item, S),
    write_array_rest(Rest, S),
    put_code(S, 0']).

write_pairs([], _).
write_pairs([Key-Value|Rest], S) :-
    write_string(Key, S),
    put_code(S, 0':),
    write_value(Value, S),
    write_pairs_rest(Rest, S).

write_pairs_rest([], _).
write_pairs_rest([Key-Value|Rest], S) :-
    put_code(S, 0',),
    write_string(Key, S),
    put_code(S, 0':),
    write_value(Value, S),
    write_pairs_rest(Rest, S).

write_array_rest([], _).
write_array_rest([Item|Rest], S) :-
    put_code(S, 0',),
    write_value(Item, S),
    write_array_rest(Rest, S).

write_string(A, S) :-
    put_code(S, 0'"),
    atom_codes(A, Raw),
    write_escaped_codes(Raw, S),
    put_code(S, 0'").

write_escaped_codes([], _).
write_escaped_codes([C|Cs], S) :-
    (   escape_out(C, Escape)
    ->  put_code(S, 0'\\), put_code(S, Escape)
    ;   C < 32
    ->  High is C // 16, Low is C mod 16,
        hex_code(High, H), hex_code(Low, L),
        put_code(S, 0'\\), put_code(S, 0'u),
        put_code(S, 0'0), put_code(S, 0'0),
        put_code(S, H), put_code(S, L)
    ;   put_code(S, C)
    ),
    write_escaped_codes(Cs, S).

hex_code(N, C) :-
    ( N < 10 -> C is 0'0 + N ; C is 0'a + N - 10 ).
