:- use_module(library(html_canvas)).

read_all_chars(S, Cs) :-
    get_char(S, C),
    (   C == end_of_file
    ->  Cs = []
    ;   Cs = [C|Rest],
        read_all_chars(S, Rest)
    ).

contains_sub(Atom, Sub) :-
    sub_atom(Atom, _, _, _, Sub),
    !.

% canvas/3,4 と全描画コマンド・スタイル・変換。
test(hc_canvas_minimal,
     (html_canvas_atom(canvas(320, 240, []), H),
      contains_sub(H, '<!DOCTYPE html>'),
      contains_sub(H, '"mode":"canvas"'),
      contains_sub(H, '"width":320'),
      contains_sub(H, '"height":240'),
      contains_sub(H, '<canvas id="canvas"></canvas>')), true).

test(hc_canvas_all_cmds_styles_opts,
     (Opts = [title('Demo'), title('Demo 2'), background('#101010'), fps(24),
              loop(false), grid(true), controls(true), theme(dark)],
      Style = [fill('#3b82f6'), stroke('#1d4ed8'), line_width(2), 'stroke-width'(3),
               line_cap(round), line_join(bevel), dash([4, 2]), opacity(0.8),
               font('14px sans-serif'), align(center), baseline(middle)],
      Cmds = [
          clear, clear('#000'),
          rect(1, 2, 30, 40, Style),
          circle(50, 50, 15, []),
          ellipse(60, 60, 20, 10, []),
          line(0, 0, 100, 100, []),
          polyline([0-0, 10-20], []),
          polygon([0-0, 20-0, 10-20], []),
          arc(40, 40, 10, 0, 180, []),
          bezier(0, 0, 10, 20, 30, 20, 40, 0, []),
          quad(0, 0, 20, 30, 40, 0, []),
          path('M0 0 L10 10 Z', []),
          path([m(0, 0), l(5, 5), q(10, 0, 15, 5), c(1, 2, 3, 4, 5, 6), a(4, 4, 0, 0, 1, 8, 8), z], []),
          text(10, 20, 'Hello', Style),
          text(10, 40, 123, []),
          group([translate(5), translate(5, 6), rotate(15), rotate(30, 10, 10),
                 scale(2), scale(1.5, 2), skew_x(5), skew_y(6),
                 matrix(1, 0, 0, 1, 2, 3), opacity(0.5)],
                [circle(0, 0, 5, [])])
      ],
      html_canvas_atom(canvas(400, 300, Opts, Cmds), H),
      contains_sub(H, 'data-theme="dark"'),
      contains_sub(H, '<title>Demo 2</title>'),
      contains_sub(H, '"op":"bezier"'),
      contains_sub(H, '"op":"quad"'),
      contains_sub(H, '"op":"arc"'),
      contains_sub(H, '"op":"skewX"'),
      contains_sub(H, '"op":"skewY"'),
      contains_sub(H, '"op":"matrix"'),
      contains_sub(H, '"lineWidth":3'),
      contains_sub(H, '"text":123')), true).

test(hc_canvas_controls_off,
     (html_canvas_atom(canvas(100, 100, [controls(false)], []), H),
      \+ contains_sub(H, '<header class="bar">'),
      \+ contains_sub(H, '<footer class="bar">')), true).

% animation/3,4（空フレーム含む・frame/1,2,3）。
test(hc_animation_empty,
     (html_canvas_atom(animation(200, 100, []), H),
      contains_sub(H, '"mode":"animation"'),
      contains_sub(H, '"frames":[]'),
      contains_sub(H, 'id="btn-play"')), true).

test(hc_animation_frames,
     (Frames = [
          frame([circle(10, 10, 5, [])]),
          frame('step 2', [circle(20, 10, 5, [])]),
          frame(3, 120, [circle(30, 10, 5, [])])
      ],
      html_canvas_atom(animation(200, 100, [fps(10), loop(true)], Frames), H),
      contains_sub(H, '"label":"step 2"'),
      contains_sub(H, '"label":3'),
      contains_sub(H, '"duration":120')), true).

% svg_view/1,2。
test(hc_svg_view,
     (Doc = svg(120, 80, [rect(0, 0, 120, 80, [fill('#eee')])]),
      html_canvas_atom(svg_view([title('SVG Viewer'), theme(light)], Doc), H),
      contains_sub(H, '"mode":"svg"'),
      contains_sub(H, 'id="svg-host"'),
      contains_sub(H, 'Save SVG'),
      contains_sub(H, '\\u003csvg')), true).

% XSS・script 境界エスケープ。
test(hc_escape_title_and_json_script,
     (Payload = '</script><!--&>',
      atom_codes(Ls, [0x2028, 0x2029]),
      html_canvas_atom(canvas(100, 100, [title(Payload)], [text(1, 2, Payload, []), text(3, 4, Ls, [])]), H),
      contains_sub(H, '<title>&lt;/script&gt;&lt;!--&amp;&gt;</title>'),
      sub_atom(H, Start, _, _, '<script type="application/json" id="mosa-data">'),
      sub_atom(H, Start, _, 0, Tail),
      sub_atom(Tail, End, _, _, '</script>'),
      sub_atom(Tail, 0, End, _, JsonBlock),
      \+ contains_sub(JsonBlock, '</script'),
      \+ contains_sub(JsonBlock, '<!--'),
      contains_sub(JsonBlock, '\\u003c/script\\u003e\\u003c!--\\u0026\\u003e'),
      contains_sub(JsonBlock, '\\u2028\\u2029')), true).

test(hc_escape_svg_view_script,
     (Doc = svg(10, 10, [title('</script>&<>')]),
      html_canvas_atom(svg_view(Doc), H),
      sub_atom(H, Start, _, _, '<script type="application/json" id="mosa-data">'),
      sub_atom(H, Start, _, 0, Tail),
      sub_atom(Tail, End, _, _, '</script>'),
      sub_atom(Tail, 0, End, _, JsonBlock),
      \+ contains_sub(JsonBlock, '<title'),
      contains_sub(JsonBlock, '\\u0026lt;/script\\u0026gt;')), true).

% codes（部分リスト）・write・file・決定性。
test(hc_codes_write_file_det,
     (Scene = canvas(50, 50, [circle(25, 25, 10, [])]),
      setup_call_cleanup(true, html_canvas_atom(Scene, H), D1 = yes),
      D1 == yes,
      atom_codes(H, Cs),
      Cs = [C1, C2|_],
      setup_call_cleanup(true, html_canvas_codes(Scene, [C1, C2|_]), D2 = yes),
      D2 == yes,
      with_output_to(atom(HW), (current_output(O), html_canvas_write(O, Scene))),
      HW == H,
      Path = 'tests/tmp/canvas_test.html',
      html_canvas_file(Path, Scene),
      setup_call_cleanup(open(Path, read, R, [encoding('UTF-8')]), read_all_chars(R, RCs), close(R)),
      atom_chars(HF, RCs),
      HF == H), true).

% 部分書き込み防止・不正シーンでファイル保護。
test(hc_write_no_partial,
     with_output_to(atom(A),
      (current_output(S),
       catch(html_canvas_write(S, canvas(10, 10, [circle(0, 0, -5, [])])),
             error(type_error(html_canvas_scene, _), context(PI, _)), true),
       PI == html_canvas_write/2)),
     solutions([A = ''])).

test(hc_file_no_clobber,
     (Path = 'tests/tmp/canvas_no_clobber.html',
      setup_call_cleanup(open(Path, write, W), write(W, keep), close(W)),
      catch(html_canvas_file(Path, animation(10, 10, [frame(x, -1, [])])),
            error(type_error(html_canvas_scene, _), context(PI, _)), true),
      setup_call_cleanup(open(Path, read, R), read_all_chars(R, Cs), close(R)),
      atom_chars(Text, Cs),
      [PI, Text] == [html_canvas_file/2, keep]), true).

% エラーと context(PI, _)。
test(hc_err_unbound,
     (catch(html_canvas_atom(_, _), error(instantiation_error, context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_partial,
     (catch(html_canvas_atom(canvas(10, 10, [_]), _), error(instantiation_error, context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_cyclic,
     (X = [X], catch(html_canvas_atom(canvas(10, 10, X), _), error(resource_error(cyclic_term), context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_nan_inf,
     (catch(html_canvas_atom(canvas(1.5NaN, 10, []), _), error(type_error(html_canvas_scene, _), context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_bad_opt,
     (catch(html_canvas_atom(canvas(10, 10, [theme(neon)], []), _), error(type_error(html_canvas_scene, _), context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_bad_fps,
     (catch(html_canvas_atom(animation(10, 10, [fps(0)], []), _), error(type_error(html_canvas_scene, _), context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_bad_style,
     (catch(html_canvas_atom(canvas(10, 10, [rect(0, 0, 1, 1, [opacity(2)])]), _), error(type_error(html_canvas_scene, _), context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_bad_svg_view_doc,
     (catch(html_canvas_atom(svg_view(svg(0, 10, [])), _), error(type_error(html_canvas_scene, _), context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_bad_svg_view_term,
     (catch(html_canvas_atom(svg_view(not_svg), _), error(type_error(html_canvas_scene, _), context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_bad_svg_view_cyclic,
     (X = [X], catch(html_canvas_atom(svg_view(svg(10, 10, X)), _), error(resource_error(cyclic_term), context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_bad_svg_view_var,
     (catch(html_canvas_atom(svg_view(svg(10, 10, [_])), _), error(instantiation_error, context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_atom_type,
     (catch(html_canvas_atom(canvas(10, 10, []), 123), error(type_error(atom, 123), context(PI, _)), true), PI == html_canvas_atom/2), true).
test(hc_err_codes_type,
     (catch(html_canvas_codes(canvas(10, 10, []), bad), error(type_error(list, bad), context(PI, _)), true), PI == html_canvas_codes/2), true).
test(hc_err_file_type,
     (catch(html_canvas_file(123, canvas(10, 10, [])), error(type_error(atom, 123), context(PI, _)), true), PI == html_canvas_file/2), true).
test(hc_err_write_var_stream,
     (catch(html_canvas_write(_, canvas(10, 10, [])), error(instantiation_error, context(PI, _)), true), PI == html_canvas_write/2), true).
test(hc_err_write_input_stream,
     (catch(html_canvas_write(user_input, canvas(10, 10, [])), error(permission_error(output, stream, user_input), context(PI, _)), true), PI == html_canvas_write/2), true).
test(hc_err_write_binary_stream,
     (Path = 'tests/tmp/canvas_bin_w.bin',
      setup_call_cleanup(open(Path, write, S, [type(binary)]),
       (catch(html_canvas_write(S, canvas(10, 10, [])), error(permission_error(output, binary_stream, S), context(PI, _)), true),
        PI == html_canvas_write/2),
       close(S))), true).

% レビュー指摘の回帰テスト（H-1, H-4, H-5, M-1〜M-4, M-6, L-2, L-3）。
test(hc_path_empty_list,
     (html_canvas_atom(canvas(10, 10, [path([], [])]), H),
      contains_sub(H, '"d":""'),
      \+ contains_sub(H, '"d":"[]"')), true).

test(hc_svg_view_complex_stream,
     (Doc = svg(100, 80, [
         defs([linear_gradient(g1, '0%', '0%', '100%', '0%', [stop(0, '#000'), stop(1, '#fff', 0.5)])]),
         group([transform([translate(1, 2)])], [
             polyline([0-0, 10-10], []),
             polygon([0-0, 10-0, 5-10], []),
             path([], []),
             path([m(0, 0), a(5, 5, 0, 0, 0, 10, 10), z], []),
             element('custom:node', ['xmlns:custom'('urn:ex')], [text_node('</script>"\\&<>')])
         ])
      ]),
      html_canvas_atom(svg_view(Doc), H),
      contains_sub(H, '\\u003cpolyline points=\\"0,0 10,10\\"/\\u003e'),
      contains_sub(H, '\\u003cpath d=\\"\\"/\\u003e'),
      contains_sub(H, '\\u003ccustom:node xmlns:custom=\\"urn:ex\\"\\u003e'),
      \+ contains_sub(H, '</script>"\\&<>')), true).

test(hc_svg_view_det,
     (setup_call_cleanup(true, html_canvas_atom(svg_view(svg(10, 10, [])), H1), D1 = yes),
      setup_call_cleanup(true, html_canvas_atom(svg_view(svg(10, 10, [id(r)], [])), H2), D2 = yes),
      [D1, D2] == [yes, yes], atom(H1), atom(H2)), true).

test(hc_err_bigint_overflow,
     (Big is 10 ^ 400,
      catch(html_canvas_atom(canvas(Big, 10, []), _), error(type_error(html_canvas_scene, _), context(P1, _)), true),
      catch(html_canvas_atom(canvas(10, 10, [line(0, 0, Big, 0, [])]), _), error(type_error(html_canvas_scene, _), context(P2, _)), true),
      catch(html_canvas_atom(svg_view(svg(Big, 10, [])), _), error(type_error(html_canvas_scene, _), context(P3, _)), true),
      [P1, P2, P3] == [html_canvas_atom/2, html_canvas_atom/2, html_canvas_atom/2]), true).

test(hc_err_codes_bad_elem,
     (catch(html_canvas_codes(canvas(5, 5, []), [a]), error(type_error(integer, a), context(P1, _)), true),
      catch(html_canvas_codes(canvas(5, 5, []), [60, a|_]), error(type_error(integer, a), context(P2, _)), true),
      catch(html_canvas_codes(canvas(5, 5, []), [a|bad]), error(type_error(list, [a|bad]), context(P3, _)), true),
      [P1, P2, P3] == [html_canvas_codes/2, html_canvas_codes/2, html_canvas_codes/2]), true).

test(hc_err_codes_bad_code,
     (catch(html_canvas_codes(canvas(5, 5, []), [-1]), error(representation_error(character_code), context(P1, _)), true),
      catch(html_canvas_codes(canvas(5, 5, []), [0xd800]), error(representation_error(character_code), context(P2, _)), true),
      catch(html_canvas_codes(canvas(5, 5, []), [0x110000]), error(representation_error(character_code), context(P3, _)), true),
      [P1, P2, P3] == [html_canvas_codes/2, html_canvas_codes/2, html_canvas_codes/2]), true).

test(hc_err_write_stream_before_scene,
     (catch(html_canvas_write(123, bad), error(domain_error(stream_or_alias, 123), context(PI, _)), true),
      PI == html_canvas_write/2), true).

test(hc_write_and_file_det,
     (Scene = canvas(20, 20, [path([m(0, 0), a(5, 5, 0, 0, 0, 10, 10)], [])]),
      P1 = 'tests/tmp/canvas_det_w.html', P2 = 'tests/tmp/canvas_det_f.html',
      setup_call_cleanup(open(P1, write, S, [encoding('UTF-8')]),
       setup_call_cleanup(true, html_canvas_write(S, Scene), D1 = yes),
       close(S)),
      setup_call_cleanup(true, html_canvas_file(P2, Scene), D2 = yes),
      [D1, D2] == [yes, yes]), true).

test(hc_js_guards_and_features,
     (html_canvas_atom(svg_view(svg(10, 10, [])), H),
      contains_sub(H, 'clearRect'),
      contains_sub(H, 'svg-grid'),
      contains_sub(H, 'parsererror'),
      contains_sub(H, 'pointercancel'),
      contains_sub(H, 'lostpointercapture'),
      contains_sub(H, 'e.button !== 0 || drag'),
      contains_sub(H, 'e.pointerId === drag.id'),
      contains_sub(H, 'e.ctrlKey || e.metaKey || e.altKey'),
      contains_sub(H, 'st.lineWidth === 0'),
      contains_sub(H, 'baseZoom * 64'),
      contains_sub(H, 'x + step <= x'),
      contains_sub(H, 'stroke === "none"')), true).

test(hc_atom_bound_match_and_fail,
     (Scene = canvas(20, 20, [rect(1, 2, 3, 4, [line_width(0)])]),
      html_canvas_atom(Scene, Expected),
      setup_call_cleanup(true, html_canvas_atom(Scene, Expected), Done = yes),
      Done == yes,
      \+ html_canvas_atom(Scene, 'wrong')), true).

test(hc_err_svg_view_child_bigint,
     (Big is 10 ^ 400,
      catch(html_canvas_atom(svg_view(svg(10, 10, [rect(0, 0, Big, 5, [])])), _),
            error(type_error(html_canvas_scene, _), context(P1, _)), true),
      catch(html_canvas_atom(svg_view(svg(10, 10, [path([m(0, 0), l(Big, 0)], [])])), _),
            error(type_error(html_canvas_scene, _), context(P2, _)), true),
      catch(html_canvas_atom(svg_view(svg(10, 10, [text(0, 0, Big, [])])), _),
            error(type_error(html_canvas_scene, _), context(P3, _)), true),
      [P1, P2, P3] == [html_canvas_atom/2, html_canvas_atom/2, html_canvas_atom/2]), true).

test(hc_err_codes_cyclic,
     (X = [60|X],
      catch(html_canvas_codes(canvas(5, 5, []), X),
            error(type_error(list, _), context(PI, _)), true),
      PI == html_canvas_codes/2), true).
