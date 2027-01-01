% library(svg)（宣言的 2D ベクタ描画・SVG 1.1）。テストは tests/pl/lib_svg.pl と tests/pl/japanese.pl。
% 書き出し前に文書全体を検証し、不正な項による途中書き込みや既存ファイルの破壊を防ぐ。
% 公開述語の例外文脈はすべて context(PI, _) に統一する。
:- module(svg, [svg_atom/2, svg_codes/2, svg_write/2, svg_file/2]).
:- set_prolog_flag(double_quotes, codes).

% 既束縛アトムとの照合時は codes 比較にし、不一致結果が AtomTable へ残るのを防ぐ。
svg_atom(Doc, Atom) :-
    validate_doc(Doc, svg_atom/2),
    must_be_atom_or_var(Atom, svg_atom/2),
    (   var(Atom)
    ->  catch(with_output_to(atom(Out), write_doc_current(Doc)),
              error(Formal, _),
              throw(error(Formal, context(svg_atom/2, _)))),
        Atom = Out
    ;   catch(with_output_to(codes(Out), write_doc_current(Doc)),
              error(Formal, _),
              throw(error(Formal, context(svg_atom/2, _)))),
        atom_codes(Atom, Expected),
        Out == Expected
    ).

% 部分リスト指定時に with_output_to/2 が instantiation_error を出さないよう、一旦変数に受ける。
svg_codes(Doc, Codes) :-
    validate_doc(Doc, svg_codes/2),
    must_be_code_list_or_partial(Codes, svg_codes/2),
    catch(with_output_to(codes(Out), write_doc_current(Doc)),
          error(Formal, _),
          throw(error(Formal, context(svg_codes/2, _)))),
    Codes = Out.

svg_write(Stream, Doc) :-
    check_text_stream(Stream, output, svg_write/2),
    validate_doc(Doc, svg_write/2),
    catch(write_doc(Doc, Stream),
          error(Formal, _),
          throw(error(Formal, context(svg_write/2, _)))).

svg_file(Path, Doc) :-
    must_be_atom(Path, svg_file/2),
    validate_doc(Doc, svg_file/2),
    catch(setup_call_cleanup(open(Path, write, S, [encoding('UTF-8')]),
                             write_doc(Doc, S),
                             close(S)),
          error(Formal, _),
          throw(error(Formal, context(svg_file/2, _)))).

write_doc_current(Doc) :-
    current_output(S),
    write_doc(Doc, S).

% --- 引数・ストリーム検証 ---

must_be_atom(X, PI) :-
    (   var(X)
    ->  throw(error(instantiation_error, context(PI, _)))
    ;   atom(X)
    ->  true
    ;   throw(error(type_error(atom, X), context(PI, _)))
    ).

must_be_atom_or_var(X, PI) :-
    (   var(X) -> true
    ;   atom(X) -> true
    ;   throw(error(type_error(atom, X), context(PI, _)))
    ).

% 循環リストを Prolog の再帰で辿らないよう length/2 で形状を検査してから各要素を確かめる。
must_be_code_list_or_partial(List, PI) :-
    must_be_list_or_partial(List, PI),
    check_code_elems(List, PI).

must_be_list_or_partial(List, PI) :-
    (   catch(length_once(List), error(Formal, _), throw(error(Formal, context(PI, _)))),
        fail
    ;   true
    ).

length_once(List) :-
    length(List, _),
    !.

% atom_codes/2・json_codes/2 と揃え、非整数要素と Unicode スカラー外コードを例外にする。
check_code_elems(L, PI) :-
    (   var(L) -> true
    ;   L == [] -> true
    ;   L = [C|Rest],
        check_code_elem(C, PI),
        check_code_elems(Rest, PI)
    ).

check_code_elem(C, PI) :-
    (   var(C) -> true
    ;   \+ integer(C) -> throw(error(type_error(integer, C), context(PI, _)))
    ;   ( C < 0 ; C > 0x10FFFF ; ( C >= 0xD800, C =< 0xDFFF ) )
    ->  throw(error(representation_error(character_code), context(PI, _)))
    ;   true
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

% --- 文書検証 ---

validate_doc(Doc, PI) :-
    (   acyclic_term(Doc)
    ->  true
    ;   throw(error(resource_error(cyclic_term), context(PI, _)))
    ),
    (   ground(Doc)
    ->  true
    ;   throw(error(instantiation_error, context(PI, _)))
    ),
    (   valid_doc(Doc)
    ->  true
    ;   throw(error(type_error(svg_document, Doc), context(PI, _)))
    ).

valid_doc(svg(W, H, Elements)) :-
    pos_num(W),
    pos_num(H),
    valid_elements(Elements).
valid_doc(svg(W, H, Attrs, Elements)) :-
    pos_num(W),
    pos_num(H),
    valid_attrs(Attrs, [width, height]),
    valid_elements(Elements).

valid_elements([]).
valid_elements([Elem|Rest]) :-
    valid_element(Elem),
    valid_elements(Rest).

valid_element(rect(X, Y, W, H, Attrs)) :-
    finite_num(X), finite_num(Y), non_neg_num(W), non_neg_num(H),
    valid_attrs(Attrs, [x, y, width, height]).
valid_element(circle(CX, CY, R, Attrs)) :-
    finite_num(CX), finite_num(CY), non_neg_num(R),
    valid_attrs(Attrs, [cx, cy, r]).
valid_element(ellipse(CX, CY, RX, RY, Attrs)) :-
    finite_num(CX), finite_num(CY), non_neg_num(RX), non_neg_num(RY),
    valid_attrs(Attrs, [cx, cy, rx, ry]).
valid_element(line(X1, Y1, X2, Y2, Attrs)) :-
    finite_num(X1), finite_num(Y1), finite_num(X2), finite_num(Y2),
    valid_attrs(Attrs, [x1, y1, x2, y2]).
valid_element(polyline(Points, Attrs)) :-
    valid_points(Points),
    valid_attrs(Attrs, [points]).
valid_element(polygon(Points, Attrs)) :-
    valid_points(Points),
    valid_attrs(Attrs, [points]).
valid_element(path(Spec, Attrs)) :-
    valid_path_spec(Spec),
    valid_attrs(Attrs, [d]).
valid_element(text(X, Y, Content, Attrs)) :-
    finite_num(X), finite_num(Y),
    valid_text_content(Content),
    valid_attrs(Attrs, [x, y]).
valid_element(group(Attrs, Children)) :-
    valid_attrs(Attrs, []),
    valid_elements(Children).
valid_element(defs(Children)) :-
    valid_elements(Children).
valid_element(use(Href, X, Y, Attrs)) :-
    valid_xml_atom(Href),
    finite_num(X), finite_num(Y),
    valid_attrs(Attrs, [href, x, y]).
valid_element(title(Content)) :-
    valid_text_content(Content).
valid_element(linear_gradient(Id, X1, Y1, X2, Y2, Stops)) :-
    valid_xml_atom(Id),
    valid_coord_or_atom(X1), valid_coord_or_atom(Y1),
    valid_coord_or_atom(X2), valid_coord_or_atom(Y2),
    valid_stops(Stops).
valid_element(radial_gradient(Id, CX, CY, R, Stops)) :-
    valid_xml_atom(Id),
    valid_coord_or_atom(CX), valid_coord_or_atom(CY),
    valid_non_neg_or_atom(R),
    valid_stops(Stops).
valid_element(element(Tag, Attrs, Children)) :-
    valid_xml_name(Tag),
    valid_attrs(Attrs, []),
    valid_generic_children(Children).

valid_generic_children([]).
valid_generic_children([Child|Rest]) :-
    (   Child = text_node(Content)
    ->  valid_text_content(Content)
    ;   valid_element(Child)
    ),
    valid_generic_children(Rest).

valid_stops([]).
valid_stops([Stop|Rest]) :-
    valid_stop(Stop),
    valid_stops(Rest).

valid_stop(stop(Offset, Color)) :-
    valid_coord_or_atom(Offset),
    valid_xml_atom(Color).
valid_stop(stop(Offset, Color, Opacity)) :-
    valid_coord_or_atom(Offset),
    valid_xml_atom(Color),
    unit_num(Opacity).

valid_points([]).
valid_points([X-Y|Rest]) :-
    finite_num(X),
    finite_num(Y),
    valid_points(Rest).

% ISO Prolog では atom([]) が真のため、リスト形状の判定を先に行う。
valid_path_spec(Spec) :-
    (   is_list_shape(Spec)
    ->  valid_path_cmds(Spec)
    ;   valid_xml_atom(Spec)
    ).

valid_path_cmds([]).
valid_path_cmds([Cmd|Rest]) :-
    valid_path_cmd(Cmd),
    valid_path_cmds(Rest).

valid_path_cmd(m(X, Y)) :- finite_num(X), finite_num(Y).
valid_path_cmd(mr(DX, DY)) :- finite_num(DX), finite_num(DY).
valid_path_cmd(l(X, Y)) :- finite_num(X), finite_num(Y).
valid_path_cmd(lr(DX, DY)) :- finite_num(DX), finite_num(DY).
valid_path_cmd(h(X)) :- finite_num(X).
valid_path_cmd(hr(DX)) :- finite_num(DX).
valid_path_cmd(v(Y)) :- finite_num(Y).
valid_path_cmd(vr(DY)) :- finite_num(DY).
valid_path_cmd(q(CX, CY, X, Y)) :-
    finite_num(CX), finite_num(CY), finite_num(X), finite_num(Y).
valid_path_cmd(qr(CDX, CDY, DX, DY)) :-
    finite_num(CDX), finite_num(CDY), finite_num(DX), finite_num(DY).
valid_path_cmd(c(X1, Y1, X2, Y2, X, Y)) :-
    finite_num(X1), finite_num(Y1), finite_num(X2), finite_num(Y2),
    finite_num(X), finite_num(Y).
valid_path_cmd(cr(DX1, DY1, DX2, DY2, DX, DY)) :-
    finite_num(DX1), finite_num(DY1), finite_num(DX2), finite_num(DY2),
    finite_num(DX), finite_num(DY).
valid_path_cmd(a(RX, RY, Rot, Large, Sweep, X, Y)) :-
    non_neg_num(RX), non_neg_num(RY), finite_num(Rot),
    flag01(Large), flag01(Sweep),
    finite_num(X), finite_num(Y).
valid_path_cmd(ar(RX, RY, Rot, Large, Sweep, DX, DY)) :-
    non_neg_num(RX), non_neg_num(RY), finite_num(Rot),
    flag01(Large), flag01(Sweep),
    finite_num(DX), finite_num(DY).
valid_path_cmd(z).

% 大量 arc 検証時に選択点を積み上げないよう -> ; で確定させる。
flag01(V) :-
    ( V == 0 -> true ; V == 1 ).

% ルートや図形要素では固定属性を禁止一覧として Seen に渡し、重複指定も同時に弾く。
valid_attrs([], _).
valid_attrs([Attr|Rest], Seen) :-
    compound(Attr),
    functor(Attr, Name, 1),
    valid_xml_name(Name),
    \+ member_eq(Name, Seen),
    arg(1, Attr, Value),
    valid_attr_value(Name, Value),
    valid_attrs(Rest, [Name|Seen]).

valid_attr_value(Name, Value) :-
    (   Name == transform, is_list_shape(Value)
    ->  valid_transforms(Value)
    ;   valid_coord_or_atom(Value)
    ).

is_list_shape([]).
is_list_shape([_|_]).

valid_transforms([]).
valid_transforms([T|Rest]) :-
    valid_transform(T),
    valid_transforms(Rest).

valid_transform(translate(TX)) :- finite_num(TX).
valid_transform(translate(TX, TY)) :- finite_num(TX), finite_num(TY).
valid_transform(rotate(Deg)) :- finite_num(Deg).
valid_transform(rotate(Deg, CX, CY)) :-
    finite_num(Deg), finite_num(CX), finite_num(CY).
valid_transform(scale(S)) :- finite_num(S).
valid_transform(scale(SX, SY)) :- finite_num(SX), finite_num(SY).
valid_transform(skew_x(Deg)) :- finite_num(Deg).
valid_transform(skew_y(Deg)) :- finite_num(Deg).
valid_transform(matrix(A, B, C, D, E, F)) :-
    finite_num(A), finite_num(B), finite_num(C),
    finite_num(D), finite_num(E), finite_num(F).

member_eq(X, [H|T]) :-
    ( X == H -> true ; member_eq(X, T) ).

% --- 基本型検証 ---

finite_num(N) :-
    number(N),
    ( integer(N) -> true ; abs(N) < inf ).

pos_num(N) :-
    finite_num(N),
    N > 0.

non_neg_num(N) :-
    finite_num(N),
    N >= 0.

unit_num(N) :-
    finite_num(N),
    N >= 0,
    N =< 1.

valid_text_content(Content) :-
    ( finite_num(Content) -> true ; valid_xml_atom(Content) ).

valid_coord_or_atom(V) :-
    ( finite_num(V) -> true ; valid_xml_atom(V) ).

% SVG 1.1 §13.2.3 に従い、radialGradient の数値半径 r は非負に限定する。
valid_non_neg_or_atom(V) :-
    ( number(V) -> non_neg_num(V) ; valid_xml_atom(V) ).

% XML Namespaces 1.0 の QName（NCName または NCName:NCName）のみ許可する。
valid_xml_name(Name) :-
    atom(Name),
    atom_codes(Name, [First|Rest]),
    xml_ncname_start(First),
    xml_qname_rest(Rest, no_colon).

xml_ncname_start(C) :-
    (   C >= 0'A, C =< 0'Z -> true
    ;   C >= 0'a, C =< 0'z -> true
    ;   C =:= 0'_
    ).

xml_ncname_char(C) :-
    (   xml_ncname_start(C) -> true
    ;   C >= 0'0, C =< 0'9 -> true
    ;   C =:= 0'- -> true
    ;   C =:= 0'.
    ).

xml_qname_rest([], _).
xml_qname_rest([C|Rest], State) :-
    (   C =:= 0':
    ->  State == no_colon,
        Rest = [Next|Tail],
        xml_ncname_start(Next),
        xml_qname_rest(Tail, has_colon)
    ;   xml_ncname_char(C),
        xml_qname_rest(Rest, State)
    ).

valid_xml_atom(A) :-
    atom(A),
    atom_codes(A, Cs),
    valid_xml_codes(Cs).

% XML 1.0 が禁止する制御文字と非文字（0xFFFE, 0xFFFF）を拒否する。
valid_xml_codes([]).
valid_xml_codes([C|Rest]) :-
    valid_xml_code(C),
    valid_xml_codes(Rest).

valid_xml_code(C) :-
    (   C =:= 9 -> true
    ;   C =:= 10 -> true
    ;   C =:= 13 -> true
    ;   C >= 32, C =\= 0xFFFE, C =\= 0xFFFF
    ).

% --- 直接ストリーム書き出し ---

write_doc(svg(W, H, Elements), S) :-
    write_svg_root(W, H, [], Elements, S).
write_doc(svg(W, H, Attrs, Elements), S) :-
    write_svg_root(W, H, Attrs, Elements, S).

write_svg_root(W, H, Attrs, Elements, S) :-
    write_svg_open(W, H, Attrs, S),
    write_elements(Elements, S),
    write(S, '</svg>').

write_svg_open(W, H, Attrs, S) :-
    write(S, '<svg'),
    (   take_attr(xmlns, Attrs, XmlnsVal, Attrs1)
    ->  write_val_attr(xmlns, XmlnsVal, S)
    ;   write(S, ' xmlns="http://www.w3.org/2000/svg"'),
        Attrs1 = Attrs
    ),
    write_num_attr(width, W, S),
    write_num_attr(height, H, S),
    (   has_attr_named(viewBox, Attrs1)
    ->  true
    ;   write(S, ' viewBox="0 0 '),
        write(S, W),
        put_code(S, 32),
        write(S, H),
        put_code(S, 0'")
    ),
    write_attrs(Attrs1, S),
    put_code(S, 0'>).

take_attr(Name, [Attr|Rest], Val, Remaining) :-
    (   functor(Attr, Name, 1)
    ->  arg(1, Attr, Val),
        Remaining = Rest
    ;   Remaining = [Attr|Tail],
        take_attr(Name, Rest, Val, Tail)
    ).

has_attr_named(Name, [Attr|Rest]) :-
    (   functor(Attr, Name, 1)
    ->  true
    ;   has_attr_named(Name, Rest)
    ).

write_elements([], _).
write_elements([Elem|Rest], S) :-
    write_element(Elem, S),
    write_elements(Rest, S).

write_element(Elem, S) :-
    (   write_shape_elem(Elem, S)
    ->  true
    ;   write_other_elem(Elem, S)
    ).

write_shape_elem(rect(X, Y, W, H, Attrs), S) :-
    write(S, '<rect'),
    write_num_attr(x, X, S), write_num_attr(y, Y, S),
    write_num_attr(width, W, S), write_num_attr(height, H, S),
    write_attrs(Attrs, S),
    write(S, '/>').
write_shape_elem(circle(CX, CY, R, Attrs), S) :-
    write(S, '<circle'),
    write_num_attr(cx, CX, S), write_num_attr(cy, CY, S),
    write_num_attr(r, R, S),
    write_attrs(Attrs, S),
    write(S, '/>').
write_shape_elem(ellipse(CX, CY, RX, RY, Attrs), S) :-
    write(S, '<ellipse'),
    write_num_attr(cx, CX, S), write_num_attr(cy, CY, S),
    write_num_attr(rx, RX, S), write_num_attr(ry, RY, S),
    write_attrs(Attrs, S),
    write(S, '/>').
write_shape_elem(line(X1, Y1, X2, Y2, Attrs), S) :-
    write(S, '<line'),
    write_num_attr(x1, X1, S), write_num_attr(y1, Y1, S),
    write_num_attr(x2, X2, S), write_num_attr(y2, Y2, S),
    write_attrs(Attrs, S),
    write(S, '/>').
write_shape_elem(polyline(Points, Attrs), S) :-
    write(S, '<polyline points="'),
    write_points(Points, S),
    put_code(S, 0'"),
    write_attrs(Attrs, S),
    write(S, '/>').
write_shape_elem(polygon(Points, Attrs), S) :-
    write(S, '<polygon points="'),
    write_points(Points, S),
    put_code(S, 0'"),
    write_attrs(Attrs, S),
    write(S, '/>').
write_shape_elem(path(Spec, Attrs), S) :-
    write(S, '<path d="'),
    write_path_spec(Spec, S),
    put_code(S, 0'"),
    write_attrs(Attrs, S),
    write(S, '/>').

write_other_elem(text(X, Y, Content, Attrs), S) :-
    write(S, '<text'),
    write_num_attr(x, X, S), write_num_attr(y, Y, S),
    write_attrs(Attrs, S),
    put_code(S, 0'>),
    write_text_content(Content, S),
    write(S, '</text>').
write_other_elem(group(Attrs, Children), S) :-
    write(S, '<g'),
    write_attrs(Attrs, S),
    put_code(S, 0'>),
    write_elements(Children, S),
    write(S, '</g>').
write_other_elem(defs(Children), S) :-
    write(S, '<defs>'),
    write_elements(Children, S),
    write(S, '</defs>').
write_other_elem(use(Href, X, Y, Attrs), S) :-
    write(S, '<use'),
    write_val_attr(href, Href, S),
    write_num_attr(x, X, S), write_num_attr(y, Y, S),
    write_attrs(Attrs, S),
    write(S, '/>').
write_other_elem(title(Content), S) :-
    write(S, '<title>'),
    write_text_content(Content, S),
    write(S, '</title>').
write_other_elem(linear_gradient(Id, X1, Y1, X2, Y2, Stops), S) :-
    write(S, '<linearGradient'),
    write_val_attr(id, Id, S),
    write_val_attr(x1, X1, S), write_val_attr(y1, Y1, S),
    write_val_attr(x2, X2, S), write_val_attr(y2, Y2, S),
    put_code(S, 0'>),
    write_stops(Stops, S),
    write(S, '</linearGradient>').
write_other_elem(radial_gradient(Id, CX, CY, R, Stops), S) :-
    write(S, '<radialGradient'),
    write_val_attr(id, Id, S),
    write_val_attr(cx, CX, S), write_val_attr(cy, CY, S),
    write_val_attr(r, R, S),
    put_code(S, 0'>),
    write_stops(Stops, S),
    write(S, '</radialGradient>').
write_other_elem(element(Tag, Attrs, Children), S) :-
    put_code(S, 0'<),
    write(S, Tag),
    write_attrs(Attrs, S),
    (   Children == []
    ->  write(S, '/>')
    ;   put_code(S, 0'>),
        write_generic_children(Children, S),
        write(S, '</'),
        write(S, Tag),
        put_code(S, 0'>)
    ).

write_generic_children([], _).
write_generic_children([Child|Rest], S) :-
    (   Child = text_node(Content)
    ->  write_text_content(Content, S)
    ;   write_element(Child, S)
    ),
    write_generic_children(Rest, S).

write_stops([], _).
write_stops([Stop|Rest], S) :-
    write_stop(Stop, S),
    write_stops(Rest, S).

write_stop(stop(Offset, Color), S) :-
    write(S, '<stop'),
    write_val_attr(offset, Offset, S),
    write_val_attr('stop-color', Color, S),
    write(S, '/>').
write_stop(stop(Offset, Color, Opacity), S) :-
    write(S, '<stop'),
    write_val_attr(offset, Offset, S),
    write_val_attr('stop-color', Color, S),
    write_num_attr('stop-opacity', Opacity, S),
    write(S, '/>').

write_points([], _).
write_points([X-Y|Rest], S) :-
    write(S, X), put_code(S, 0',), write(S, Y),
    (   Rest == []
    ->  true
    ;   put_code(S, 32),
        write_points(Rest, S)
    ).

write_path_spec(Spec, S) :-
    (   is_list_shape(Spec)
    ->  write_path_cmds(Spec, S)
    ;   write_escaped_atom(Spec, S)
    ).

write_path_cmds([], _).
write_path_cmds([Cmd|Rest], S) :-
    write_path_cmd(Cmd, S),
    (   Rest == []
    ->  true
    ;   put_code(S, 32),
        write_path_cmds(Rest, S)
    ).

write_path_cmd(m(X, Y), S) :-
    write_cmd_nums('M', [X, Y], S).
write_path_cmd(mr(DX, DY), S) :-
    write_cmd_nums(m, [DX, DY], S).
write_path_cmd(l(X, Y), S) :-
    write_cmd_nums('L', [X, Y], S).
write_path_cmd(lr(DX, DY), S) :-
    write_cmd_nums(l, [DX, DY], S).
write_path_cmd(h(X), S) :-
    write_cmd_nums('H', [X], S).
write_path_cmd(hr(DX), S) :-
    write_cmd_nums(h, [DX], S).
write_path_cmd(v(Y), S) :-
    write_cmd_nums('V', [Y], S).
write_path_cmd(vr(DY), S) :-
    write_cmd_nums(v, [DY], S).
write_path_cmd(q(CX, CY, X, Y), S) :-
    write_cmd_nums('Q', [CX, CY, X, Y], S).
write_path_cmd(qr(CDX, CDY, DX, DY), S) :-
    write_cmd_nums(q, [CDX, CDY, DX, DY], S).
write_path_cmd(c(X1, Y1, X2, Y2, X, Y), S) :-
    write_cmd_nums('C', [X1, Y1, X2, Y2, X, Y], S).
write_path_cmd(cr(DX1, DY1, DX2, DY2, DX, DY), S) :-
    write_cmd_nums(c, [DX1, DY1, DX2, DY2, DX, DY], S).
write_path_cmd(a(RX, RY, Rot, Large, Sweep, X, Y), S) :-
    write_cmd_nums('A', [RX, RY, Rot, Large, Sweep, X, Y], S).
write_path_cmd(ar(RX, RY, Rot, Large, Sweep, DX, DY), S) :-
    write_cmd_nums(a, [RX, RY, Rot, Large, Sweep, DX, DY], S).
write_path_cmd(z, S) :-
    put_code(S, 0'Z).

write_cmd_nums(Op, [N|Rest], S) :-
    write(S, Op),
    write(S, N),
    write_space_nums(Rest, S).

write_space_nums([], _).
write_space_nums([N|Rest], S) :-
    put_code(S, 32),
    write(S, N),
    write_space_nums(Rest, S).

write_attrs([], _).
write_attrs([Attr|Rest], S) :-
    write_attr(Attr, S),
    write_attrs(Rest, S).

write_attr(Attr, S) :-
    functor(Attr, Name, 1),
    arg(1, Attr, Value),
    (   Name == transform, is_list_shape(Value)
    ->  write(S, ' transform="'),
        write_transforms(Value, S),
        put_code(S, 0'")
    ;   write_val_attr(Name, Value, S)
    ).

write_transforms([], _).
write_transforms([T|Rest], S) :-
    write_transform(T, S),
    (   Rest == []
    ->  true
    ;   put_code(S, 32),
        write_transforms(Rest, S)
    ).

write_transform(translate(TX), S) :-
    write_fn_nums(translate, [TX], S).
write_transform(translate(TX, TY), S) :-
    write_fn_nums(translate, [TX, TY], S).
write_transform(rotate(Deg), S) :-
    write_fn_nums(rotate, [Deg], S).
write_transform(rotate(Deg, CX, CY), S) :-
    write_fn_nums(rotate, [Deg, CX, CY], S).
write_transform(scale(K), S) :-
    write_fn_nums(scale, [K], S).
write_transform(scale(SX, SY), S) :-
    write_fn_nums(scale, [SX, SY], S).
write_transform(skew_x(Deg), S) :-
    write_fn_nums(skewX, [Deg], S).
write_transform(skew_y(Deg), S) :-
    write_fn_nums(skewY, [Deg], S).
write_transform(matrix(A, B, C, D, E, F), S) :-
    write_fn_nums(matrix, [A, B, C, D, E, F], S).

write_fn_nums(Name, [N|Rest], S) :-
    write(S, Name),
    put_code(S, 0'(),
    write(S, N),
    write_space_nums(Rest, S),
    put_code(S, 0')).

write_num_attr(Name, Num, S) :-
    put_code(S, 32),
    write(S, Name),
    write(S, '="'),
    write(S, Num),
    put_code(S, 0'").

write_val_attr(Name, Value, S) :-
    put_code(S, 32),
    write(S, Name),
    write(S, '="'),
    write_text_content(Value, S),
    put_code(S, 0'").

write_text_content(Content, S) :-
    (   number(Content)
    ->  write(S, Content)
    ;   write_escaped_atom(Content, S)
    ).

write_escaped_atom(Atom, S) :-
    atom_codes(Atom, Codes),
    write_escaped_codes(Codes, S).

write_escaped_codes([], _).
write_escaped_codes([C|Rest], S) :-
    write_escaped_code(C, S),
    write_escaped_codes(Rest, S).

write_escaped_code(0'&, S) :- !, write(S, '&amp;').
write_escaped_code(0'<, S) :- !, write(S, '&lt;').
write_escaped_code(0'>, S) :- !, write(S, '&gt;').
write_escaped_code(0'", S) :- !, write(S, '&quot;').
write_escaped_code(39, S) :- !, write(S, '&#39;').
write_escaped_code(C, S) :- put_code(S, C).
