% library(html_canvas)（自己完結型 HTML ビューア出力・Canvas/Animation/SVG）。
% テストは tests/pl/lib_html_canvas.pl と tests/pl/japanese.pl。
% 書き出し前にシーン全体を検証し、不正な項による途中書き込みや既存ファイルの破壊を防ぐ。
% 埋め込み JSON は <, >, &, U+2028, U+2029 を Unicode エスケープして script 境界を保護する。
:- module(html_canvas, [
    html_canvas_atom/2,
    html_canvas_codes/2,
    html_canvas_write/2,
    html_canvas_file/2
]).
:- set_prolog_flag(double_quotes, codes).
:- use_module(library(json), [json_codes/2]).
:- use_module(library(svg), [svg_atom/2]).

html_canvas_atom(Scene, Atom) :-
    prepare_scene(Scene, html_canvas_atom/2, Plan),
    must_be_atom_or_var(Atom, html_canvas_atom/2),
    catch(with_output_to(atom(Out), write_plan_current(Plan)),
          error(Formal, _),
          throw(error(Formal, context(html_canvas_atom/2, _)))),
    Atom = Out.

html_canvas_codes(Scene, Codes) :-
    prepare_scene(Scene, html_canvas_codes/2, Plan),
    must_be_list_or_partial(Codes, html_canvas_codes/2),
    catch(with_output_to(codes(Out), write_plan_current(Plan)),
          error(Formal, _),
          throw(error(Formal, context(html_canvas_codes/2, _)))),
    Codes = Out.

html_canvas_write(Stream, Scene) :-
    check_text_stream(Stream, output, html_canvas_write/2),
    prepare_scene(Scene, html_canvas_write/2, Plan),
    catch(write_plan(Plan, Stream),
          error(Formal, _),
          throw(error(Formal, context(html_canvas_write/2, _)))).

html_canvas_file(Path, Scene) :-
    must_be_atom(Path, html_canvas_file/2),
    prepare_scene(Scene, html_canvas_file/2, Plan),
    catch(setup_call_cleanup(open(Path, write, S, [encoding('UTF-8')]),
                             write_plan(Plan, S),
                             close(S)),
          error(Formal, _),
          throw(error(Formal, context(html_canvas_file/2, _)))).

write_plan_current(Plan) :-
    current_output(S),
    write_plan(Plan, S).

% --- 引数・ストリーム検証 ---

must_be_atom(X, PI) :-
    ( var(X) -> throw(error(instantiation_error, context(PI, _)))
    ; atom(X) -> true
    ; throw(error(type_error(atom, X), context(PI, _))) ).

must_be_atom_or_var(X, PI) :-
    ( var(X) -> true
    ; atom(X) -> true
    ; throw(error(type_error(atom, X), context(PI, _))) ).

must_be_list_or_partial(List, PI) :-
    ( catch(length_once(List), error(Formal, _), throw(error(Formal, context(PI, _)))), fail ; true ).

length_once(List) :- length(List, _), !.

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
    pos_num(W), pos_num(H),
    default_opts(Opts),
    valid_cmds(Cmds).
build_plan(canvas(W, H, OptList, Cmds), _, plan(canvas, W, H, Opts, Cmds)) :-
    pos_num(W), pos_num(H),
    parse_opts(OptList, Opts),
    valid_cmds(Cmds).
build_plan(animation(W, H, Frames), _, plan(animation, W, H, Opts, Frames)) :-
    pos_num(W), pos_num(H),
    default_opts(Opts),
    valid_frames(Frames).
build_plan(animation(W, H, OptList, Frames), _, plan(animation, W, H, Opts, Frames)) :-
    pos_num(W), pos_num(H),
    parse_opts(OptList, Opts),
    valid_frames(Frames).
build_plan(svg_view(SvgDoc), PI, plan(svg, W, H, Opts, SvgAtom)) :-
    default_opts(Opts),
    prepare_svg_view(SvgDoc, svg_view(SvgDoc), PI, W, H, SvgAtom).
build_plan(svg_view(OptList, SvgDoc), PI, plan(svg, W, H, Opts, SvgAtom)) :-
    parse_opts(OptList, Opts),
    prepare_svg_view(SvgDoc, svg_view(OptList, SvgDoc), PI, W, H, SvgAtom).

prepare_svg_view(SvgDoc, Scene, PI, W, H, SvgAtom) :-
    ( SvgDoc = svg(W, H, _) ; SvgDoc = svg(W, H, _, _) ),
    catch(svg_atom(SvgDoc, SvgAtom),
          error(Formal, _),
          rethrow_svg_error(Formal, Scene, PI)).

rethrow_svg_error(type_error(svg_document, _), Scene, PI) :- !,
    throw(error(type_error(html_canvas_scene, Scene), context(PI, _))).
rethrow_svg_error(Formal, _, PI) :-
    throw(error(Formal, context(PI, _))).

% --- オプション ---

default_opts(opts('Mosa Canvas', '#ffffff', 12, true, false, true, light)).

parse_opts(List, Opts) :-
    default_opts(Init),
    apply_opts(List, Init, Opts).

apply_opts([], Opts, Opts).
apply_opts([Opt|Rest], Opts0, Opts) :-
    apply_opt(Opt, Opts0, Opts1),
    apply_opts(Rest, Opts1, Opts).

apply_opt(title(T), opts(_, Bg, Fps, Loop, Grid, Ctrl, Th),
          opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- valid_text_atom(T).
apply_opt(background(Bg), opts(T, _, Fps, Loop, Grid, Ctrl, Th),
          opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- valid_text_atom(Bg).
apply_opt(fps(Fps), opts(T, Bg, _, Loop, Grid, Ctrl, Th),
          opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- pos_num(Fps).
apply_opt(loop(Loop), opts(T, Bg, Fps, _, Grid, Ctrl, Th),
          opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- bool_atom(Loop).
apply_opt(grid(Grid), opts(T, Bg, Fps, Loop, _, Ctrl, Th),
          opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- bool_atom(Grid).
apply_opt(controls(Ctrl), opts(T, Bg, Fps, Loop, Grid, _, Th),
          opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- bool_atom(Ctrl).
apply_opt(theme(Th), opts(T, Bg, Fps, Loop, Grid, Ctrl, _),
          opts(T, Bg, Fps, Loop, Grid, Ctrl, Th)) :- valid_theme(Th).

bool_atom(true).
bool_atom(false).

valid_theme(light).
valid_theme(dark).

% --- フレーム・コマンド検証 ---

valid_frames([]).
valid_frames([F|Rest]) :-
    valid_frame(F),
    valid_frames(Rest).

valid_frame(frame(Cmds)) :-
    valid_cmds(Cmds).
valid_frame(frame(Label, Cmds)) :-
    valid_text_content(Label),
    valid_cmds(Cmds).
valid_frame(frame(Label, Duration, Cmds)) :-
    valid_text_content(Label),
    pos_num(Duration),
    valid_cmds(Cmds).

valid_cmds([]).
valid_cmds([Cmd|Rest]) :-
    valid_cmd(Cmd),
    valid_cmds(Rest).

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

valid_path_spec(Spec) :- ( atom(Spec) -> valid_text_atom(Spec) ; valid_path_cmds(Spec) ).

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

flag01(V) :- ( V == 0 ; V == 1 ).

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
valid_style([Item|Rest]) :-
    valid_style_item(Item), valid_style(Rest).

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
valid_non_neg_list([N|Rest]) :-
    non_neg_num(N), valid_non_neg_list(Rest).

% --- 基本型検証 ---

finite_num(N) :-
    number(N),
    ( integer(N) -> true ; abs(N) < inf ).

pos_num(N) :- finite_num(N), N > 0.
non_neg_num(N) :- finite_num(N), N >= 0.
unit_num(N) :- finite_num(N), N >= 0, N =< 1.

valid_text_content(V) :-
    ( finite_num(V) -> true ; valid_text_atom(V) ).

valid_text_atom(A) :-
    atom(A),
    atom_codes(A, Cs),
    valid_text_codes(Cs).

valid_text_codes([]).
valid_text_codes([C|Rest]) :-
    ( C =:= 9 -> true ; C =:= 10 -> true ; C =:= 13 -> true
    ; C >= 32, C =\= 0xFFFE, C =\= 0xFFFF ),
    valid_text_codes(Rest).

% --- JSON 変換 ---

opts_json(opts(Title, Bg, Fps, Loop, Grid, Ctrl, Theme),
          object([title-string(Title), background-string(Bg), fps-Fps,
                  loop-Loop, grid-Grid, controls-Ctrl, theme-string(Theme)])).

style_json(Style, object(Pairs)) :-
    style_pairs(Style, Pairs).

style_pairs([], []).
style_pairs([Item|Rest], [Pair|Pairs]) :-
    style_pair(Item, Pair),
    style_pairs(Rest, Pairs).

style_pair(fill(C), fill-string(C)).
style_pair(stroke(C), stroke-string(C)).
style_pair(line_width(W), lineWidth-W).
style_pair('stroke-width'(W), lineWidth-W).
style_pair(line_cap(C), lineCap-string(C)).
style_pair(line_join(J), lineJoin-string(J)).
style_pair(dash(L), dash-L).
style_pair(opacity(O), opacity-O).
style_pair(font(F), font-string(F)).
style_pair(align(A), align-string(A)).
style_pair(baseline(B), baseline-string(B)).

points_json([], []).
points_json([X-Y|Rest], [[X, Y]|Out]) :-
    points_json(Rest, Out).

transforms_json([], []).
transforms_json([T|Rest], [Obj|Out]) :-
    transform_json(T, Obj),
    transforms_json(Rest, Out).

transform_json(translate(X), object([op-string(translate), x-X, y-0])).
transform_json(translate(X, Y), object([op-string(translate), x-X, y-Y])).
transform_json(rotate(Deg), object([op-string(rotate), deg-Deg])).
transform_json(rotate(Deg, CX, CY), object([op-string(rotate), deg-Deg, cx-CX, cy-CY])).
transform_json(scale(S), object([op-string(scale), x-S, y-S])).
transform_json(scale(SX, SY), object([op-string(scale), x-SX, y-SY])).
transform_json(skew_x(Deg), object([op-string(skewX), deg-Deg])).
transform_json(skew_y(Deg), object([op-string(skewY), deg-Deg])).
transform_json(matrix(A, B, C, D, E, F),
               object([op-string(matrix), a-A, b-B, c-C, d-D, e-E, f-F])).
transform_json(opacity(O), object([op-string(opacity), value-O])).

cmds_json([], []).
cmds_json([Cmd|Rest], [Obj|Out]) :-
    cmd_json(Cmd, Obj),
    cmds_json(Rest, Out).

cmd_json(clear, object([op-string(clear)])).
cmd_json(clear(C), object([op-string(clear), color-string(C)])).
cmd_json(rect(X, Y, W, H, St), object([op-string(rect), x-X, y-Y, w-W, h-H, style-StJ])) :- style_json(St, StJ).
cmd_json(circle(CX, CY, R, St), object([op-string(circle), cx-CX, cy-CY, r-R, style-StJ])) :- style_json(St, StJ).
cmd_json(ellipse(CX, CY, RX, RY, St), object([op-string(ellipse), cx-CX, cy-CY, rx-RX, ry-RY, style-StJ])) :- style_json(St, StJ).
cmd_json(line(X1, Y1, X2, Y2, St), object([op-string(line), x1-X1, y1-Y1, x2-X2, y2-Y2, style-StJ])) :- style_json(St, StJ).
cmd_json(polyline(Pts, St), object([op-string(polyline), points-PtsJ, style-StJ])) :- points_json(Pts, PtsJ), style_json(St, StJ).
cmd_json(polygon(Pts, St), object([op-string(polygon), points-PtsJ, style-StJ])) :- points_json(Pts, PtsJ), style_json(St, StJ).
cmd_json(arc(CX, CY, R, S, E, St), object([op-string(arc), cx-CX, cy-CY, r-R, start-S, end-E, style-StJ])) :- style_json(St, StJ).
cmd_json(bezier(X1, Y1, CX1, CY1, CX2, CY2, X2, Y2, St),
         object([op-string(bezier), x1-X1, y1-Y1, cx1-CX1, cy1-CY1, cx2-CX2, cy2-CY2, x2-X2, y2-Y2, style-StJ])) :- style_json(St, StJ).
cmd_json(quad(X1, Y1, CX, CY, X2, Y2, St),
         object([op-string(quad), x1-X1, y1-Y1, cx-CX, cy-CY, x2-X2, y2-Y2, style-StJ])) :- style_json(St, StJ).
cmd_json(path(Spec, St), object([op-string(path), d-string(D), style-StJ])) :- path_spec_atom(Spec, D), style_json(St, StJ).
cmd_json(text(X, Y, Content, St), object([op-string(text), x-X, y-Y, text-ValJ, style-StJ])) :- text_val_json(Content, ValJ), style_json(St, StJ).
cmd_json(group(Ts, Children), object([op-string(group), transforms-TsJ, children-ChJ])) :- transforms_json(Ts, TsJ), cmds_json(Children, ChJ).

text_val_json(V, ValJ) :-
    ( number(V) -> ValJ = V ; ValJ = string(V) ).

path_spec_atom(Spec, D) :-
    (   atom(Spec)
    ->  D = Spec
    ;   path_cmds_codes(Spec, Codes, []),
        atom_codes(D, Codes)
    ).

path_cmds_codes([], Tail, Tail).
path_cmds_codes([Cmd|Rest], Codes, Tail) :-
    path_cmd_codes(Cmd, Codes, Mid),
    (   Rest == []
    ->  Mid = Tail
    ;   Mid = [32|Next],
        path_cmds_codes(Rest, Next, Tail)
    ).

path_cmd_codes(m(X, Y), C, T) :- cmd_nums_codes(0'M, [X, Y], C, T).
path_cmd_codes(mr(DX, DY), C, T) :- cmd_nums_codes(0'm, [DX, DY], C, T).
path_cmd_codes(l(X, Y), C, T) :- cmd_nums_codes(0'L, [X, Y], C, T).
path_cmd_codes(lr(DX, DY), C, T) :- cmd_nums_codes(0'l, [DX, DY], C, T).
path_cmd_codes(h(X), C, T) :- cmd_nums_codes(0'H, [X], C, T).
path_cmd_codes(hr(DX), C, T) :- cmd_nums_codes(0'h, [DX], C, T).
path_cmd_codes(v(Y), C, T) :- cmd_nums_codes(0'V, [Y], C, T).
path_cmd_codes(vr(DY), C, T) :- cmd_nums_codes(0'v, [DY], C, T).
path_cmd_codes(q(CX, CY, X, Y), C, T) :- cmd_nums_codes(0'Q, [CX, CY, X, Y], C, T).
path_cmd_codes(qr(CDX, CDY, DX, DY), C, T) :- cmd_nums_codes(0'q, [CDX, CDY, DX, DY], C, T).
path_cmd_codes(c(X1, Y1, X2, Y2, X, Y), C, T) :- cmd_nums_codes(0'C, [X1, Y1, X2, Y2, X, Y], C, T).
path_cmd_codes(cr(DX1, DY1, DX2, DY2, DX, DY), C, T) :- cmd_nums_codes(0'c, [DX1, DY1, DX2, DY2, DX, DY], C, T).
path_cmd_codes(a(RX, RY, Rot, L, Sw, X, Y), C, T) :- cmd_nums_codes(0'A, [RX, RY, Rot, L, Sw, X, Y], C, T).
path_cmd_codes(ar(RX, RY, Rot, L, Sw, DX, DY), C, T) :- cmd_nums_codes(0'a, [RX, RY, Rot, L, Sw, DX, DY], C, T).
path_cmd_codes(z, [0'Z|T], T).

cmd_nums_codes(Op, [N|Rest], [Op|C1], Tail) :-
    num_codes_diff(N, C1, C2),
    space_nums_codes(Rest, C2, Tail).

space_nums_codes([], T, T).
space_nums_codes([N|Rest], [32|C1], Tail) :-
    num_codes_diff(N, C1, C2),
    space_nums_codes(Rest, C2, Tail).

num_codes_diff(N, Codes, Tail) :-
    number_codes(N, Ds),
    append_diff(Ds, Tail, Codes).

append_diff([], T, T).
append_diff([H|R], T, [H|Out]) :- append_diff(R, T, Out).

frame_json(frame(Cmds), object([commands-CmdsJ])) :-
    cmds_json(Cmds, CmdsJ).
frame_json(frame(Label, Cmds), object([label-LJ, commands-CmdsJ])) :-
    text_val_json(Label, LJ),
    cmds_json(Cmds, CmdsJ).
frame_json(frame(Label, Dur, Cmds), object([label-LJ, duration-Dur, commands-CmdsJ])) :-
    text_val_json(Label, LJ),
    cmds_json(Cmds, CmdsJ).

% --- HTML 書き出し ---

write_plan(plan(Mode, W, H, Opts, Payload), S) :-
    Opts = opts(Title, _, _, _, _, Controls, Theme),
    write(S, '<!DOCTYPE html><html lang="en" data-theme="'),
    write(S, Theme),
    write(S, '"><head><meta charset="UTF-8">'),
    write(S, '<meta name="viewport" content="width=device-width,initial-scale=1">'),
    write(S, '<title>'),
    write_html_escaped(Title, S),
    write(S, '</title><style>'),
    write_css(S),
    write(S, '</style></head><body><div class="app">'),
    write_header(Mode, Title, Controls, S),
    write(S, '<main class="stage" id="stage">'),
    (   Mode == svg
    ->  write(S, '<div id="viewport"><div id="svg-host"></div></div>')
    ;   write(S, '<canvas id="canvas"></canvas>')
    ),
    write(S, '</main>'),
    write_footer(Mode, Controls, S),
    write(S, '</div><script type="application/json" id="mosa-data">'),
    write_scene_json(Mode, W, H, Opts, Payload, S),
    write(S, '</script><script>'),
    write_js(S),
    write(S, '</script></body></html>').

write_header(Mode, Title, Controls, S) :-
    (   Controls == false
    ->  true
    ;   write(S, '<header class="bar"><span class="title">'),
        write_html_escaped(Title, S),
        write(S, '</span><span class="spacer"></span>'),
        write(S, '<button id="btn-zoom-out" title="Zoom out">-</button>'),
        write(S, '<button id="btn-zoom-reset" title="Reset view (0)">100%</button>'),
        write(S, '<button id="btn-zoom-in" title="Zoom in">+</button>'),
        write(S, '<button id="btn-grid" title="Toggle grid (g)">Grid</button>'),
        write(S, '<button id="btn-theme" title="Toggle theme">Theme</button>'),
        (   Mode == svg
        ->  write(S, '<button id="btn-save">Save SVG</button>')
        ;   write(S, '<button id="btn-save">Save PNG</button>')
        ),
        write(S, '</header>')
    ).

write_footer(Mode, Controls, S) :-
    (   Controls == false
    ->  true
    ;   write(S, '<footer class="bar">'),
        (   Mode == animation
        ->  write(S, '<button id="btn-prev" title="Previous frame">&lt;</button>'),
            write(S, '<button id="btn-play" title="Play/Pause (Space)">Play</button>'),
            write(S, '<button id="btn-next" title="Next frame">&gt;</button>'),
            write(S, '<input id="seek" type="range" min="0" max="0" value="0">'),
            write(S, '<span id="frame-info">0 / 0</span>'),
            write(S, '<select id="speed" title="Playback speed">'),
            write(S, '<option value="0.25">0.25x</option>'),
            write(S, '<option value="0.5">0.5x</option>'),
            write(S, '<option value="1" selected>1x</option>'),
            write(S, '<option value="2">2x</option>'),
            write(S, '<option value="4">4x</option></select>'),
            write(S, '<span id="frame-label" class="label"></span>')
        ;   true
        ),
        write(S, '<span class="spacer"></span><span id="coords">(0, 0)</span></footer>')
    ).

% animation は 1 フレームずつ JSON 化して書き出し、全フレームのコード列を同時に抱えない。
write_scene_json(canvas, W, H, Opts, Cmds, S) :-
    opts_json(Opts, OptsJ),
    cmds_json(Cmds, CmdsJ),
    write_json_safe(object([mode-string(canvas), width-W, height-H,
                            options-OptsJ, commands-CmdsJ]), S).
write_scene_json(svg, W, H, Opts, SvgAtom, S) :-
    opts_json(Opts, OptsJ),
    write_json_safe(object([mode-string(svg), width-W, height-H,
                            options-OptsJ, svg-string(SvgAtom)]), S).
write_scene_json(animation, W, H, Opts, Frames, S) :-
    opts_json(Opts, OptsJ),
    write(S, '{"mode":"animation","width":'),
    write(S, W),
    write(S, ',"height":'),
    write(S, H),
    write(S, ',"options":'),
    write_json_safe(OptsJ, S),
    write(S, ',"frames":['),
    write_frames_json(Frames, S),
    write(S, ']}').

write_frames_json([], _).
write_frames_json([F|Rest], S) :-
    frame_json(F, FJ), write_json_safe(FJ, S),
    ( Rest == [] -> true ; put_code(S, 0',), write_frames_json(Rest, S) ).

write_json_safe(Term, S) :-
    json_codes(Term, Codes), write_script_safe_codes(Codes, S).

% script 要素の早期終了や JS 行区切りによる構文破壊を防ぐため 5 文字を Unicode エスケープする。
write_script_safe_codes([], _).
write_script_safe_codes([C|Rest], S) :-
    write_script_safe_code(C, S), write_script_safe_codes(Rest, S).

write_script_safe_code(0'<, S) :- !, write(S, '\\u003c').
write_script_safe_code(0'>, S) :- !, write(S, '\\u003e').
write_script_safe_code(0'&, S) :- !, write(S, '\\u0026').
write_script_safe_code(0x2028, S) :- !, write(S, '\\u2028').
write_script_safe_code(0x2029, S) :- !, write(S, '\\u2029').
write_script_safe_code(C, S) :- put_code(S, C).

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
    write(S, '.grid-on{background-image:linear-gradient(to right,rgba(128,128,128,.22) 1px,transparent 1px),linear-gradient(to bottom,rgba(128,128,128,.22) 1px,transparent 1px);background-size:20px 20px}').

write_js(S) :-
    (   js_line(Line),
        write(S, Line),
        put_code(S, 10),
        fail
    ;   true
    ).

js_line('(() => {').
js_line('const data = JSON.parse(document.getElementById("mosa-data").textContent);').
js_line('const opts = data.options, stage = document.getElementById("stage");').
js_line('const W = data.width, H = data.height;').
js_line('let zoom = 1, ox = 0, oy = 0, grid = !!opts.grid, drag = null;').
js_line('let frameIdx = 0, playing = false, speed = 1, timer = null;').
js_line('const el = (id) => document.getElementById(id);').
js_line('const canvas = el("canvas"), ctx = canvas ? canvas.getContext("2d") : null;').
js_line('const vp = el("viewport"), svgHost = el("svg-host");').
js_line('if (svgHost) {').
js_line('  const doc = new DOMParser().parseFromString(data.svg, "image/svg+xml");').
js_line('  svgHost.appendChild(document.importNode(doc.documentElement, true));').
js_line('  svgHost.style.background = opts.background;').
js_line('}').
js_line('function fitView() {').
js_line('  const r = stage.getBoundingClientRect();').
js_line('  const pad = 24, s = Math.min((r.width - pad) / W, (r.height - pad) / H);').
js_line('  zoom = Math.max(0.05, Number.isFinite(s) && s > 0 ? s : 1);').
js_line('  ox = (r.width - W * zoom) / 2; oy = (r.height - H * zoom) / 2;').
js_line('  render();').
js_line('}').
js_line('function applyStyle(c, st) {').
js_line('  if (!st) return;').
js_line('  if (st.fill !== undefined) c.fillStyle = st.fill;').
js_line('  if (st.stroke !== undefined) c.strokeStyle = st.stroke;').
js_line('  if (st.lineWidth !== undefined) c.lineWidth = st.lineWidth;').
js_line('  if (st.lineCap) c.lineCap = st.lineCap;').
js_line('  if (st.lineJoin) c.lineJoin = st.lineJoin;').
js_line('  if (Array.isArray(st.dash)) c.setLineDash(st.dash);').
js_line('  if (st.opacity !== undefined) c.globalAlpha *= st.opacity;').
js_line('  if (st.font) c.font = st.font;').
js_line('  if (st.align) c.textAlign = st.align;').
js_line('  if (st.baseline) c.textBaseline = st.baseline;').
js_line('}').
js_line('function paint(c, st) {').
js_line('  const hasF = st && st.fill !== undefined && st.fill !== "none";').
js_line('  const hasS = st && st.stroke !== undefined && st.stroke !== "none";').
js_line('  if (hasF) c.fill();').
js_line('  if (hasS || (!hasF && (!st || st.fill === undefined))) c.stroke();').
js_line('}').
js_line('function applyTf(c, list) {').
js_line('  for (const t of list) {').
js_line('    if (t.op === "translate") c.translate(t.x, t.y);').
js_line('    else if (t.op === "rotate") {').
js_line('      const rad = t.deg * Math.PI / 180;').
js_line('      if (t.cx !== undefined) { c.translate(t.cx, t.cy); c.rotate(rad); c.translate(-t.cx, -t.cy); }').
js_line('      else c.rotate(rad);').
js_line('    } else if (t.op === "scale") c.scale(t.x, t.y);').
js_line('    else if (t.op === "skewX") c.transform(1, 0, Math.tan(t.deg * Math.PI / 180), 1, 0, 0);').
js_line('    else if (t.op === "skewY") c.transform(1, Math.tan(t.deg * Math.PI / 180), 0, 1, 0, 0);').
js_line('    else if (t.op === "matrix") c.transform(t.a, t.b, t.c, t.d, t.e, t.f);').
js_line('    else if (t.op === "opacity") c.globalAlpha *= t.value;').
js_line('  }').
js_line('}').
js_line('function drawCmds(c, cmds) {').
js_line('  for (const m of cmds) {').
js_line('    c.save(); const st = m.style; applyStyle(c, st);').
js_line('    if (m.op === "clear") {').
js_line('      c.fillStyle = m.color !== undefined ? m.color : opts.background;').
js_line('      c.fillRect(0, 0, W, H);').
js_line('    } else if (m.op === "rect") {').
js_line('      c.beginPath(); c.rect(m.x, m.y, m.w, m.h); paint(c, st);').
js_line('    } else if (m.op === "circle") {').
js_line('      c.beginPath(); c.arc(m.cx, m.cy, m.r, 0, Math.PI * 2); paint(c, st);').
js_line('    } else if (m.op === "ellipse") {').
js_line('      c.beginPath(); c.ellipse(m.cx, m.cy, m.rx, m.ry, 0, 0, Math.PI * 2); paint(c, st);').
js_line('    } else if (m.op === "line") {').
js_line('      c.beginPath(); c.moveTo(m.x1, m.y1); c.lineTo(m.x2, m.y2); c.stroke();').
js_line('    } else if (m.op === "polyline" || m.op === "polygon") {').
js_line('      if (m.points.length) {').
js_line('        c.beginPath(); c.moveTo(m.points[0][0], m.points[0][1]);').
js_line('        for (let i = 1; i < m.points.length; i++) c.lineTo(m.points[i][0], m.points[i][1]);').
js_line('        if (m.op === "polygon") { c.closePath(); paint(c, st); } else c.stroke();').
js_line('      }').
js_line('    } else if (m.op === "arc") {').
js_line('      c.beginPath(); c.arc(m.cx, m.cy, m.r, m.start * Math.PI / 180, m.end * Math.PI / 180); paint(c, st);').
js_line('    } else if (m.op === "bezier") {').
js_line('      c.beginPath(); c.moveTo(m.x1, m.y1); c.bezierCurveTo(m.cx1, m.cy1, m.cx2, m.cy2, m.x2, m.y2); c.stroke();').
js_line('    } else if (m.op === "quad") {').
js_line('      c.beginPath(); c.moveTo(m.x1, m.y1); c.quadraticCurveTo(m.cx, m.cy, m.x2, m.y2); c.stroke();').
js_line('    } else if (m.op === "path") {').
js_line('      const p = new Path2D(m.d);').
js_line('      const hasF = st && st.fill !== undefined && st.fill !== "none";').
js_line('      const hasS = st && st.stroke !== undefined && st.stroke !== "none";').
js_line('      if (hasF) c.fill(p);').
js_line('      if (hasS || (!hasF && (!st || st.fill === undefined))) c.stroke(p);').
js_line('    } else if (m.op === "text") {').
js_line('      const s = String(m.text);').
js_line('      if (st && st.fill !== undefined) { if (st.fill !== "none") c.fillText(s, m.x, m.y); }').
js_line('      else c.fillText(s, m.x, m.y);').
js_line('      if (st && st.stroke !== undefined && st.stroke !== "none") c.strokeText(s, m.x, m.y);').
js_line('    } else if (m.op === "group") {').
js_line('      applyTf(c, m.transforms); drawCmds(c, m.children);').
js_line('    }').
js_line('    c.restore();').
js_line('  }').
js_line('}').
js_line('function drawGrid(c) {').
js_line('  const step = Math.max(10, Math.pow(10, Math.floor(Math.log10(80 / zoom))));').
js_line('  c.save(); c.strokeStyle = "rgba(128,128,128,0.28)"; c.lineWidth = 1 / zoom;').
js_line('  for (let x = 0; x <= W; x += step) { c.beginPath(); c.moveTo(x, 0); c.lineTo(x, H); c.stroke(); }').
js_line('  for (let y = 0; y <= H; y += step) { c.beginPath(); c.moveTo(0, y); c.lineTo(W, y); c.stroke(); }').
js_line('  c.restore();').
js_line('}').
js_line('function activeCmds() {').
js_line('  if (data.mode === "canvas") return data.commands;').
js_line('  if (data.frames && data.frames.length) return data.frames[frameIdx].commands;').
js_line('  return [];').
js_line('}').
js_line('function render() {').
js_line('  const zr = el("btn-zoom-reset"); if (zr) zr.textContent = Math.round(zoom * 100) + "%";').
js_line('  const gb = el("btn-grid"); if (gb) gb.setAttribute("aria-pressed", String(grid));').
js_line('  if (vp) {').
js_line('    vp.style.transform = "translate(" + ox + "px," + oy + "px) scale(" + zoom + ")";').
js_line('    stage.classList.toggle("grid-on", grid); return;').
js_line('  }').
js_line('  const r = stage.getBoundingClientRect(), dpr = window.devicePixelRatio || 1;').
js_line('  canvas.width = Math.max(1, Math.floor(r.width * dpr));').
js_line('  canvas.height = Math.max(1, Math.floor(r.height * dpr));').
js_line('  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);').
js_line('  ctx.clearRect(0, 0, r.width, r.height);').
js_line('  ctx.save(); ctx.translate(ox, oy); ctx.scale(zoom, zoom);').
js_line('  ctx.fillStyle = opts.background; ctx.fillRect(0, 0, W, H);').
js_line('  ctx.beginPath(); ctx.rect(0, 0, W, H); ctx.clip();').
js_line('  drawCmds(ctx, activeCmds()); if (grid) drawGrid(ctx); ctx.restore();').
js_line('  updateFrameUI();').
js_line('}').
js_line('function updateFrameUI() {').
js_line('  if (data.mode !== "animation") return;').
js_line('  const n = data.frames.length, seek = el("seek"), info = el("frame-info"), lbl = el("frame-label");').
js_line('  if (seek) { seek.max = Math.max(0, n - 1); seek.value = String(frameIdx); }').
js_line('  if (info) info.textContent = n ? (frameIdx + 1) + " / " + n : "0 / 0";').
js_line('  if (lbl) lbl.textContent = n && data.frames[frameIdx].label !== undefined ? String(data.frames[frameIdx].label) : "";').
js_line('  const pb = el("btn-play"); if (pb) pb.textContent = playing ? "Pause" : "Play";').
js_line('}').
js_line('function stepFrame(d) {').
js_line('  if (data.mode !== "animation" || !data.frames.length) return;').
js_line('  const n = data.frames.length;').
js_line('  frameIdx = (frameIdx + d + n) % n; render();').
js_line('}').
js_line('function stopPlay() { playing = false; if (timer !== null) { clearTimeout(timer); timer = null; } updateFrameUI(); }').
js_line('function scheduleNext() {').
js_line('  if (!playing || data.mode !== "animation" || !data.frames.length) return;').
js_line('  const fr = data.frames[frameIdx];').
js_line('  const base = fr.duration !== undefined ? fr.duration : 1000 / opts.fps;').
js_line('  timer = setTimeout(() => {').
js_line('    if (!playing) return;').
js_line('    if (frameIdx + 1 < data.frames.length) { frameIdx++; render(); scheduleNext(); }').
js_line('    else if (opts.loop) { frameIdx = 0; render(); scheduleNext(); }').
js_line('    else stopPlay();').
js_line('  }, Math.max(16, base / speed));').
js_line('}').
js_line('function togglePlay() {').
js_line('  if (data.mode !== "animation" || !data.frames.length) return;').
js_line('  if (playing) stopPlay(); else { playing = true; updateFrameUI(); scheduleNext(); }').
js_line('}').
js_line('function zoomAt(cx, cy, f) {').
js_line('  const nz = Math.min(32, Math.max(0.05, zoom * f));').
js_line('  ox = cx - (cx - ox) * (nz / zoom); oy = cy - (cy - oy) * (nz / zoom);').
js_line('  zoom = nz; render();').
js_line('}').
js_line('function saveOutput() {').
js_line('  const a = document.createElement("a");').
js_line('  if (data.mode === "svg") {').
js_line('    const url = URL.createObjectURL(new Blob([data.svg], { type: "image/svg+xml;charset=utf-8" }));').
js_line('    a.href = url; a.download = "image.svg"; a.click(); setTimeout(() => URL.revokeObjectURL(url), 1000); return;').
js_line('  }').
js_line('  const off = document.createElement("canvas"); off.width = Math.ceil(W); off.height = Math.ceil(H);').
js_line('  const oc = off.getContext("2d"); oc.fillStyle = opts.background; oc.fillRect(0, 0, off.width, off.height);').
js_line('  drawCmds(oc, activeCmds()); a.href = off.toDataURL("image/png"); a.download = "canvas.png"; a.click();').
js_line('}').
js_line('stage.addEventListener("pointerdown", (e) => { drag = { x: e.clientX, y: e.clientY, ox, oy }; stage.classList.add("drag"); stage.setPointerCapture(e.pointerId); });').
js_line('stage.addEventListener("pointermove", (e) => {').
js_line('  const r = stage.getBoundingClientRect(), lx = (e.clientX - r.left - ox) / zoom, ly = (e.clientY - r.top - oy) / zoom;').
js_line('  const ce = el("coords"); if (ce) ce.textContent = "(" + lx.toFixed(1) + ", " + ly.toFixed(1) + ")";').
js_line('  if (drag) { ox = drag.ox + e.clientX - drag.x; oy = drag.oy + e.clientY - drag.y; render(); }').
js_line('});').
js_line('stage.addEventListener("pointerup", () => { drag = null; stage.classList.remove("drag"); });').
js_line('stage.addEventListener("wheel", (e) => { e.preventDefault(); const r = stage.getBoundingClientRect(); zoomAt(e.clientX - r.left, e.clientY - r.top, e.deltaY < 0 ? 1.15 : 1 / 1.15); }, { passive: false });').
js_line('const bind = (id, ev, fn) => { const n = el(id); if (n) n.addEventListener(ev, fn); };').
js_line('bind("btn-zoom-in", "click", () => { const r = stage.getBoundingClientRect(); zoomAt(r.width / 2, r.height / 2, 1.25); });').
js_line('bind("btn-zoom-out", "click", () => { const r = stage.getBoundingClientRect(); zoomAt(r.width / 2, r.height / 2, 0.8); });').
js_line('bind("btn-zoom-reset", "click", fitView);').
js_line('bind("btn-grid", "click", () => { grid = !grid; render(); });').
js_line('bind("btn-theme", "click", () => { const h = document.documentElement; h.dataset.theme = h.dataset.theme === "dark" ? "light" : "dark"; });').
js_line('bind("btn-save", "click", saveOutput);').
js_line('bind("btn-play", "click", togglePlay);').
js_line('bind("btn-prev", "click", () => { stopPlay(); stepFrame(-1); });').
js_line('bind("btn-next", "click", () => { stopPlay(); stepFrame(1); });').
js_line('bind("seek", "input", (e) => { stopPlay(); frameIdx = Number(e.target.value); render(); });').
js_line('bind("speed", "change", (e) => { speed = Number(e.target.value) || 1; });').
js_line('window.addEventListener("keydown", (e) => {').
js_line('  if (e.target && (e.target.tagName === "INPUT" || e.target.tagName === "SELECT")) return;').
js_line('  if (e.key === " ") { e.preventDefault(); togglePlay(); }').
js_line('  else if (e.key === "ArrowLeft") { stopPlay(); stepFrame(-1); }').
js_line('  else if (e.key === "ArrowRight") { stopPlay(); stepFrame(1); }').
js_line('  else if (e.key === "g") { grid = !grid; render(); }').
js_line('  else if (e.key === "0") fitView();').
js_line('});').
js_line('window.addEventListener("resize", render);').
js_line('fitView();').
js_line('})();').
