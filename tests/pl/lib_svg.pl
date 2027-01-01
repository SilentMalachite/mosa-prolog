:- use_module(library(svg)).

write_and_read_file(Path, Doc, Text) :-
    svg_file(Path, Doc),
    setup_call_cleanup(open(Path, read, S, [encoding('UTF-8')]),
                       read_all_chars(S, Cs),
                       close(S)),
    atom_chars(Text, Cs).

read_all_chars(S, Cs) :-
    get_char(S, C),
    (   C == end_of_file
    ->  Cs = []
    ;   Cs = [C|Rest],
        read_all_chars(S, Rest)
    ).

% 最小文書（xmlns と viewBox の自動付与）とカスタム属性。
test(svg_minimal,
     svg_atom(svg(200, 100, []), A),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="200" height="100" viewBox="0 0 200 100"></svg>'])).

test(svg_custom_root_attrs,
     svg_atom(svg(100, 50, [xmlns('urn:example:svg'), viewBox('0 0 10 5'), id(root)], []), A),
     solutions([A = '<svg xmlns="urn:example:svg" width="100" height="50" viewBox="0 0 10 5" id="root"></svg>'])).

% 基本図形要素。
test(svg_rect,
     svg_atom(svg(100, 100, [rect(10, 20, 30, 40, [fill('#fff'), stroke('#000'), 'stroke-width'(2)])]), A),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100" viewBox="0 0 100 100"><rect x="10" y="20" width="30" height="40" fill="#fff" stroke="#000" stroke-width="2"/></svg>'])).

test(svg_circle_ellipse_line,
     svg_atom(svg(100, 100, [
         circle(50, 50, 20, [fill(red)]),
         ellipse(50, 50, 30, 10, []),
         line(0, 0, 100, 100, [stroke(blue)])
     ]), A),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100" viewBox="0 0 100 100"><circle cx="50" cy="50" r="20" fill="red"/><ellipse cx="50" cy="50" rx="30" ry="10"/><line x1="0" y1="0" x2="100" y2="100" stroke="blue"/></svg>'])).

test(svg_poly,
     svg_atom(svg(10, 10, [polyline([0-0, 5-10, 10-0], []), polygon([], [])]), A),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="10" height="10" viewBox="0 0 10 10"><polyline points="0,0 5,10 10,0"/><polygon points=""/></svg>'])).

% path（生文字列と構造化コマンド全種）。
test(svg_path_atom,
     svg_atom(svg(10, 10, [path('M0 0 L10 10 Z', [fill(none)])]), A),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="10" height="10" viewBox="0 0 10 10"><path d="M0 0 L10 10 Z" fill="none"/></svg>'])).

test(svg_path_cmds_all,
     svg_atom(svg(100, 100, [
         path([m(1, 2), mr(3, 4), l(5, 6), lr(7, 8), h(9), hr(1), v(2), vr(3),
               q(1, 2, 3, 4), qr(1, 2, 3, 4), c(1, 2, 3, 4, 5, 6), cr(1, 2, 3, 4, 5, 6),
               a(5, 6, 0, 1, 0, 10, 20), ar(5, 6, 15, 0, 1, 10, 20), z], [])
     ]), A),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100" viewBox="0 0 100 100"><path d="M1 2 m3 4 L5 6 l7 8 H9 h1 V2 v3 Q1 2 3 4 q1 2 3 4 C1 2 3 4 5 6 c1 2 3 4 5 6 A5 6 0 1 0 10 20 a5 6 15 0 1 10 20 Z"/></svg>'])).

% group・defs・gradient・use・title・汎用 element・text_node。
test(svg_defs_grad_use_title,
     svg_atom(svg(100, 100, [
         title('Sample'),
         defs([
             linear_gradient(g1, '0%', '0%', '100%', '0%', [stop(0, '#000'), stop('100%', '#fff', 0.5)]),
             radial_gradient(g2, '50%', '50%', '50%', [stop('0%', red, 1)])
         ]),
         group([transform([translate(10), translate(1, 2), rotate(30), rotate(45, 5, 6),
                           scale(2), scale(2, 3), skew_x(10), skew_y(20), matrix(1, 0, 0, 1, 5, 6)])], [
             use('#g1', 1, 2, [])
         ])
     ]), A),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100" viewBox="0 0 100 100"><title>Sample</title><defs><linearGradient id="g1" x1="0%" y1="0%" x2="100%" y2="0%"><stop offset="0" stop-color="#000"/><stop offset="100%" stop-color="#fff" stop-opacity="0.5"/></linearGradient><radialGradient id="g2" cx="50%" cy="50%" r="50%"><stop offset="0%" stop-color="red" stop-opacity="1"/></radialGradient></defs><g transform="translate(10) translate(1 2) rotate(30) rotate(45 5 6) scale(2) scale(2 3) skewX(10) skewY(20) matrix(1 0 0 1 5 6)"><use href="#g1" x="1" y="2"/></g></svg>'])).

test(svg_element_and_text_node,
     svg_atom(svg(10, 10, [
         element('custom:node', ['xmlns:custom'('urn:example:custom'), id(n1)], [text_node('hi'), element(empty, [], [])]),
         text(1, 2, 42, [])
     ]), A),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="10" height="10" viewBox="0 0 10 10"><custom:node xmlns:custom="urn:example:custom" id="n1">hi<empty/></custom:node><text x="1" y="2">42</text></svg>'])).

% XML 特殊文字エスケープと数値表記。
test(svg_xml_escape,
     svg_atom(svg(10, 10, [text(0, 0, '&<>"''', [title('&<>"''')])]), A),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="10" height="10" viewBox="0 0 10 10"><text x="0" y="0" title="&amp;&lt;&gt;&quot;&#39;">&amp;&lt;&gt;&quot;&#39;</text></svg>'])).

test(svg_numbers_big_and_neg,
     svg_atom(svg(10, 10, [line(-1.5, 0, 18446744073709551617, -2.25, [])]), A),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="10" height="10" viewBox="0 0 10 10"><line x1="-1.5" y1="0" x2="18446744073709551617" y2="-2.25"/></svg>'])).

% svg_codes/2（部分リスト含む）・svg_write/2・svg_file/2。
test(svg_codes_roundtrip,
     (Doc = svg(5, 5, []), svg_atom(Doc, A), atom_codes(A, Cs), svg_codes(Doc, Cs),
      Cs = [C1, C2|_], svg_codes(Doc, [C1, C2|_])), true).

test(svg_write_stream,
     with_output_to(atom(A), (current_output(S), svg_write(S, svg(8, 9, [circle(4, 4, 2, [])])))),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="8" height="9" viewBox="0 0 8 9"><circle cx="4" cy="4" r="2"/></svg>'])).

test(svg_file_roundtrip,
     (Doc = svg(12, 34, [rect(1, 2, 3, 4, [fill(green)])]),
      svg_atom(Doc, Expected),
      write_and_read_file('tests/tmp/svg_test.svg', Doc, Actual),
      Actual == Expected), true).

% 決定性。
test(svg_atom_det,
     (setup_call_cleanup(true, svg_atom(svg(10, 10, [rect(0, 0, 5, 5, [])]), A), Done = yes),
      Done == yes, atom(A)), true).

test(svg_codes_det,
     (setup_call_cleanup(true, svg_codes(svg(10, 10, []), Cs), Done = yes),
      Done == yes, Cs = [0'<|_]), true).

% 部分書き込み防止・不正 Doc でファイルを作らない。
test(svg_write_no_partial,
     with_output_to(atom(A),
      (current_output(S),
       catch(svg_write(S, svg(10, 10, [rect(0, 0, -1, 5, [])])),
             error(type_error(svg_document, _), context(PI, _)), true),
       PI == svg_write/2)),
     solutions([A = ''])).

test(svg_file_no_clobber,
     (Path = 'tests/tmp/svg_no_clobber.svg',
      setup_call_cleanup(open(Path, write, W), write(W, keep), close(W)),
      catch(svg_file(Path, svg(0, 10, [])), error(type_error(svg_document, _), context(PI, _)), true),
      setup_call_cleanup(open(Path, read, R), read_all_chars(R, Cs), close(R)),
      atom_chars(Text, Cs),
      [PI, Text] == [svg_file/2, keep]), true).

% エラーと context(PI, _)。
test(svg_err_unbound,
     (catch(svg_atom(_, _), error(instantiation_error, context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_partial,
     (catch(svg_atom(svg(10, 10, [_]), _), error(instantiation_error, context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_cyclic,
     (X = [X], catch(svg_atom(svg(10, 10, X), _), error(resource_error(cyclic_term), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_width_zero,
     (catch(svg_atom(svg(0, 10, []), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_height_neg,
     (catch(svg_atom(svg(10, -5, []), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_neg_radius,
     (catch(svg_atom(svg(10, 10, [circle(0, 0, -1, [])]), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_inf,
     (catch(svg_atom(svg(1.0Inf, 10, []), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_nan,
     (catch(svg_atom(svg(10, 10, [line(1.5NaN, 0, 1, 1, [])]), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_bad_tag,
     (catch(svg_atom(svg(10, 10, [element('1bad', [], [])]), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_bad_attr_name,
     (catch(svg_atom(svg(10, 10, [rect(0, 0, 1, 1, ['bad attr'(x)])]), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_dup_attr,
     (catch(svg_atom(svg(10, 10, [rect(0, 0, 1, 1, [fill(red), fill(blue)])]), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_root_dup_width,
     (catch(svg_atom(svg(10, 10, [width(20)], []), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_root_dup_height,
     (catch(svg_atom(svg(10, 10, [height(20)], []), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_xml_nul,
     (atom_codes(Bad, [0]), catch(svg_atom(svg(10, 10, [title(Bad)]), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_xml_vt,
     (atom_codes(Bad, [11]), catch(svg_atom(svg(10, 10, [text(0, 0, Bad, [])]), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_arc_flag,
     (catch(svg_atom(svg(10, 10, [path([a(5, 5, 0, 2, 0, 1, 1)], [])]), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_arc_flag_float,
     (catch(svg_atom(svg(10, 10, [path([a(5, 5, 0, 0.0, 1, 1, 1)], [])]), _), error(type_error(svg_document, _), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_atom_type,
     (catch(svg_atom(svg(10, 10, []), 123), error(type_error(atom, 123), context(PI, _)), true), PI == svg_atom/2), true).
test(svg_err_codes_type,
     (catch(svg_codes(svg(10, 10, []), not_list), error(type_error(list, not_list), context(PI, _)), true), PI == svg_codes/2), true).
test(svg_err_codes_cyclic,
     (X = [60|X], catch(svg_codes(svg(10, 10, []), X), error(type_error(list, _), context(PI, _)), true), PI == svg_codes/2), true).
test(svg_err_file_var,
     (catch(svg_file(_, svg(10, 10, [])), error(instantiation_error, context(PI, _)), true), PI == svg_file/2), true).
test(svg_err_file_type,
     (catch(svg_file(123, svg(10, 10, [])), error(type_error(atom, 123), context(PI, _)), true), PI == svg_file/2), true).
test(svg_err_write_var_stream,
     (catch(svg_write(_, svg(10, 10, [])), error(instantiation_error, context(PI, _)), true), PI == svg_write/2), true).
test(svg_err_write_bad_stream,
     (catch(svg_write(123, svg(10, 10, [])), error(domain_error(stream_or_alias, 123), context(PI, _)), true), PI == svg_write/2), true).
test(svg_err_write_input_stream,
     (catch(svg_write(user_input, svg(10, 10, [])), error(permission_error(output, stream, user_input), context(PI, _)), true), PI == svg_write/2), true).
test(svg_err_write_binary_stream,
     (Path = 'tests/tmp/svg_bin_w.bin',
      setup_call_cleanup(open(Path, write, S, [type(binary)]),
       (catch(svg_write(S, svg(10, 10, [])), error(permission_error(output, binary_stream, S), context(PI, _)), true),
        PI == svg_write/2),
       close(S))), true).

% レビュー指摘の回帰テスト（H-1, H-2, H-3, H-5, M-5, M-6, L-3）。
test(svg_path_empty_list,
     svg_atom(svg(10, 10, [path([], [])]), A),
     solutions([A = '<svg xmlns="http://www.w3.org/2000/svg" width="10" height="10" viewBox="0 0 10 10"><path d=""/></svg>'])).

test(svg_err_dup_reserved_attrs,
     (Bad = [
         rect(0, 0, 1, 1, [x(2)]), rect(0, 0, 1, 1, [y(2)]),
         rect(0, 0, 1, 1, [width(2)]), rect(0, 0, 1, 1, [height(2)]),
         circle(0, 0, 1, [cx(2)]), circle(0, 0, 1, [cy(2)]), circle(0, 0, 1, [r(2)]),
         ellipse(0, 0, 1, 1, [cx(2)]), ellipse(0, 0, 1, 1, [cy(2)]),
         ellipse(0, 0, 1, 1, [rx(2)]), ellipse(0, 0, 1, 1, [ry(2)]),
         line(0, 0, 1, 1, [x1(2)]), line(0, 0, 1, 1, [y1(2)]),
         line(0, 0, 1, 1, [x2(2)]), line(0, 0, 1, 1, [y2(2)]),
         polyline([], [points('0,0')]), polygon([], [points('0,0')]),
         path([], [d('M0 0')]),
         text(0, 0, hi, [x(2)]), text(0, 0, hi, [y(2)]),
         use('#g', 0, 0, [href('#h')]), use('#g', 0, 0, [x(2)]), use('#g', 0, 0, [y(2)])
      ],
      forall_bad_svg(Bad)), true).

forall_bad_svg([]).
forall_bad_svg([E|Rest]) :-
    catch((svg_atom(svg(10, 10, [E]), _), fail),
          error(type_error(svg_document, _), context(svg_atom/2, _)),
          true),
    forall_bad_svg(Rest).

test(svg_err_bad_qname,
     forall_bad_svg([
         element('a:b:c', [], []), element('trailing:', [], []),
         element('a:1', [], []), element(':lead', [], []),
         element(ok, ['a:b:c'(1)], []), element(ok, ['trailing:'(1)], []),
         element(ok, ['a:1'(1)], []), element(ok, [':lead'(1)], []),
         element(ok, ['a:-b'(1)], [])
     ]), true).

test(svg_radial_grad_zero_and_neg_r,
     (svg_atom(svg(10, 10, [defs([radial_gradient(g0, 0, 0, 0, [stop(0, red)])])]), A),
      sub_atom(A, _, _, _, 'r="0"'),
      catch(svg_atom(svg(10, 10, [defs([radial_gradient(gn, 0, 0, -5, [])])]), _),
            error(type_error(svg_document, _), context(PI, _)), true),
      PI == svg_atom/2), true).

test(svg_err_codes_bad_elem,
     (catch(svg_codes(svg(5, 5, []), [a]), error(type_error(integer, a), context(P1, _)), true),
      catch(svg_codes(svg(5, 5, []), [60, a|_]), error(type_error(integer, a), context(P2, _)), true),
      catch(svg_codes(svg(5, 5, []), [a|bad]), error(type_error(list, [a|bad]), context(P3, _)), true),
      [P1, P2, P3] == [svg_codes/2, svg_codes/2, svg_codes/2]), true).

test(svg_err_codes_bad_code,
     (catch(svg_codes(svg(5, 5, []), [-1]), error(representation_error(character_code), context(P1, _)), true),
      catch(svg_codes(svg(5, 5, []), [0xd800]), error(representation_error(character_code), context(P2, _)), true),
      catch(svg_codes(svg(5, 5, []), [0x110000]), error(representation_error(character_code), context(P3, _)), true),
      [P1, P2, P3] == [svg_codes/2, svg_codes/2, svg_codes/2]), true).

test(svg_err_write_stream_before_doc,
     (catch(svg_write(123, bad), error(domain_error(stream_or_alias, 123), context(PI, _)), true),
      PI == svg_write/2), true).

test(svg_write_and_file_det,
     (Doc = svg(10, 10, [path([m(0, 0), a(5, 5, 0, 0, 0, 10, 10)], [])]),
      P1 = 'tests/tmp/svg_det_w.svg', P2 = 'tests/tmp/svg_det_f.svg',
      setup_call_cleanup(open(P1, write, S, [encoding('UTF-8')]),
       setup_call_cleanup(true, svg_write(S, Doc), D1 = yes),
       close(S)),
      setup_call_cleanup(true, svg_file(P2, Doc), D2 = yes),
      [D1, D2] == [yes, yes]), true).

test(svg_arc_flag_det,
     (setup_call_cleanup(true,
       svg_atom(svg(10, 10, [path([a(5, 5, 0, 0, 0, 10, 10)], [])]), A),
       Done = yes),
      Done == yes, atom(A)), true).

test(svg_atom_bound_match_and_fail,
     (Doc = svg(10, 10, [rect(1, 2, 3, 4, [])]),
      svg_atom(Doc, Expected),
      setup_call_cleanup(true, svg_atom(Doc, Expected), Done = yes),
      Done == yes,
      \+ svg_atom(Doc, 'wrong')), true).

test(svg_err_non_ascii_qname,
     forall_bad_svg([
         element('図形', [], []),
         element(ok, ['名前'(a)], [])
     ]), true).
