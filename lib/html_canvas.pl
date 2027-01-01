% library(html_canvas)（自己完結型 HTML ビューア出力・Canvas/Animation/SVG）。
% テストは tests/pl/lib_html_canvas.pl と tests/pl/japanese.pl。
% 書き出し前にシーン全体を検証し、不正な項による途中書き込みや既存ファイルの破壊を防ぐ。
% 埋め込み JSON はストリームへ直接書き出し、<, >, &, U+2028, U+2029 をエスケープして script 境界を守る。
:- module(html_canvas, [
    html_canvas_atom/2, html_canvas_codes/2,
    html_canvas_write/2, html_canvas_file/2
]).
:- set_prolog_flag(double_quotes, codes).
:- use_module(library(svg), []).

html_canvas_atom(Scene, Atom) :-
    prepare_scene(Scene, html_canvas_atom/2, Plan),
    must_be_atom_or_var(Atom, html_canvas_atom/2),
    catch(with_output_to(atom(Out), write_plan_current(Plan)),
          error(Formal, _), throw(error(Formal, context(html_canvas_atom/2, _)))),
    Atom = Out.

% 部分リスト指定時に with_output_to/2 が instantiation_error を出さないよう、一旦変数に受ける。
html_canvas_codes(Scene, Codes) :-
    prepare_scene(Scene, html_canvas_codes/2, Plan),
    must_be_code_list_or_partial(Codes, html_canvas_codes/2),
    catch(with_output_to(codes(Out), write_plan_current(Plan)),
          error(Formal, _), throw(error(Formal, context(html_canvas_codes/2, _)))),
    Codes = Out.

html_canvas_write(Stream, Scene) :-
    check_text_stream(Stream, output, html_canvas_write/2),
    prepare_scene(Scene, html_canvas_write/2, Plan),
    catch(write_plan(Plan, Stream),
          error(Formal, _), throw(error(Formal, context(html_canvas_write/2, _)))).

html_canvas_file(Path, Scene) :-
    must_be_atom(Path, html_canvas_file/2),
    prepare_scene(Scene, html_canvas_file/2, Plan),
    catch(setup_call_cleanup(open(Path, write, S, [encoding('UTF-8')]),
                             write_plan(Plan, S), close(S)),
          error(Formal, _), throw(error(Formal, context(html_canvas_file/2, _)))).

write_plan_current(Plan) :- current_output(S), write_plan(Plan, S).

% --- 引数・ストリーム検証 ---

must_be_atom(X, PI) :-
    ( var(X) -> throw(error(instantiation_error, context(PI, _)))
    ; atom(X) -> true
    ; throw(error(type_error(atom, X), context(PI, _))) ).

must_be_atom_or_var(X, PI) :-
    ( var(X) -> true
    ; atom(X) -> true
    ; throw(error(type_error(atom, X), context(PI, _))) ).

must_be_code_list_or_partial(List, PI) :-
    must_be_list_or_partial(List, PI),
    check_code_elems(List, PI).

must_be_list_or_partial(List, PI) :-
    ( catch(length_once(List), error(Formal, _), throw(error(Formal, context(PI, _)))), fail ; true ).

length_once(List) :- length(List, _), !.

check_code_elems(L, PI) :-
    ( var(L) -> true
    ; L == [] -> true
    ; L = [C|Rest], check_code_elem(C, PI), check_code_elems(Rest, PI) ).

check_code_elem(C, PI) :-
    ( var(C) -> true
    ; \+ integer(C) -> throw(error(type_error(integer, C), context(PI, _)))
    ; ( C < 0 ; C > 0x10FFFF ; ( C >= 0xD800, C =< 0xDFFF ) )
    -> throw(error(representation_error(character_code), context(PI, _)))
    ; true ).

check_text_stream(Stream, Dir, PI) :-
    ( var(Stream) -> throw(error(instantiation_error, context(PI, _))) ; true ),
    (   catch(stream_property(Stream, Dir), error(Formal, _), throw(error(Formal, context(PI, _))))
    ->  true
    ;   throw(error(permission_error(Dir, stream, Stream), context(PI, _)))
    ),
    ( stream_property(Stream, type(text)) -> true
    ; throw(error(permission_error(Dir, binary_stream, Stream), context(PI, _))) ).

% --- シーン検証と実行計画 ---

prepare_scene(Scene, PI, Plan) :-
    ( acyclic_term(Scene) -> true ; throw(error(resource_error(cyclic_term), context(PI, _))) ),
    ( ground(Scene) -> true ; throw(error(instantiation_error, context(PI, _))) ),
    ( build_plan(Scene, PI, Plan) -> true ; throw(error(type_error(html_canvas_scene, Scene), context(PI, _))) ).

build_plan(canvas(W, H, Cmds), _, plan(canvas, W, H, Opts, Cmds)) :-
    pos_num(W), pos_num(H), default_opts(Opts), valid_cmds(Cmds).
build_plan(canvas(W, H, OptList, Cmds), _, plan(canvas, W, H, Opts, Cmds)) :-
    pos_num(W), pos_num(H), parse_opts(OptList, Opts), valid_cmds(Cmds).
build_plan(animation(W, H, Frames), _, plan(animation, W, H, Opts, Frames)) :-
    pos_num(W), pos_num(H), default_opts(Opts), valid_frames(Frames).
build_plan(animation(W, H, OptList, Frames), _, plan(animation, W, H, Opts, Frames)) :-
    pos_num(W), pos_num(H), parse_opts(OptList, Opts), valid_frames(Frames).
build_plan(svg_view(SvgDoc), PI, plan(svg, W, H, Opts, SvgDoc)) :-
    default_opts(Opts), prepare_svg_view(SvgDoc, svg_view(SvgDoc), PI, W, H).
build_plan(svg_view(OptList, SvgDoc), PI, plan(svg, W, H, Opts, SvgDoc)) :-
    parse_opts(OptList, Opts), prepare_svg_view(SvgDoc, svg_view(OptList, SvgDoc), PI, W, H).

% svg_atom/2 を使わず検証だけ行い、AtomTable への永続 intern と選択点蓄積を防ぐ。
prepare_svg_view(SvgDoc, Scene, PI, W, H) :-
    ( SvgDoc = svg(W, H, _) -> true ; SvgDoc = svg(W, H, _, _) ),
    pos_num(W), pos_num(H),
    catch(svg:validate_doc(SvgDoc, PI), error(Formal, _), rethrow_svg_error(Formal, Scene, PI)).

rethrow_svg_error(type_error(svg_document, _), Scene, PI) :- !,
    throw(error(type_error(html_canvas_scene, Scene), context(PI, _))).
rethrow_svg_error(Formal, _, PI) :- throw(error(Formal, context(PI, _))).

% --- オプション ---

default_opts(opts('Mosa Canvas', '#ffffff', 12, true, false, true, light)).

parse_opts(List, Opts) :- default_opts(Init), apply_opts(List, Init, Opts).

apply_opts([], Opts, Opts).
apply_opts([Opt|Rest], Opts0, Opts) :- apply_opt(Opt, Opts0, Opts1), apply_opts(Rest, Opts1, Opts).

apply_opt(title(T), opts(_, Bg, Fps, Loop, Grid, Ctrl, Th), opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- valid_text_atom(T).
apply_opt(background(Bg), opts(T, _, Fps, Loop, Grid, Ctrl, Th), opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- valid_text_atom(Bg).
apply_opt(fps(Fps), opts(T, Bg, _, Loop, Grid, Ctrl, Th), opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- pos_num(Fps).
apply_opt(loop(Loop), opts(T, Bg, Fps, _, Grid, Ctrl, Th), opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- bool_atom(Loop).
apply_opt(grid(Grid), opts(T, Bg, Fps, Loop, _, Ctrl, Th), opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- bool_atom(Grid).
apply_opt(controls(Ctrl), opts(T, Bg, Fps, Loop, Grid, _, Th), opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- bool_atom(Ctrl).
apply_opt(theme(Th), opts(T, Bg, Fps, Loop, Grid, Ctrl, _), opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- valid_theme(Th).

bool_atom(true). bool_atom(false).
valid_theme(light). valid_theme(dark).

% --- フレーム・コマンド検証 ---

valid_frames([]).
valid_frames([F|Rest]) :- valid_frame(F), valid_frames(Rest).

valid_frame(frame(Cmds)) :- valid_cmds(Cmds).
valid_frame(frame(Label, Cmds)) :- valid_text_content(Label), valid_cmds(Cmds).
valid_frame(frame(Label, Dur, Cmds)) :- valid_text_content(Label), pos_num(Dur), valid_cmds(Cmds).

valid_cmds([]).
valid_cmds([Cmd|Rest]) :- valid_cmd(Cmd), valid_cmds(Rest).

valid_cmd(clear).
valid_cmd(clear(Color)) :- valid_text_atom(Color).
valid_cmd(rect(X, Y, W, H, St)) :- finite_num(X), finite_num(Y), non_neg_num(W), non_neg_num(H), valid_style(St).
valid_cmd(circle(CX, CY, R, St)) :- finite_num(CX), finite_num(CY), non_neg_num(R), valid_style(St).
valid_cmd(ellipse(CX, CY, RX, RY, St)) :- finite_num(CX), finite_num(CY), non_neg_num(RX), non_neg_num(RY), valid_style(St).
valid_cmd(line(X1, Y1, X2, Y2, St)) :- finite_num(X1), finite_num(Y1), finite_num(X2), finite_num(Y2), valid_style(St).
valid_cmd(polyline(Pts, St)) :- valid_points(Pts), valid_style(St).
valid_cmd(polygon(Pts, St)) :- valid_points(Pts), valid_style(St).
valid_cmd(arc(CX, CY, R, S, E, St)) :- finite_num(CX), finite_num(CY), non_neg_num(R), finite_num(S), finite_num(E), valid_style(St).
valid_cmd(bezier(X1, Y1, CX1, CY1, CX2, CY2, X2, Y2, St)) :-
    finite_num(X1), finite_num(Y1), finite_num(CX1), finite_num(CY1),
    finite_num(CX2), finite_num(CY2), finite_num(X2), finite_num(Y2), valid_style(St).
valid_cmd(quad(X1, Y1, CX, CY, X2, Y2, St)) :-
    finite_num(X1), finite_num(Y1), finite_num(CX), finite_num(CY), finite_num(X2), finite_num(Y2), valid_style(St).
valid_cmd(path(Spec, St)) :- valid_path_spec(Spec), valid_style(St).
valid_cmd(text(X, Y, Content, St)) :- finite_num(X), finite_num(Y), valid_text_content(Content), valid_style(St).
valid_cmd(group(Ts, Children)) :- valid_transforms(Ts), valid_cmds(Children).

valid_points([]).
valid_points([X-Y|Rest]) :- finite_num(X), finite_num(Y), valid_points(Rest).

is_list_shape([]).
is_list_shape([_|_]).

% ISO Prolog では atom([]) が真のため、リスト形状の判定を先に行う。
valid_path_spec(Spec) :- ( is_list_shape(Spec) -> valid_path_cmds(Spec) ; valid_text_atom(Spec) ).

valid_path_cmds([]).
valid_path_cmds([Cmd|Rest]) :- valid_path_cmd(Cmd), valid_path_cmds(Rest).

valid_path_cmd(m(X, Y)) :- finite_num(X), finite_num(Y).
valid_path_cmd(mr(DX, DY)) :- finite_num(DX), finite_num(DY).
valid_path_cmd(l(X, Y)) :- finite_num(X), finite_num(Y).
valid_path_cmd(lr(DX, DY)) :- finite_num(DX), finite_num(DY).
valid_path_cmd(h(X)) :- finite_num(X).
valid_path_cmd(hr(DX)) :- finite_num(DX).
valid_path_cmd(v(Y)) :- finite_num(Y).
valid_path_cmd(vr(DY)) :- finite_num(DY).
valid_path_cmd(q(CX, CY, X, Y)) :- finite_num(CX), finite_num(CY), finite_num(X), finite_num(Y).
valid_path_cmd(qr(CDX, CDY, DX, DY)) :- finite_num(CDX), finite_num(CDY), finite_num(DX), finite_num(DY).
valid_path_cmd(c(X1, Y1, X2, Y2, X, Y)) :- finite_num(X1), finite_num(Y1), finite_num(X2), finite_num(Y2), finite_num(X), finite_num(Y).
valid_path_cmd(cr(DX1, DY1, DX2, DY2, DX, DY)) :- finite_num(DX1), finite_num(DY1), finite_num(DX2), finite_num(DY2), finite_num(DX), finite_num(DY).
valid_path_cmd(a(RX, RY, Rot, L, Sw, X, Y)) :- non_neg_num(RX), non_neg_num(RY), finite_num(Rot), flag01(L), flag01(Sw), finite_num(X), finite_num(Y).
valid_path_cmd(ar(RX, RY, Rot, L, Sw, DX, DY)) :- non_neg_num(RX), non_neg_num(RY), finite_num(Rot), flag01(L), flag01(Sw), finite_num(DX), finite_num(DY).
valid_path_cmd(z).

flag01(V) :- ( V == 0 -> true ; V == 1 ).

valid_transforms([]).
valid_transforms([T|Rest]) :- valid_transform(T), valid_transforms(Rest).

valid_transform(translate(TX)) :- finite_num(TX).
valid_transform(translate(TX, TY)) :- finite_num(TX), finite_num(TY).
valid_transform(rotate(Deg)) :- finite_num(Deg).
valid_transform(rotate(Deg, CX, CY)) :- finite_num(Deg), finite_num(CX), finite_num(CY).
valid_transform(scale(S)) :- finite_num(S).
valid_transform(scale(SX, SY)) :- finite_num(SX), finite_num(SY).
valid_transform(skew_x(Deg)) :- finite_num(Deg).
valid_transform(skew_y(Deg)) :- finite_num(Deg).
valid_transform(matrix(A, B, C, D, E, F)) :- finite_num(A), finite_num(B), finite_num(C), finite_num(D), finite_num(E), finite_num(F).
valid_transform(opacity(O)) :- unit_num(O).

valid_style([]).
valid_style([Item|Rest]) :- valid_style_item(Item), valid_style(Rest).

valid_style_item(fill(C)) :- valid_text_atom(C).
valid_style_item(stroke(C)) :- valid_text_atom(C).
valid_style_item(line_width(W)) :- non_neg_num(W).
valid_style_item('stroke-width'(W)) :- non_neg_num(W).
valid_style_item(line_cap(Cap)) :- line_cap_atom(Cap).
valid_style_item(line_join(Join)) :- line_join_atom(Join).
valid_style_item(dash(List)) :- valid_non_neg_list(List).
valid_style_item(opacity(O)) :- unit_num(O).
valid_style_item(font(F)) :- valid_text_atom(F).
valid_style_item(align(A)) :- align_atom(A).
valid_style_item(baseline(B)) :- baseline_atom(B).

line_cap_atom(butt). line_cap_atom(round). line_cap_atom(square).
line_join_atom(miter). line_join_atom(round). line_join_atom(bevel).
align_atom(left). align_atom(right). align_atom(center). align_atom(start). align_atom(end).
baseline_atom(top). baseline_atom(hanging). baseline_atom(middle).
baseline_atom(alphabetic). baseline_atom(ideographic). baseline_atom(bottom).

valid_non_neg_list([]).
valid_non_neg_list([N|Rest]) :- non_neg_num(N), valid_non_neg_list(Rest).

% JS の JSON.parse で Infinity へ溢れないよう、巨大整数も IEEE-754 倍精度範囲に制限する。
finite_num(N) :-
    number(N),
    (   integer(N)
    ->  (   N >= -1000000000000000000, N =< 1000000000000000000
        ->  true
        ;   catch((_ is float(N)), error(evaluation_error(float_overflow), _), fail)
        )
    ;   abs(N) < inf
    ).

pos_num(N) :- finite_num(N), N > 0.
non_neg_num(N) :- finite_num(N), N >= 0.
unit_num(N) :- finite_num(N), N >= 0, N =< 1.

valid_text_content(V) :- ( finite_num(V) -> true ; valid_text_atom(V) ).

valid_text_atom(A) :- atom(A), atom_codes(A, Cs), valid_text_codes(Cs).

valid_text_codes([]).
valid_text_codes([C|Rest]) :-
    ( C =:= 9 -> true ; C =:= 10 -> true ; C =:= 13 -> true
    ; C >= 32, C =\= 0xFFFE, C =\= 0xFFFF ),
    valid_text_codes(Rest).

% --- JSON 直接ストリーム書き出し（script 境界保護込み） ---

write_json_str(Atom, S) :- put_code(S, 0'"), write_json_str_body(Atom, S), put_code(S, 0'").
write_json_str_body(Atom, S) :- atom_codes(Atom, Cs), write_json_str_codes(Cs, S).

write_json_str_codes([], _).
write_json_str_codes([C|Rest], S) :- write_json_str_code(C, S), write_json_str_codes(Rest, S).

% script 要素の早期終了や JS 行区切りを防ぐ 5 文字も 1 パスで Unicode エスケープする。
write_json_str_code(0'", S) :- !, write(S, '\\"').
write_json_str_code(0'\\, S) :- !, write(S, '\\\\').
write_json_str_code(8, S) :- !, write(S, '\\b').
write_json_str_code(12, S) :- !, write(S, '\\f').
write_json_str_code(10, S) :- !, write(S, '\\n').
write_json_str_code(13, S) :- !, write(S, '\\r').
write_json_str_code(9, S) :- !, write(S, '\\t').
write_json_str_code(0'<, S) :- !, write(S, '\\u003c').
write_json_str_code(0'>, S) :- !, write(S, '\\u003e').
write_json_str_code(0'&, S) :- !, write(S, '\\u0026').
write_json_str_code(0x2028, S) :- !, write(S, '\\u2028').
write_json_str_code(0x2029, S) :- !, write(S, '\\u2029').
write_json_str_code(C, S) :-
    (   C < 32
    ->  H is C // 16, L is C mod 16, hex_code(H, HC), hex_code(L, LC),
        put_code(S, 0'\\), put_code(S, 0'u), put_code(S, 0'0), put_code(S, 0'0),
        put_code(S, HC), put_code(S, LC)
    ;   put_code(S, C)
    ).

hex_code(N, C) :- ( N < 10 -> C is 0'0 + N ; C is 0'a + N - 10 ).

write_json_val(V, S) :- ( number(V) -> write(S, V) ; write_json_str(V, S) ).

write_opts_json(opts(Title, Bg, Fps, Loop, Grid, Ctrl, Theme), S) :-
    write(S, '{"title":'), write_json_str(Title, S),
    write(S, ',"background":'), write_json_str(Bg, S),
    write(S, ',"fps":'), write(S, Fps),
    write(S, ',"loop":'), write(S, Loop),
    write(S, ',"grid":'), write(S, Grid),
    write(S, ',"controls":'), write(S, Ctrl),
    write(S, ',"theme":'), write_json_str(Theme, S), put_code(S, 0'}).

write_style_json(Style, S) :- put_code(S, 0'{), write_style_items_json(Style, S), put_code(S, 0'}).

write_style_items_json([], _).
write_style_items_json([Item|Rest], S) :-
    write_style_item_json(Item, S),
    ( Rest == [] -> true ; put_code(S, 0',), write_style_items_json(Rest, S) ).

write_style_item_json(fill(C), S) :- write(S, '"fill":'), write_json_str(C, S).
write_style_item_json(stroke(C), S) :- write(S, '"stroke":'), write_json_str(C, S).
write_style_item_json(line_width(W), S) :- write(S, '"lineWidth":'), write(S, W).
write_style_item_json('stroke-width'(W), S) :- write(S, '"lineWidth":'), write(S, W).
write_style_item_json(line_cap(C), S) :- write(S, '"lineCap":'), write_json_str(C, S).
write_style_item_json(line_join(J), S) :- write(S, '"lineJoin":'), write_json_str(J, S).
write_style_item_json(dash(L), S) :- write(S, '"dash":['), write_num_list_json(L, S), put_code(S, 0']).
write_style_item_json(opacity(O), S) :- write(S, '"opacity":'), write(S, O).
write_style_item_json(font(F), S) :- write(S, '"font":'), write_json_str(F, S).
write_style_item_json(align(A), S) :- write(S, '"align":'), write_json_str(A, S).
write_style_item_json(baseline(B), S) :- write(S, '"baseline":'), write_json_str(B, S).

write_num_list_json([], _).
write_num_list_json([N|Rest], S) :-
    write(S, N), ( Rest == [] -> true ; put_code(S, 0',), write_num_list_json(Rest, S) ).

write_points_json([], _).
write_points_json([X-Y|Rest], S) :-
    put_code(S, 0'[), write(S, X), put_code(S, 0',), write(S, Y), put_code(S, 0']),
    ( Rest == [] -> true ; put_code(S, 0',), write_points_json(Rest, S) ).

write_transforms_json([], _).
write_transforms_json([T|Rest], S) :-
    write_transform_json(T, S),
    ( Rest == [] -> true ; put_code(S, 0',), write_transforms_json(Rest, S) ).

write_transform_json(translate(X), S) :- write(S, '{"op":"translate","x":'), write(S, X), write(S, ',"y":0}').
write_transform_json(translate(X, Y), S) :- write(S, '{"op":"translate","x":'), write(S, X), write(S, ',"y":'), write(S, Y), put_code(S, 0'}).
write_transform_json(rotate(Deg), S) :- write(S, '{"op":"rotate","deg":'), write(S, Deg), put_code(S, 0'}).
write_transform_json(rotate(Deg, CX, CY), S) :-
    write(S, '{"op":"rotate","deg":'), write(S, Deg), write(S, ',"cx":'), write(S, CX), write(S, ',"cy":'), write(S, CY), put_code(S, 0'}).
write_transform_json(scale(K), S) :- write(S, '{"op":"scale","x":'), write(S, K), write(S, ',"y":'), write(S, K), put_code(S, 0'}).
write_transform_json(scale(SX, SY), S) :- write(S, '{"op":"scale","x":'), write(S, SX), write(S, ',"y":'), write(S, SY), put_code(S, 0'}).
write_transform_json(skew_x(Deg), S) :- write(S, '{"op":"skewX","deg":'), write(S, Deg), put_code(S, 0'}).
write_transform_json(skew_y(Deg), S) :- write(S, '{"op":"skewY","deg":'), write(S, Deg), put_code(S, 0'}).
write_transform_json(matrix(A, B, C, D, E, F), S) :-
    write(S, '{"op":"matrix","a":'), write(S, A), write(S, ',"b":'), write(S, B), write(S, ',"c":'), write(S, C),
    write(S, ',"d":'), write(S, D), write(S, ',"e":'), write(S, E), write(S, ',"f":'), write(S, F), put_code(S, 0'}).
write_transform_json(opacity(O), S) :- write(S, '{"op":"opacity","value":'), write(S, O), put_code(S, 0'}).

write_cmds_json([], _).
write_cmds_json([Cmd|Rest], S) :-
    write_cmd_json(Cmd, S),
    ( Rest == [] -> true ; put_code(S, 0',), write_cmds_json(Rest, S) ).

write_cmd_json(Cmd, S) :-
    ( write_cmd_shape_json(Cmd, S) -> true ; write_cmd_other_json(Cmd, S) ).

write_cmd_shape_json(clear, S) :- write(S, '{"op":"clear"}').
write_cmd_shape_json(clear(C), S) :- write(S, '{"op":"clear","color":'), write_json_str(C, S), put_code(S, 0'}).
write_cmd_shape_json(rect(X, Y, W, H, St), S) :-
    write(S, '{"op":"rect","x":'), write(S, X), write(S, ',"y":'), write(S, Y),
    write(S, ',"w":'), write(S, W), write(S, ',"h":'), write(S, H),
    write(S, ',"style":'), write_style_json(St, S), put_code(S, 0'}).
write_cmd_shape_json(circle(CX, CY, R, St), S) :-
    write(S, '{"op":"circle","cx":'), write(S, CX), write(S, ',"cy":'), write(S, CY),
    write(S, ',"r":'), write(S, R), write(S, ',"style":'), write_style_json(St, S), put_code(S, 0'}).
write_cmd_shape_json(ellipse(CX, CY, RX, RY, St), S) :-
    write(S, '{"op":"ellipse","cx":'), write(S, CX), write(S, ',"cy":'), write(S, CY),
    write(S, ',"rx":'), write(S, RX), write(S, ',"ry":'), write(S, RY),
    write(S, ',"style":'), write_style_json(St, S), put_code(S, 0'}).
write_cmd_shape_json(line(X1, Y1, X2, Y2, St), S) :-
    write(S, '{"op":"line","x1":'), write(S, X1), write(S, ',"y1":'), write(S, Y1),
    write(S, ',"x2":'), write(S, X2), write(S, ',"y2":'), write(S, Y2),
    write(S, ',"style":'), write_style_json(St, S), put_code(S, 0'}).
write_cmd_shape_json(polyline(Pts, St), S) :-
    write(S, '{"op":"polyline","points":['), write_points_json(Pts, S),
    write(S, '],"style":'), write_style_json(St, S), put_code(S, 0'}).
write_cmd_shape_json(polygon(Pts, St), S) :-
    write(S, '{"op":"polygon","points":['), write_points_json(Pts, S),
    write(S, '],"style":'), write_style_json(St, S), put_code(S, 0'}).

write_cmd_other_json(arc(CX, CY, R, StA, EndA, St), S) :-
    write(S, '{"op":"arc","cx":'), write(S, CX), write(S, ',"cy":'), write(S, CY),
    write(S, ',"r":'), write(S, R), write(S, ',"start":'), write(S, StA),
    write(S, ',"end":'), write(S, EndA), write(S, ',"style":'), write_style_json(St, S), put_code(S, 0'}).
write_cmd_other_json(bezier(X1, Y1, CX1, CY1, CX2, CY2, X2, Y2, St), S) :-
    write(S, '{"op":"bezier","x1":'), write(S, X1), write(S, ',"y1":'), write(S, Y1),
    write(S, ',"cx1":'), write(S, CX1), write(S, ',"cy1":'), write(S, CY1),
    write(S, ',"cx2":'), write(S, CX2), write(S, ',"cy2":'), write(S, CY2),
    write(S, ',"x2":'), write(S, X2), write(S, ',"y2":'), write(S, Y2),
    write(S, ',"style":'), write_style_json(St, S), put_code(S, 0'}).
write_cmd_other_json(quad(X1, Y1, CX, CY, X2, Y2, St), S) :-
    write(S, '{"op":"quad","x1":'), write(S, X1), write(S, ',"y1":'), write(S, Y1),
    write(S, ',"cx":'), write(S, CX), write(S, ',"cy":'), write(S, CY),
    write(S, ',"x2":'), write(S, X2), write(S, ',"y2":'), write(S, Y2),
    write(S, ',"style":'), write_style_json(St, S), put_code(S, 0'}).
write_cmd_other_json(path(Spec, St), S) :-
    write(S, '{"op":"path","d":"'), write_path_spec_json(Spec, S),
    write(S, '","style":'), write_style_json(St, S), put_code(S, 0'}).
write_cmd_other_json(text(X, Y, Content, St), S) :-
    write(S, '{"op":"text","x":'), write(S, X), write(S, ',"y":'), write(S, Y),
    write(S, ',"text":'), write_json_val(Content, S),
    write(S, ',"style":'), write_style_json(St, S), put_code(S, 0'}).
write_cmd_other_json(group(Ts, Children), S) :-
    write(S, '{"op":"group","transforms":['), write_transforms_json(Ts, S),
    write(S, '],"children":['), write_cmds_json(Children, S), write(S, ']}').

write_path_spec_json(Spec, S) :-
    ( is_list_shape(Spec) -> svg:write_path_cmds(Spec, S) ; write_json_str_body(Spec, S) ).

write_frames_json([], _).
write_frames_json([F|Rest], S) :-
    write_frame_json(F, S),
    ( Rest == [] -> true ; put_code(S, 0',), write_frames_json(Rest, S) ).

write_frame_json(frame(Cmds), S) :-
    write(S, '{"commands":['), write_cmds_json(Cmds, S), write(S, ']}').
write_frame_json(frame(Label, Cmds), S) :-
    write(S, '{"label":'), write_json_val(Label, S),
    write(S, ',"commands":['), write_cmds_json(Cmds, S), write(S, ']}').
write_frame_json(frame(Label, Dur, Cmds), S) :-
    write(S, '{"label":'), write_json_val(Label, S),
    write(S, ',"duration":'), write(S, Dur),
    write(S, ',"commands":['), write_cmds_json(Cmds, S), write(S, ']}').

% svg_view は文書全体をアトムやコード列にまとめず、1 要素・1 属性単位で JSON 文字列へ書き出す。
write_svg_doc_json(svg(W, H, Elements), S) :- write_svg_doc_body_json(W, H, [], Elements, S).
write_svg_doc_json(svg(W, H, Attrs, Elements), S) :- write_svg_doc_body_json(W, H, Attrs, Elements, S).

write_svg_doc_body_json(W, H, Attrs, Elements, S) :-
    put_code(S, 0'"),
    write_svg_open_json(W, H, Attrs, S),
    write_svg_elems_json(Elements, S),
    write(S, '\\u003c/svg\\u003e"').

write_svg_open_json(W, H, Attrs, S) :-
    with_output_to(codes(Cs), (current_output(O), svg:write_svg_open(W, H, Attrs, O))),
    write_json_str_codes(Cs, S).

write_svg_elems_json([], _).
write_svg_elems_json([Elem|Rest], S) :- write_svg_elem_json(Elem, S), write_svg_elems_json(Rest, S).

write_svg_elem_json(group(Attrs, Children), S) :- !,
    write(S, '\\u003cg'), write_svg_attrs_json(Attrs, S), write(S, '\\u003e'),
    write_svg_elems_json(Children, S), write(S, '\\u003c/g\\u003e').
write_svg_elem_json(defs(Children), S) :- !,
    write(S, '\\u003cdefs\\u003e'), write_svg_elems_json(Children, S), write(S, '\\u003c/defs\\u003e').
write_svg_elem_json(element(Tag, Attrs, Children), S) :- !,
    write(S, '\\u003c'), write(S, Tag), write_svg_attrs_json(Attrs, S),
    (   Children == []
    ->  write(S, '/\\u003e')
    ;   write(S, '\\u003e'), write_svg_generic_children_json(Children, S),
        write(S, '\\u003c/'), write(S, Tag), write(S, '\\u003e')
    ).
write_svg_elem_json(polyline(Pts, Attrs), S) :- !,
    write(S, '\\u003cpolyline points=\\"'), svg:write_points(Pts, S),
    write(S, '\\"'), write_svg_attrs_json(Attrs, S), write(S, '/\\u003e').
write_svg_elem_json(polygon(Pts, Attrs), S) :- !,
    write(S, '\\u003cpolygon points=\\"'), svg:write_points(Pts, S),
    write(S, '\\"'), write_svg_attrs_json(Attrs, S), write(S, '/\\u003e').
write_svg_elem_json(path(Spec, Attrs), S) :-
    is_list_shape(Spec), !,
    write(S, '\\u003cpath d=\\"'), svg:write_path_cmds(Spec, S),
    write(S, '\\"'), write_svg_attrs_json(Attrs, S), write(S, '/\\u003e').
write_svg_elem_json(Elem, S) :-
    with_output_to(codes(Cs), (current_output(O), svg:write_element(Elem, O))),
    write_json_str_codes(Cs, S).

write_svg_generic_children_json([], _).
write_svg_generic_children_json([Child|Rest], S) :-
    (   Child = text_node(Content)
    ->  with_output_to(codes(Cs), (current_output(O), svg:write_text_content(Content, O))),
        write_json_str_codes(Cs, S)
    ;   write_svg_elem_json(Child, S)
    ),
    write_svg_generic_children_json(Rest, S).

write_svg_attrs_json([], _).
write_svg_attrs_json([Attr|Rest], S) :-
    with_output_to(codes(Cs), (current_output(O), svg:write_attr(Attr, O))),
    write_json_str_codes(Cs, S),
    write_svg_attrs_json(Rest, S).

% --- HTML 書き出し ---

write_plan(plan(Mode, W, H, Opts, Payload), S) :-
    Opts = opts(Title, _, _, _, _, Controls, Theme),
    write(S, '<!DOCTYPE html><html lang="en" data-theme="'), write(S, Theme),
    write(S, '"><head><meta charset="UTF-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>'),
    write_html_escaped(Title, S),
    write(S, '</title><style>'), write_css(S), write(S, '</style></head><body><div class="app">'),
    write_header(Mode, Title, Controls, S),
    write(S, '<main class="stage" id="stage">'),
    (   Mode == svg
    ->  write(S, '<div id="viewport"><div id="svg-host"></div></div><canvas id="svg-grid"></canvas>')
    ;   write(S, '<canvas id="canvas"></canvas>')
    ),
    write(S, '</main>'),
    write_footer(Mode, Controls, S),
    write(S, '</div><script type="application/json" id="mosa-data">'),
    write_scene_json(Mode, W, H, Opts, Payload, S),
    write(S, '</script><script>'), write_js(S), write(S, '</script></body></html>').

write_header(_, _, false, _) :- !.
write_header(Mode, Title, _, S) :-
    write(S, '<header class="bar"><span class="title">'), write_html_escaped(Title, S),
    write(S, '</span><span class="spacer"></span>'),
    write(S, '<button id="btn-zoom-out" title="Zoom out">-</button>'),
    write(S, '<button id="btn-zoom-reset" title="Reset view (0)">100%</button>'),
    write(S, '<button id="btn-zoom-in" title="Zoom in">+</button>'),
    write(S, '<button id="btn-grid" title="Toggle grid (g)">Grid</button>'),
    write(S, '<button id="btn-theme" title="Toggle theme">Theme</button>'),
    ( Mode == svg -> write(S, '<button id="btn-save">Save SVG</button>')
    ; write(S, '<button id="btn-save">Save PNG</button>') ),
    write(S, '</header>').

write_footer(_, false, _) :- !.
write_footer(Mode, _, S) :-
    write(S, '<footer class="bar">'),
    (   Mode == animation
    ->  write(S, '<button id="btn-prev" title="Previous frame">&lt;</button>'),
        write(S, '<button id="btn-play" title="Play/Pause (Space)">Play</button>'),
        write(S, '<button id="btn-next" title="Next frame">&gt;</button>'),
        write(S, '<input id="seek" type="range" min="0" max="0" value="0">'),
        write(S, '<span id="frame-info">0 / 0</span>'),
        write(S, '<select id="speed" title="Playback speed"><option value="0.25">0.25x</option>'),
        write(S, '<option value="0.5">0.5x</option><option value="1" selected>1x</option>'),
        write(S, '<option value="2">2x</option><option value="4">4x</option></select>'),
        write(S, '<span id="frame-label" class="label"></span>')
    ;   true
    ),
    write(S, '<span class="spacer"></span><span id="coords">(0, 0)</span></footer>').

write_scene_json(canvas, W, H, Opts, Cmds, S) :-
    write(S, '{"mode":"canvas","width":'), write(S, W), write(S, ',"height":'), write(S, H),
    write(S, ',"options":'), write_opts_json(Opts, S),
    write(S, ',"commands":['), write_cmds_json(Cmds, S), write(S, ']}').
write_scene_json(svg, W, H, Opts, SvgDoc, S) :-
    write(S, '{"mode":"svg","width":'), write(S, W), write(S, ',"height":'), write(S, H),
    write(S, ',"options":'), write_opts_json(Opts, S),
    write(S, ',"svg":'), write_svg_doc_json(SvgDoc, S), put_code(S, 0'}).
write_scene_json(animation, W, H, Opts, Frames, S) :-
    write(S, '{"mode":"animation","width":'), write(S, W), write(S, ',"height":'), write(S, H),
    write(S, ',"options":'), write_opts_json(Opts, S),
    write(S, ',"frames":['), write_frames_json(Frames, S), write(S, ']}').

write_html_escaped(Atom, S) :- atom_codes(Atom, Codes), write_html_codes(Codes, S).
write_html_codes([], _).
write_html_codes([C|Rest], S) :- write_html_code(C, S), write_html_codes(Rest, S).

write_html_code(0'&, S) :- !, write(S, '&amp;').
write_html_code(0'<, S) :- !, write(S, '&lt;').
write_html_code(0'>, S) :- !, write(S, '&gt;').
write_html_code(0'", S) :- !, write(S, '&quot;').
write_html_code(39, S) :- !, write(S, '&#39;').
write_html_code(C, S) :- put_code(S, C).

write_css(S) :-
    write(S, ':root{--bg:#f3f4f6;--bar:#ffffff;--fg:#111827;--bd:#d1d5db;--bt:#f9fafb;--hv:#e5e7eb}'),
    write(S, '[data-theme="dark"]{--bg:#111827;--bar:#1f2937;--fg:#f3f4f6;--bd:#374151;--bt:#374151;--hv:#4b5563}'),
    write(S, '*{box-sizing:border-box}html,body{margin:0;height:100%;font-family:system-ui,sans-serif;background:var(--bg);color:var(--fg)}'),
    write(S, '.app{display:flex;flex-direction:column;height:100%}'),
    write(S, '.bar{display:flex;align-items:center;gap:6px;padding:6px 10px;background:var(--bar);border-bottom:1px solid var(--bd);font-size:13px;flex-wrap:wrap}'),
    write(S, 'footer.bar{border-bottom:0;border-top:1px solid var(--bd)}'),
    write(S, '.title{font-weight:600}.spacer{flex:1}.label{opacity:.8;max-width:40vw;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}'),
    write(S, 'button,select{padding:3px 8px;border:1px solid var(--bd);border-radius:4px;background:var(--bt);color:var(--fg);cursor:pointer}'),
    write(S, 'button:hover{background:var(--hv)}button[aria-pressed="true"]{outline:2px solid #2563eb}'),
    write(S, '#seek{width:180px}.stage{position:relative;flex:1;overflow:hidden;touch-action:none;cursor:grab}'),
    write(S, '.stage.drag{cursor:grabbing}#canvas{display:block;width:100%;height:100%}'),
    write(S, '#viewport{position:absolute;left:0;top:0;transform-origin:0 0}#svg-host>svg{display:block}'),
    write(S, '#svg-grid{position:absolute;inset:0;width:100%;height:100%;pointer-events:none}').

write_js(S) :-
    write_js_init(S), write_js_style(S), write_js_cmds(S),
    write_js_render(S), write_js_anim(S), write_js_events(S).

write_js_init(S) :- ( js_init_line(L), write(S, L), put_code(S, 10), fail ; true ).
write_js_style(S) :- ( js_style_line(L), write(S, L), put_code(S, 10), fail ; true ).
write_js_cmds(S) :- ( js_cmds_line(L), write(S, L), put_code(S, 10), fail ; true ).
write_js_render(S) :- ( js_render_line(L), write(S, L), put_code(S, 10), fail ; true ).
write_js_anim(S) :- ( js_anim_line(L), write(S, L), put_code(S, 10), fail ; true ).
write_js_events(S) :- ( js_events_line(L), write(S, L), put_code(S, 10), fail ; true ).

js_init_line('(() => {').
js_init_line('const data = JSON.parse(document.getElementById("mosa-data").textContent);').
js_init_line('const opts = data.options, stage = document.getElementById("stage");').
js_init_line('const W = data.width, H = data.height;').
js_init_line('let zoom = 1, baseZoom = 1, ox = 0, oy = 0, grid = !!opts.grid, drag = null;').
js_init_line('let frameIdx = 0, playing = false, speed = 1, timer = null;').
js_init_line('const el = (id) => document.getElementById(id);').
js_init_line('const canvas = el("canvas"), ctx = canvas ? canvas.getContext("2d") : null;').
js_init_line('const vp = el("viewport"), svgHost = el("svg-host"), svgGrid = el("svg-grid");').
js_init_line('if (svgHost) {').
js_init_line('  const doc = new DOMParser().parseFromString(data.svg, "image/svg+xml");').
js_init_line('  if (!doc.documentElement || doc.querySelector("parsererror")) svgHost.textContent = "Invalid SVG document";').
js_init_line('  else svgHost.appendChild(document.importNode(doc.documentElement, true));').
js_init_line('  svgHost.style.background = opts.background;').
js_init_line('}').
js_init_line('function fitView() {').
js_init_line('  const r = stage.getBoundingClientRect();').
js_init_line('  if (!(r.width > 0 && r.height > 0)) return;').
js_init_line('  const pad = 24, s = Math.min(Math.max(1, r.width - pad) / W, Math.max(1, r.height - pad) / H);').
js_init_line('  baseZoom = Number.isFinite(s) && s > 0 ? s : 1; zoom = baseZoom;').
js_init_line('  ox = (r.width - W * zoom) / 2; oy = (r.height - H * zoom) / 2;').
js_init_line('  render();').
js_init_line('}').

js_style_line('function applyStyle(c, st) {').
js_style_line('  if (!st) return;').
js_style_line('  if (st.fill !== undefined && st.fill !== "none") c.fillStyle = st.fill;').
js_style_line('  if (st.stroke !== undefined && st.stroke !== "none") c.strokeStyle = st.stroke;').
js_style_line('  if (st.lineWidth !== undefined) c.lineWidth = st.lineWidth;').
js_style_line('  if (st.lineCap) c.lineCap = st.lineCap;').
js_style_line('  if (st.lineJoin) c.lineJoin = st.lineJoin;').
js_style_line('  if (Array.isArray(st.dash)) c.setLineDash(st.dash);').
js_style_line('  if (st.opacity !== undefined) c.globalAlpha *= st.opacity;').
js_style_line('  if (st.font) c.font = st.font;').
js_style_line('  if (st.align) c.textAlign = st.align;').
js_style_line('  if (st.baseline) c.textBaseline = st.baseline;').
js_style_line('}').
js_style_line('function paint(c, st, p) {').
js_style_line('  const hasF = st && st.fill !== undefined && st.fill !== "none";').
js_style_line('  const noS = st && st.stroke === "none";').
js_style_line('  const hasS = st && st.stroke !== undefined && !noS;').
js_style_line('  const defS = !hasF && !noS && (!st || st.fill === undefined);').
js_style_line('  if (hasF) { if (p) c.fill(p); else c.fill(); }').
js_style_line('  if (hasS || defS) { if (p) c.stroke(p); else c.stroke(); }').
js_style_line('}').
js_style_line('function applyTf(c, list) {').
js_style_line('  for (const t of list) {').
js_style_line('    if (t.op === "translate") c.translate(t.x, t.y);').
js_style_line('    else if (t.op === "rotate") {').
js_style_line('      const rad = t.deg * Math.PI / 180;').
js_style_line('      if (t.cx !== undefined) { c.translate(t.cx, t.cy); c.rotate(rad); c.translate(-t.cx, -t.cy); } else c.rotate(rad);').
js_style_line('    } else if (t.op === "scale") c.scale(t.x, t.y);').
js_style_line('    else if (t.op === "skewX") c.transform(1, 0, Math.tan(t.deg * Math.PI / 180), 1, 0, 0);').
js_style_line('    else if (t.op === "skewY") c.transform(1, Math.tan(t.deg * Math.PI / 180), 0, 1, 0, 0);').
js_style_line('    else if (t.op === "matrix") c.transform(t.a, t.b, t.c, t.d, t.e, t.f);').
js_style_line('    else if (t.op === "opacity") c.globalAlpha *= t.value;').
js_style_line('  }').
js_style_line('}').

js_cmds_line('function drawCmds(c, cmds) {').
js_cmds_line('  for (const m of cmds) {').
js_cmds_line('    c.save(); const st = m.style; applyStyle(c, st);').
js_cmds_line('    if (m.op === "clear") {').
js_cmds_line('      c.clearRect(0, 0, W, H);').
js_cmds_line('      const col = m.color !== undefined ? m.color : opts.background;').
js_cmds_line('      if (col !== "transparent" && col !== "none") { c.fillStyle = col; c.fillRect(0, 0, W, H); }').
js_cmds_line('    } else if (m.op === "rect") { c.beginPath(); c.rect(m.x, m.y, m.w, m.h); paint(c, st); }').
js_cmds_line('    else if (m.op === "circle") { c.beginPath(); c.arc(m.cx, m.cy, m.r, 0, Math.PI * 2); paint(c, st); }').
js_cmds_line('    else if (m.op === "ellipse") { c.beginPath(); c.ellipse(m.cx, m.cy, m.rx, m.ry, 0, 0, Math.PI * 2); paint(c, st); }').
js_cmds_line('    else if (m.op === "line") { c.beginPath(); c.moveTo(m.x1, m.y1); c.lineTo(m.x2, m.y2); if (!st || st.stroke !== "none") c.stroke(); }').
js_cmds_line('    else if (m.op === "polyline" || m.op === "polygon") {').
js_cmds_line('      if (m.points.length) {').
js_cmds_line('        c.beginPath(); c.moveTo(m.points[0][0], m.points[0][1]);').
js_cmds_line('        for (let i = 1; i < m.points.length; i++) c.lineTo(m.points[i][0], m.points[i][1]);').
js_cmds_line('        if (m.op === "polygon") c.closePath(); paint(c, st);').
js_cmds_line('      }').
js_cmds_line('    } else if (m.op === "arc") { c.beginPath(); c.arc(m.cx, m.cy, m.r, m.start * Math.PI / 180, m.end * Math.PI / 180); paint(c, st); }').
js_cmds_line('    else if (m.op === "bezier") { c.beginPath(); c.moveTo(m.x1, m.y1); c.bezierCurveTo(m.cx1, m.cy1, m.cx2, m.cy2, m.x2, m.y2); paint(c, st); }').
js_cmds_line('    else if (m.op === "quad") { c.beginPath(); c.moveTo(m.x1, m.y1); c.quadraticCurveTo(m.cx, m.cy, m.x2, m.y2); paint(c, st); }').
js_cmds_line('    else if (m.op === "path") { paint(c, st, new Path2D(m.d)); }').
js_cmds_line('    else if (m.op === "text") {').
js_cmds_line('      const s = String(m.text);').
js_cmds_line('      if (!st || st.fill === undefined || st.fill !== "none") c.fillText(s, m.x, m.y);').
js_cmds_line('      if (st && st.stroke !== undefined && st.stroke !== "none") c.strokeText(s, m.x, m.y);').
js_cmds_line('    } else if (m.op === "group") { applyTf(c, m.transforms); drawCmds(c, m.children); }').
js_cmds_line('    c.restore();').
js_cmds_line('  }').
js_cmds_line('}').

js_render_line('function drawGrid(c, vw, vh) {').
js_render_line('  const raw = Math.pow(10, Math.floor(Math.log10(80 / zoom)));').
js_render_line('  const step = Number.isFinite(raw) && raw > 0 ? raw : 10;').
js_render_line('  const x0 = Math.max(0, Math.floor((-ox / zoom) / step) * step), x1 = Math.min(W, (vw - ox) / zoom);').
js_render_line('  const y0 = Math.max(0, Math.floor((-oy / zoom) / step) * step), y1 = Math.min(H, (vh - oy) / zoom);').
js_render_line('  c.save(); c.strokeStyle = "rgba(128,128,128,0.28)"; c.lineWidth = 1 / zoom;').
js_render_line('  for (let x = x0; x <= x1; x += step) { c.beginPath(); c.moveTo(x, Math.max(0, y0)); c.lineTo(x, Math.min(H, y1)); c.stroke(); }').
js_render_line('  for (let y = y0; y <= y1; y += step) { c.beginPath(); c.moveTo(Math.max(0, x0), y); c.lineTo(Math.min(W, x1), y); c.stroke(); }').
js_render_line('  c.restore();').
js_render_line('}').
js_render_line('function activeCmds() {').
js_render_line('  if (data.mode === "canvas") return data.commands;').
js_render_line('  return (data.frames && data.frames.length) ? data.frames[frameIdx].commands : [];').
js_render_line('}').
js_render_line('function render() {').
js_render_line('  const zr = el("btn-zoom-reset"); if (zr) zr.textContent = Math.round(zoom * 100) + "%";').
js_render_line('  const gb = el("btn-grid"); if (gb) gb.setAttribute("aria-pressed", String(grid));').
js_render_line('  const r = stage.getBoundingClientRect(), dpr = window.devicePixelRatio || 1;').
js_render_line('  if (vp) {').
js_render_line('    vp.style.transform = "translate(" + ox + "px," + oy + "px) scale(" + zoom + ")";').
js_render_line('    if (svgGrid) {').
js_render_line('      svgGrid.width = Math.max(1, Math.floor(r.width * dpr)); svgGrid.height = Math.max(1, Math.floor(r.height * dpr));').
js_render_line('      const gc = svgGrid.getContext("2d"); gc.setTransform(dpr, 0, 0, dpr, 0, 0); gc.clearRect(0, 0, r.width, r.height);').
js_render_line('      if (grid) { gc.save(); gc.translate(ox, oy); gc.scale(zoom, zoom); drawGrid(gc, r.width, r.height); gc.restore(); }').
js_render_line('    } return;').
js_render_line('  }').
js_render_line('  canvas.width = Math.max(1, Math.floor(r.width * dpr)); canvas.height = Math.max(1, Math.floor(r.height * dpr));').
js_render_line('  ctx.setTransform(dpr, 0, 0, dpr, 0, 0); ctx.clearRect(0, 0, r.width, r.height);').
js_render_line('  ctx.save(); ctx.translate(ox, oy); ctx.scale(zoom, zoom);').
js_render_line('  if (opts.background !== "transparent" && opts.background !== "none") { ctx.fillStyle = opts.background; ctx.fillRect(0, 0, W, H); }').
js_render_line('  ctx.beginPath(); ctx.rect(0, 0, W, H); ctx.clip();').
js_render_line('  drawCmds(ctx, activeCmds()); if (grid) drawGrid(ctx, r.width, r.height); ctx.restore(); updateFrameUI();').
js_render_line('}').

js_anim_line('function updateFrameUI() {').
js_anim_line('  if (data.mode !== "animation") return;').
js_anim_line('  const n = data.frames.length, seek = el("seek"), info = el("frame-info"), lbl = el("frame-label");').
js_anim_line('  if (seek) { seek.max = Math.max(0, n - 1); seek.value = String(frameIdx); }').
js_anim_line('  if (info) info.textContent = n ? (frameIdx + 1) + " / " + n : "0 / 0";').
js_anim_line('  if (lbl) lbl.textContent = n && data.frames[frameIdx].label !== undefined ? String(data.frames[frameIdx].label) : "";').
js_anim_line('  const pb = el("btn-play"); if (pb) pb.textContent = playing ? "Pause" : "Play";').
js_anim_line('}').
js_anim_line('function stepFrame(d) {').
js_anim_line('  if (data.mode !== "animation" || !data.frames.length) return;').
js_anim_line('  const n = data.frames.length; frameIdx = (frameIdx + d + n) % n; render();').
js_anim_line('}').
js_anim_line('function stopPlay() { playing = false; if (timer !== null) { clearTimeout(timer); timer = null; } updateFrameUI(); }').
js_anim_line('function scheduleNext() {').
js_anim_line('  if (!playing || data.mode !== "animation" || !data.frames.length) return;').
js_anim_line('  const fr = data.frames[frameIdx], base = fr.duration !== undefined ? fr.duration : 1000 / opts.fps;').
js_anim_line('  timer = setTimeout(() => {').
js_anim_line('    if (!playing) return;').
js_anim_line('    if (frameIdx + 1 < data.frames.length) { frameIdx++; render(); scheduleNext(); }').
js_anim_line('    else if (opts.loop) { frameIdx = 0; render(); scheduleNext(); } else stopPlay();').
js_anim_line('  }, Math.max(16, base / speed));').
js_anim_line('}').
js_anim_line('function togglePlay() {').
js_anim_line('  if (data.mode !== "animation" || !data.frames.length) return;').
js_anim_line('  if (playing) stopPlay(); else { playing = true; updateFrameUI(); scheduleNext(); }').
js_anim_line('}').
js_anim_line('function zoomAt(cx, cy, f) {').
js_anim_line('  const minZ = Math.min(0.05, baseZoom / 32), maxZ = Math.max(32, baseZoom * 32);').
js_anim_line('  const nz = Math.min(maxZ, Math.max(minZ, zoom * f));').
js_anim_line('  ox = cx - (cx - ox) * (nz / zoom); oy = cy - (cy - oy) * (nz / zoom); zoom = nz; render();').
js_anim_line('}').
js_anim_line('function saveOutput() {').
js_anim_line('  const a = document.createElement("a");').
js_anim_line('  if (data.mode === "svg") {').
js_anim_line('    const url = URL.createObjectURL(new Blob([data.svg], { type: "image/svg+xml;charset=utf-8" }));').
js_anim_line('    a.href = url; a.download = "image.svg"; a.click(); setTimeout(() => URL.revokeObjectURL(url), 1000); return;').
js_anim_line('  }').
js_anim_line('  const off = document.createElement("canvas"), maxDim = Math.max(W, H);').
js_anim_line('  const sc = Math.min(8192 / maxDim, maxDim < 512 ? 512 / maxDim : 1);').
js_anim_line('  off.width = Math.max(1, Math.round(W * sc)); off.height = Math.max(1, Math.round(H * sc));').
js_anim_line('  const oc = off.getContext("2d"); oc.scale(off.width / W, off.height / H);').
js_anim_line('  if (opts.background !== "transparent" && opts.background !== "none") { oc.fillStyle = opts.background; oc.fillRect(0, 0, W, H); }').
js_anim_line('  oc.beginPath(); oc.rect(0, 0, W, H); oc.clip();').
js_anim_line('  drawCmds(oc, activeCmds()); a.href = off.toDataURL("image/png"); a.download = "canvas.png"; a.click();').
js_anim_line('}').

js_events_line('function endDrag(e) { if (!drag || (e && e.pointerId !== drag.id)) return; drag = null; stage.classList.remove("drag"); }').
js_events_line('stage.addEventListener("pointerdown", (e) => { if (e.button !== 0) return; drag = { id: e.pointerId, x: e.clientX, y: e.clientY, ox, oy }; stage.classList.add("drag"); stage.setPointerCapture(e.pointerId); });').
js_events_line('stage.addEventListener("pointermove", (e) => {').
js_events_line('  const r = stage.getBoundingClientRect(), lx = (e.clientX - r.left - ox) / zoom, ly = (e.clientY - r.top - oy) / zoom;').
js_events_line('  const ce = el("coords"); if (ce) ce.textContent = "(" + lx.toFixed(1) + ", " + ly.toFixed(1) + ")";').
js_events_line('  if (drag) { ox = drag.ox + e.clientX - drag.x; oy = drag.oy + e.clientY - drag.y; render(); }').
js_events_line('});').
js_events_line('stage.addEventListener("pointerup", endDrag);').
js_events_line('stage.addEventListener("pointercancel", endDrag);').
js_events_line('stage.addEventListener("wheel", (e) => { e.preventDefault(); const r = stage.getBoundingClientRect(); zoomAt(e.clientX - r.left, e.clientY - r.top, e.deltaY < 0 ? 1.15 : 1 / 1.15); }, { passive: false });').
js_events_line('const bind = (id, ev, fn) => { const n = el(id); if (n) n.addEventListener(ev, fn); };').
js_events_line('bind("btn-zoom-in", "click", () => { const r = stage.getBoundingClientRect(); zoomAt(r.width / 2, r.height / 2, 1.25); });').
js_events_line('bind("btn-zoom-out", "click", () => { const r = stage.getBoundingClientRect(); zoomAt(r.width / 2, r.height / 2, 0.8); });').
js_events_line('bind("btn-zoom-reset", "click", fitView);').
js_events_line('bind("btn-grid", "click", () => { grid = !grid; render(); });').
js_events_line('bind("btn-theme", "click", () => { const h = document.documentElement; h.dataset.theme = h.dataset.theme === "dark" ? "light" : "dark"; });').
js_events_line('bind("btn-save", "click", saveOutput);').
js_events_line('bind("btn-play", "click", togglePlay);').
js_events_line('bind("btn-prev", "click", () => { stopPlay(); stepFrame(-1); });').
js_events_line('bind("btn-next", "click", () => { stopPlay(); stepFrame(1); });').
js_events_line('bind("seek", "input", (e) => { stopPlay(); frameIdx = Number(e.target.value); render(); });').
js_events_line('bind("speed", "change", (e) => { speed = Number(e.target.value) || 1; });').
js_events_line('window.addEventListener("keydown", (e) => {').
js_events_line('  if (e.target && (e.target.tagName === "INPUT" || e.target.tagName === "SELECT")) return;').
js_events_line('  if (e.key === " ") { e.preventDefault(); togglePlay(); }').
js_events_line('  else if (e.key === "ArrowLeft") { stopPlay(); stepFrame(-1); }').
js_events_line('  else if (e.key === "ArrowRight") { stopPlay(); stepFrame(1); }').
js_events_line('  else if (e.key === "g") { grid = !grid; render(); }').
js_events_line('  else if (e.key === "0") fitView();').
js_events_line('});').
js_events_line('window.addEventListener("resize", render);').
js_events_line('fitView();').
js_events_line('})();').
