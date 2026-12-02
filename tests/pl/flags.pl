test(flag_bounded, current_prolog_flag(bounded, false), true).
test(flag_rounding, current_prolog_flag(integer_rounding_function, toward_zero), true).
test(flag_max_integer, current_prolog_flag(max_integer, 9223372036854775807), true).
test(flag_min_integer, (current_prolog_flag(min_integer, X), Y is -9223372036854775807 - 1, X =:= Y), true).
test(flag_max_arity, current_prolog_flag(max_arity, 1024), true).
test(flag_double_quotes, current_prolog_flag(double_quotes, codes), true).
test(flag_unknown, current_prolog_flag(unknown, error), true).
test(flag_encoding, current_prolog_flag(encoding, 'UTF-8'), true).
test(flag_encoding_set_upper, set_prolog_flag(encoding, 'UTF-8'), error(permission_error(modify, flag, encoding))).
test(flag_encoding_set_plain, set_prolog_flag(encoding, utf8), error(permission_error(modify, flag, encoding))).
test(flag_encoding_set_dash, set_prolog_flag(encoding, 'utf-8'), error(permission_error(modify, flag, encoding))).
test(flag_encoding_set_latin1, set_prolog_flag(encoding, latin1), error(domain_error(flag_value, encoding+latin1))).
test(flag_encoding_set_int, set_prolog_flag(encoding, 1), error(domain_error(flag_value, encoding+1))).
test(flag_ja_punct, current_prolog_flag(japanese_punctuation, false), true).
test(flag_float_overflow, current_prolog_flag(float_overflow, error), true).
test(flag_float_zero_div, current_prolog_flag(float_zero_div, error), true).
test(flag_float_undefined, current_prolog_flag(float_undefined, error), true).
test(flag_debug, current_prolog_flag(debug, off), true).
test(flag_debug_on, (set_prolog_flag(debug, on), current_prolog_flag(debug, on), set_prolog_flag(debug, off), current_prolog_flag(debug, off)), true).
test(flag_debug_bad, set_prolog_flag(debug, drop), error(domain_error(flag_value, debug+drop))).
test(unknown_fail, (set_prolog_flag(unknown, fail), no_such_pred_phase3), fail).
test(unknown_restored, (set_prolog_flag(unknown, error), no_such_pred_phase3), error(existence_error(procedure, no_such_pred_phase3/0))).
test(flag_bounded_value, set_prolog_flag(bounded, foo), error(domain_error(flag_value, bounded+foo))).
test(flag_bounded_same, set_prolog_flag(bounded, true), error(permission_error(modify, flag, bounded))).
% レビュー L4。down は integer_rounding_function の取りうる値なので、領域の誤りではなく変更の誤り（7.11.1.4、8.17.1.3）。
test(l4_rounding_down, set_prolog_flag(integer_rounding_function, down), error(permission_error(modify, flag, integer_rounding_function))).
test(l4_rounding_same, set_prolog_flag(integer_rounding_function, toward_zero), error(permission_error(modify, flag, integer_rounding_function))).
test(l4_rounding_bad, set_prolog_flag(integer_rounding_function, up), error(domain_error(flag_value, integer_rounding_function+up))).
test(l4_rounding_not_down, current_prolog_flag(integer_rounding_function, down), fail).
test(flag_max_arity_modify, set_prolog_flag(max_arity, 40), error(permission_error(modify, flag, max_arity))).
test(flag_max_arity_atom, set_prolog_flag(max_arity, foo), error(domain_error(flag_value, max_arity+foo))).
test(flag_quotes_bad, set_prolog_flag(double_quotes, foo), error(domain_error(flag_value, double_quotes+foo))).
test(flag_ja_punct_set, (set_prolog_flag(japanese_punctuation, true), current_prolog_flag(japanese_punctuation, V), set_prolog_flag(japanese_punctuation, false)), solutions([V = true])).

% iso-notes「Section 3 Flags dialect and version_data」の決定 B。どちらも変えられない処理系定義の旗。
test(flag_dialect, current_prolog_flag(dialect, mosa), true).
test(flag_version_data, current_prolog_flag(version_data, mosa(0, 5, 2, [])), true).
test(flag_dialect_listed, (current_prolog_flag(F, mosa), F == dialect), true).
test(flag_dialect_modify, set_prolog_flag(dialect, swi), error(permission_error(modify, flag, dialect))).
test(flag_dialect_value, set_prolog_flag(dialect, 1), error(domain_error(flag_value, dialect+1))).
test(flag_version_data_modify, set_prolog_flag(version_data, mosa(9, 9, 9, [])), error(permission_error(modify, flag, version_data))).
test(flag_version_data_value, set_prolog_flag(version_data, x), error(domain_error(flag_value, version_data+x))).

% SPEC 第3節 7 の旗 version。値は Major*10000 + Minor*100 + Patch の整数で、変えられない（持ち主の決定 A、2026-10-28）。
test(flag_version, current_prolog_flag(version, 502), true).
test(flag_version_listed, (current_prolog_flag(F, 502), F == version), true).
test(flag_version_modify, set_prolog_flag(version, 2), error(permission_error(modify, flag, version))).
test(flag_version_value, set_prolog_flag(version, x), error(domain_error(flag_value, version+x))).
% iso-notes「Section 3 Flag iso」の決定（持ち主の決定 A、2026-10-25）。既定 true で変えられない。
test(flag_iso, current_prolog_flag(iso, true), true).
test(flag_iso_listed, (current_prolog_flag(F, true), F == iso), true).
test(flag_iso_modify, set_prolog_flag(iso, false), error(permission_error(modify, flag, iso))).
test(flag_iso_same, set_prolog_flag(iso, true), error(permission_error(modify, flag, iso))).
test(flag_iso_value, set_prolog_flag(iso, foo), error(domain_error(flag_value, iso+foo))).
% 旗 message_language（ADR 0007）。既定は LANG で決まるので、値は ja か en のどちらか。
test(ml_current, (current_prolog_flag(message_language, V), (V == ja ; V == en)), true).
test(ml_set, (current_prolog_flag(message_language, Old), set_prolog_flag(message_language, en), current_prolog_flag(message_language, V), set_prolog_flag(message_language, Old)), solutions([V = en])).
test(ml_values, set_prolog_flag(message_language, fr), error(domain_error(flag_value, message_language+fr))).
% レビュー M-10（7.11.2.5）。ゴールの指令と include したテキストで変えた double_quotes を、次の節から読み手が使う。
test(m10_goal_quotes, (consult('tests/pl/fixtures/m10_goal_quotes.pl'), m10_goal_quotes(X), X == abc, current_prolog_flag(double_quotes, codes)), true).
test(m10_include_quotes, (consult('tests/pl/fixtures/m10_include_quotes.pl'), m10_include_quotes(X), X == abc, current_prolog_flag(double_quotes, codes)), true).
% レビュー M-11（ADR 0017）。失敗した読み込みは trace_gc と message_language も読む前の値へ戻す。unknown は前から戻る。
test(m11_rollback, (current_prolog_flag(message_language, L0), set_prolog_flag(message_language, ja), (catch(consult('tests/pl/fixtures/m11_flags.pl'), _, true) -> true ; true), current_prolog_flag(trace_gc, G), current_prolog_flag(message_language, L), current_prolog_flag(unknown, U), set_prolog_flag(message_language, L0), set_prolog_flag(trace_gc, false), set_prolog_flag(unknown, error), G == false, L == ja, U == error), true).
