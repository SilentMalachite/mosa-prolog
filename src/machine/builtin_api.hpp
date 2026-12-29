#pragma once

// 組込述語の入口（builtin_dispatch.cpp のハンドラ表から呼ぶ builtin_* / run_* と、やり直しの redo_*）と、
// 組込が共に使う誤りの項・リスト・字面の手助け。internal.hpp の末尾から読む（Impl と Goal の定義が要る）。
// builtin_* および単機能直結の run_*（run_phrase / run_subsumes_term / run_dcg_translate 等）は
// 名前検査を省略しており、builtin_dispatch.cpp の事前 intern 済みテーブル経由でのみ呼び出す。

#include "../core/utf8.hpp"
#include "internal.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mosa {

[[nodiscard]] Cell formal_instantiation(Impl& machine);
[[nodiscard]] Cell formal_uninstantiation(Impl& machine, Cell culprit);
[[nodiscard]] Cell formal_type(Impl& machine, std::string_view type, Cell culprit);
[[nodiscard]] Cell formal_domain(Impl& machine, std::string_view domain, Cell culprit);
[[nodiscard]] Cell formal_existence(Impl& machine, std::string_view kind, Cell culprit);
// existence_error(Kind, Where, Culprit)。SWI-Prolog の sort/4 が引数の無い要素に使う 3 引数の形。
[[nodiscard]] Cell formal_existence_at(Impl& machine, std::string_view kind, Cell where, Cell culprit);
[[nodiscard]] Cell formal_evaluation(Impl& machine, std::string_view which);
[[nodiscard]] Cell formal_representation(Impl& machine, std::string_view which);
[[nodiscard]] Cell formal_resource(Impl& machine, std::string_view which);
[[nodiscard]] Cell formal_syntax(Impl& machine, Cell detail);
[[nodiscard]] Cell formal_system(Impl& machine);
[[nodiscard]] bool builtin_var(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_nonvar(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_atom(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_integer(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_float(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_atomic(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_compound(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_number(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_callable(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_ground(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_acyclic_term(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_is_list(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_unify_occurs(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_term_lt(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_term_le(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_term_eq(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_term_ge(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_term_gt(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_term_ne(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_compare(Impl& machine, const Goal& goal);
// setof/3 は @</2 と同じ標準順序を使う。アルゴリズムは order.cpp に一つ。
[[nodiscard]] int compare_cells(const Impl& machine, Cell left, Cell right);
[[nodiscard]] bool builtin_functor(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_arg(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_univ(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_copy_term(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_term_variables(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_numbervars(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_call(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_not(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_once(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_repeat(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_forall(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_if(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_halt(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_dollar_once(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_dollar_not(Impl& machine, const Goal& goal);
[[nodiscard]] bool run_phrase(Impl& machine, const Goal& goal);
[[nodiscard]] bool run_subsumes_term(Impl& machine, const Goal& goal);
[[nodiscard]] bool run_dcg_translate(Impl& machine, const Goal& goal);
// term_variables/2 と同じ並びの未束縛変数。subsumes_term/2 が単一化の前後で比べる。
[[nodiscard]] std::vector<Cell> term_variable_cells(const Impl& machine, Cell term);
[[nodiscard]] bool builtin_qualify(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_is(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_arith_eq(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_arith_ne(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_arith_lt(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_arith_le(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_arith_gt(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_arith_ge(Impl& machine, const Goal& goal);
// eval_int_expression の値。int64 に収まらない値（Big）は big_sign に符号（1 か -1）を置き、value は 0 のまま。
struct EvalInt {
  std::int64_t value = 0;
  int big_sign = 0;
};
// 式を is/2 と同じく評価する。値が整数でなければ SWI-Prolog の PL_eval_expression_to_int64_ex と同じく
// type_error(integer_expression, 元の式)。誤りを投げたら nullopt（tab/1,2）。
[[nodiscard]] std::optional<EvalInt> eval_int_expression(Impl& machine, const Goal& goal, Cell cell);
struct CodeText {
  std::string bytes;
  std::vector<char32_t> codes;
  std::vector<std::size_t> cuts;
  [[nodiscard]] std::size_t size() const { return codes.size(); }
  [[nodiscard]] std::string_view slice(std::size_t from, std::size_t count) const {
    return std::string_view{bytes}.substr(cuts[from], cuts[from + count] - cuts[from]);
  }
};

enum class ListShape { Variable, Proper, Partial, Bad };

struct WalkedList {
  ListShape shape = ListShape::Bad;
  std::vector<Cell> items;
  // Partial のときだけ、末尾の未束縛の変数。
  Cell tail{};
};

[[nodiscard]] CodeText decode_codes(std::string_view text);
[[nodiscard]] WalkedList walk_list(const Impl& machine, Cell list);
[[nodiscard]] Cell list_from_cells(Impl& machine, const std::vector<Cell>& items);
[[nodiscard]] bool one_char_atom(const Impl& machine, Cell cell, char32_t& code);
[[nodiscard]] bool scalar_code(std::int64_t code);
// 整数のセル（Int、IntBox か Big）が負か。Big は int64 の外なので、符号だけで範囲の外のどちら側かが決まる（ADR 0025 の
// 正規形）。整数でないセルを渡さない（integer_value が止まる）。範囲の検査を Big と int64 で 1 つの式にするために置く。
[[nodiscard]] bool integer_negative(const Impl& machine, Cell cell);
// セルが Unicode のスカラー値の int64 か。Big はどの符号でも範囲の外なので、範囲の外の int64 と同じく偽。
[[nodiscard]] bool code_point_cell(const Impl& machine, Cell cell);
// '$stream'(N) の N（Int、IntBox か Big）が指す流れの番号。負、流れの数以上、Big なら nullopt（existence_error）。
[[nodiscard]] std::optional<std::size_t> stream_number(const Impl& machine, Cell number);
// halt/1 の終了状態（8.17.4、iso-notes「8.17.4 halt/1」の決定 A）。code は束縛済み。整数でなければ type_error(integer)、
// C++ の int の外なら正で representation_error(max_integer)、負で representation_error(min_integer) の Formal。
[[nodiscard]] std::optional<Cell> halt_code_problem(Impl& machine, Cell code, int& status);
[[nodiscard]] bool builtin_atom_length(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_atom_concat(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_sub_atom(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_atom_chars(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_atom_codes(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_char_code(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_number_chars(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_number_codes(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_atom_number(Impl& machine, const Goal& goal);
[[nodiscard]] bool redo_atoms(Impl& machine);
[[nodiscard]] bool run_flags(Impl& machine, const Goal& goal);
[[nodiscard]] bool run_statistics(Impl& machine, const Goal& goal);
// trace/0、notrace/0、debug/0、nodebug/0、spy/1、nospy/1、nospyall/0、leash/1、debugging/0（debugger_pred.cpp、ADR 0028）。
[[nodiscard]] bool run_debugger(Impl& machine, const Goal& goal);
// デバッグを入り切りして進み方を決める。trace/0、debug/0、nodebug/0、notrace/0 と旗 debug が同じ働きを共有する。
void set_debug(Impl& machine, bool on, DebugMode mode);
// スパイポイントの組に述語があるか。leap が箱を作るかを決める。
[[nodiscard]] bool spied(const Impl& machine, std::uint32_t module, std::uint32_t name, std::uint16_t arity);
// 文脈 context からの呼び出しにスパイポイントがあるか。spy/1 と同じく、組込は system、定義があれば定義したモジュール、
// 無ければ context の鍵で引く。leap の箱とポートが使う。
[[nodiscard]] bool spied_call(Impl& machine, std::uint32_t context, std::uint32_t name, std::uint16_t arity);
// 同じ名前と引数の数のスパイポイントがあるか、context から name/arity が as の別名として見えるか。述語を引き当てない。
// leap が spied_call の前に安く外すために使う。
[[nodiscard]] bool spied_name(const Impl& machine, std::uint32_t context, std::uint32_t name, std::uint16_t arity);
// as の別名の取り込みの後、置いた鍵が今指す述語の名前を引き直して SpyKey::via に置く（レビュー RV-I04）。
void respell_spies(Impl& machine);
// 失敗した読み込みの中で別モジュールへ書き換えられた事前スパイポイントの組（BUG-12B）。
struct RetargetedSpy {
  SpyKey old;
  SpyKey target;
};
// モジュール表と述語表を戻す前に、ロード前からあった鍵が別の鍵へ書き換えられた組を集める。
[[nodiscard]] std::vector<RetargetedSpy> collect_retargeted_spies(
    const Impl& machine, const std::vector<SpyKey>& saved_spies, const std::vector<Module>& saved_modules);
// 巻き戻し後に元の鍵が書き換え先を指さなくなっていれば（消滅モジュール・一時取り込みの取消し）、元の鍵を戻す。
void restore_retargeted_spies(Impl& machine, const std::vector<RetargetedSpy>& retargeted);
// スパイポイントを 1 つ置く（on）か外す。変わったときだけ真。spy/1、nospy/1 と、コマンドの + と - が使う。
[[nodiscard]] bool set_spy(Impl& machine, const SpyKey& key, bool on);
// ポートのコマンドの + と -。文脈 context から見た name/arity に、spy/1 と nospy/1 の Name/Arity と同じ引き当てで
// スパイポイントを置くか外し、同じ文面の知らせの行（改行付き）を返す。外す物が無ければ空。
[[nodiscard]] std::string spy_command(Impl& machine, std::uint32_t context, std::uint32_t name, std::uint16_t arity,
                                      bool on);
[[nodiscard]] bool redo_flag_gen(Impl& machine);
[[nodiscard]] bool run_database(Impl& machine, const Goal& goal);
[[nodiscard]] bool run_module_prop(Impl& machine, const Goal& goal);
// 候補を (T = C1 ; T = C2 ; ...) にして走らせる（module_prop.cpp）。候補が無ければ失敗する。性質を列挙する組込が
// 選択点と束縛の戻しを選言に任せるため、1 か所に置く。
void offer_choices(Impl& machine, const Goal& goal, Cell target, const std::vector<Cell>& choices);
// strip_module/3、context_module/1、module_property/2、import/1（module_goal.cpp）。
[[nodiscard]] bool run_module_goal(Impl& machine, const Goal& goal);
[[nodiscard]] bool run_solutions(Impl& machine, const Goal& goal);
// ヒープの外に写した項の C++ での大きさ（バイト）。findall の答えと nb_setval/2 の値が Heap::held に数える。
[[nodiscard]] std::size_t footprint(const ExportedTerm& term);
[[nodiscard]] bool run_global_vars(Impl& machine, const Goal& goal);
// setup_call_cleanup/3 と内部の '$call_cleanup'/2（ADR 0016、定義は cleanup.cpp）。
[[nodiscard]] bool run_cleanup(Impl& machine, const Goal& goal);
// Ctrl::CleanupExit。stack[index] が一番上なら切って後始末を積み、cont へ進む。
void exit_cleanup(Impl& machine, std::size_t index, std::uint64_t cont);
// 積んだ後始末を、今の ip（失敗していれば fail、例外が待っていれば throw(Ball)）の前の枠にする。
void settle_cleanups(Impl& machine);
// propagate_throw が Pick::CallCleanup に着いた。水位まで戻し、例外を捨てる形の後始末の後で ball を投げ直す。
void throw_through_cleanup(Impl& machine, const Entry& entry, const ExportedTerm& ball);
// stack[floor] から上に Pick::CallCleanup があれば、そこまで切って後始末を動かす。無ければ何もせず Success。
[[nodiscard]] bool has_cleanup_entries(const Impl& machine, std::size_t floor);
[[nodiscard]] Stop close_cleanups(Impl& machine, std::size_t floor);
// デバッガの a（ADR 0028 の改訂）。run_loop が止まる前に、この実行の床より上の後始末をポート無しで動かす。
void run_abort_cleanups(Impl& machine);
// 答えの後で問い合わせを切る close_cleanups(machine, 0)。C++ の例外で抜けたら drop_run してから投げ直す。
[[nodiscard]] Stop close_query(Impl& machine);
// 問い合わせ 1 つ分の実行状態（スタック、トレイル、ヒープ、束縛、積んだ後始末）を戻さずに捨てる（engine.cpp）。
void drop_run(Impl& machine);
// Ctrl::Collect の枠に着いた解を、stack[entry] の収集に記録して失敗する（ADR 0013）。
void collect_step(Impl& machine, std::size_t entry);
// backtrack が一番上の Pick::Collect に戻ったとき。状態は戻してある。Entry を外して答えを束ねる。
void finish_collect(Impl& machine);
void init_streams(Impl& machine);
// 開いている書き込みのファイルを、閉じずに今の中身で書き出す。halt と Machine の終わりで呼ぶ（レビュー M5）。
void flush_open_files(Impl& machine);
[[nodiscard]] bool run_streams(Impl& machine, const Goal& goal);
void run_current_input(Impl& machine, const Goal& goal);
void run_current_output(Impl& machine, const Goal& goal);
void run_set_input(Impl& machine, const Goal& goal);
void run_set_output(Impl& machine, const Goal& goal);
void run_set_position(Impl& machine, const Goal& goal);
void run_at_end(Impl& machine, const Goal& goal);
void run_stream_property(Impl& machine, const Goal& goal);
[[nodiscard]] bool redo_stream_prop(Impl& machine);
[[nodiscard]] bool run_char_io(Impl& machine, const Goal& goal);
[[nodiscard]] bool run_byte_io(Impl& machine, const Goal& goal);
[[nodiscard]] bool run_read(Impl& machine, const Goal& goal);
[[nodiscard]] bool run_write(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_with_output_to(Impl& machine, const Goal& goal);
// 最初の解で選択点を切り、後始末を済ませてから出力を束縛する。
void finish_capture(Impl& machine, std::size_t index, std::uint64_t cont);
// 失敗・例外を含めて、出力を差し替えた順と逆順に戻す。
void restore_capture(Impl& machine, const Entry& entry) noexcept;
void unwind_captures(Impl& machine) noexcept;
[[nodiscard]] bool builtin_term_to_atom(Impl& machine, const Goal& goal);
[[nodiscard]] bool run_operators(Impl& machine, const Goal& goal);
[[nodiscard]] bool redo_current_op(Impl& machine);
// 指定子のアトムの名前（operators.cpp）。current_op/3 と module_property/2 の op(P, T, N) が同じ名前を書く。
[[nodiscard]] std::string_view specifier_name(Specifier specifier);
[[nodiscard]] bool redo_current_char_conversion(Impl& machine);
[[nodiscard]] bool builtin_length(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_sort(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_sort4(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_keysort(Impl& machine, const Goal& goal);
[[nodiscard]] bool redo_length_gen(Impl& machine);
[[nodiscard]] bool builtin_format_float(Impl& machine, const Goal& goal);
[[nodiscard]] bool run_format_support(Impl& machine, const Goal& goal);
// put_char/2 と同じ検査で、流れの項か別名 term を出力の流れの番号にする（chars.cpp）。誤りを投げたら真。
[[nodiscard]] bool select_output_stream(Impl& machine, const Goal& goal, Cell term, std::size_t& index);
[[nodiscard]] bool builtin_upcase_atom(Impl& machine, const Goal& goal);
[[nodiscard]] bool builtin_char_width(Impl& machine, const Goal& goal);
int apply_char_conv_directive(Impl& machine, Cell directive);
[[nodiscard]] bool redo_retract(Impl& machine);
[[nodiscard]] bool redo_clause_scan(Impl& machine);
[[nodiscard]] bool redo_pred_gen(Impl& machine);

}  // namespace mosa
