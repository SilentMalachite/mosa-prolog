// ADR 0009 の差し替え。手書きの生成関数（native_units.cpp）を install_unit で登録した機械と、
// 登録しない機械（load_program だけ）で同じ問い合わせが同じ答えを返すことを確かめる。
// 生成関数が走ったかは Hits で別に数える（答えが同じでも、外れていれば数が増えない）。
// Review Focus 2 は native_reconsult_replaces と native_assert_static、3 は fingerprint_mismatch_falls_back、
// 5（同梱ライブラリの一覧。計画 Task 10）は check_bundled_library。一時ファイルは tests/tmp/native1。

#include "harness.hpp"
#include "native_units.hpp"

#include "machine/internal.hpp"
#include "mosa/bigint.hpp"
#include "mosa/path_text.hpp"
#include "mosa/writer.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using mosa::Machine;
using mosa::rt::NativeEntry;
using mosa_test::check;
using native_units::hits;

// 翻訳器の見え方の原文から指紋を出す。Task 4 の翻訳器も同じ clause_fingerprint を呼ぶ。
std::uint64_t fingerprint_of(std::string_view view, std::string_view name, std::uint16_t arity) {
  auto scratch = Machine::create();
  if (!scratch->load_program(view).ok) return 0;
  auto& impl = mosa::engine_impl(*scratch);
  const auto* predicate = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern(name), arity});
  return predicate == nullptr ? 0 : mosa::clause_fingerprint(impl.atoms, *predicate);
}

NativeEntry entry_of(std::string_view view, std::string_view name, std::uint16_t arity, mosa::rt::NativeProc proc) {
  return NativeEntry{"user", name, arity, fingerprint_of(view, name, arity), proc};
}

// 添字は native_units.cpp の kCutcEntry などと同じ順。
std::vector<NativeEntry> list_entries() {
  const auto view = native_units::kListSource;
  return {entry_of(view, "app", 3, &native_units::app_3), entry_of(view, "nrev", 2, &native_units::nrev_2),
          entry_of(view, "chk", 1, &native_units::chk_1), entry_of(view, "cutc", 1, &native_units::cutc_1)};
}

std::unique_ptr<Machine> native_list_machine() {
  static const std::vector<NativeEntry> entries = list_entries();
  auto machine = Machine::create();
  const mosa::rt::NativeUnit unit{"native_list", native_units::kListSource, &native_units::list_tag(), entries,
                                  native_units::list_atoms(), native_units::list_calls()};
  check(mosa::rt::install_unit(*machine, unit), "install_unit list");
  return machine;
}

std::unique_ptr<Machine> interp_machine(std::string_view source) {
  auto machine = Machine::create();
  check(machine->load_program(source).ok, "load_program");
  return machine;
}

// 全解を「;」でつなぐ。最後は残りが無ければ「.」、尽きて失敗なら「false」、例外なら throw(Ball)。
std::string answers(Machine& machine, std::string_view goal) {
  std::string out;
  auto stop = machine.query(goal);
  for (int count = 0; count < 20; ++count) {
    if (stop.kind == mosa::StopKind::Exception) {
      return out + "throw(" + mosa::write_term(machine.heap(), machine.operators(), stop.exception, {}, {}) + ")";
    }
    if (stop.kind != mosa::StopKind::Success) return out + "false";
    out += mosa::format_answer(machine, stop);
    if (!stop.more) return out + ".";
    out += " ; ";
    stop = machine.next();
  }
  return out + "...";
}

// 同じ問い合わせを両方の機械で流し、答えが expected と一致すること。
void same_answers(Machine& native, Machine& interp, std::string_view goal, std::string_view expected) {
  const auto got = answers(native, goal);
  const auto want = answers(interp, goal);
  check(got == want, std::string{"native == interp: "} + std::string{goal} + " => " + got + " / " + want);
  check(want == expected, std::string{"interp: "} + std::string{goal} + " => " + want);
}

void check_app_solutions(Machine& native, Machine& interp) {
  const auto before = hits().app;
  same_answers(native, interp, "app(X, Y, [1,2]).",
               "X = [], Y = [1,2] ; X = [1], Y = [2] ; X = [1,2], Y = [] ; false");
  check(hits().app > before, "app/3 ran natively");
  same_answers(native, interp, "app([1], [2], L).", "L = [1,2].");
  same_answers(native, interp, "once(app(X, _, [1,2])).", "X = [].");
  same_answers(native, interp, "findall(X-Y, app(X, Y, [a]), L).", "X = X, Y = Y, L = [[]-[a],[a]-[]].");
  same_answers(native, interp, "app(X, [c], [a,b,c]).", "X = [a,b] ; false");
  same_answers(native, interp, "app([a|T], Y, [b]).", "false");
}

// 変数の向き。両方が未束縛なら、翻訳でもインタプリタでも新しい変数を古い変数へ束縛する（レビュー L-06）。W は X と Y の
// 間に作った変数なので、代表の X は W より古い。前は節の側（X）が Y を指し、代表の Y が W より新しかった（O = gt）。
// 2 つ目は節の新しい変数が問い合わせの Y を指すので、Z の尾も Y と書く（前は _G1）。
void check_bind_direction(Machine& native, Machine& interp) {
  same_answers(native, interp, "g(X, W, Y) = g(X, W, Y), app([X], [], [Y]), (X @< W -> O = lt ; O = gt).",
               "X = Y, W = W, O = lt.");
  same_answers(native, interp, "g(X, W, Y) = g(X, W, Y), app([Y], [], [X]), (X @< W -> O = lt ; O = gt).",
               "X = Y, W = W, O = lt.");
  same_answers(native, interp, "app(X, Y, Z), X = [E], !, (Y @< E -> O = lt ; O = gt).",
               "X = [E], Y = Y, Z = [E|Y], O = lt.");
}

void check_nrev_and_cut(Machine& native, Machine& interp) {
  const auto before = hits().nrev;
  same_answers(native, interp, "nrev([1,2,3], R).", "R = [3,2,1].");
  same_answers(native, interp, "once(nrev(P, [a,b,c])).", "P = [c,b,a].");
  check(hits().nrev > before, "nrev/2 ran natively");
  const auto cut_before = hits().cutc;
  same_answers(native, interp, "findall(X, cutc(X), L).", "X = X, L = [first,second].");
  same_answers(native, interp, "cutc(first).", "true ; false");
  same_answers(native, interp, "cutc(third).", "false");
  same_answers(native, interp, "cutc(second).", "true.");
  same_answers(native, interp, "findall(X, (cutc(X), X \\== first), L).", "X = X, L = [second].");
  check(hits().cutc > cut_before, "cutc/1 ran natively");
}

void check_body_exception(Machine& native, Machine& interp) {
  const auto before = hits().chk;
  same_answers(native, interp, "catch(chk(X), error(E, _), true).", "X = X, E = type_error(atom,[a]).");
  same_answers(native, interp, "catch((chk(X), fail ; X = none), error(E, _), true).",
               "X = X, E = type_error(atom,[a]).");
  same_answers(native, interp, "catch(chk(_), error(_, _), true), app(X, [b], [a, b]).", "X = [a] ; false");
  // 捕まえない例外は問い合わせの外まで届く。Context は比べず、Formal だけを見る。
  const auto uncaught = answers(native, "chk(X).");
  check(uncaught == answers(interp, "chk(X)."), "uncaught: native == interp");
  check(uncaught.starts_with("throw(error(type_error(atom,[a]),"), "uncaught formal: " + uncaught);
  check(hits().chk > before, "chk/1 ran natively");
}

void check_assert_static(Machine& native, Machine& interp) {
  same_answers(native, interp, "catch(assertz(app(x, y, z)), error(E, _), true).",
               "E = permission_error(modify,static_procedure,app/3).");
  same_answers(native, interp, "catch(retract(app(_, _, _)), error(E, _), true).",
               "E = permission_error(modify,static_procedure,app/3).");
  same_answers(native, interp, "catch(abolish(app/3), error(E, _), true).",
               "E = permission_error(modify,static_procedure,app/3).");
  same_answers(native, interp, "predicate_property(app(_, _, _), static).", "true ; false");
  same_answers(native, interp, "predicate_property(app(_, _, _), dynamic).", "false");
  same_answers(native, interp, "predicate_property(app(_, _, _), number_of_clauses(N)).", "N = 2.");
  const auto before = hits().app;
  same_answers(native, interp, "app([1], [2], L).", "L = [1,2].");
  check(hits().app > before, "native_assert_static: app/3 stays native after the refused writes");
}

bool write_text(const std::filesystem::path& path, std::string_view text) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << text;
  return static_cast<bool>(output);
}

std::string prolog_path(const std::filesystem::path& path) {
  std::string out = "'";
  for (char unit : mosa::utf8_from_path(path)) {
    if (unit == '\'') out += "''";
    else if (unit == '\\') out += "\\\\";
    else out.push_back(unit);
  }
  out.push_back('\'');
  return out;
}

// 別のファイルの consult/1 が app/3 を定義し直す。生成関数は外れ、nrev/2 の呼び先の表からも消える。
void check_reconsult_replaces(const std::filesystem::path& dir) {
  const auto file = dir / "app2.pl";
  check(write_text(file, "app(_, _, replaced).\n"), "write app2.pl");
  auto native = native_list_machine();
  auto interp = interp_machine(native_units::kListSource);
  const auto consult = "consult(" + prolog_path(file) + ").";
  same_answers(*native, *interp, consult, "true.");
  const auto app_before = hits().app;
  const auto nrev_before = hits().nrev;
  same_answers(*native, *interp, "app(a, b, X).", "X = replaced.");
  same_answers(*native, *interp, "nrev([1,2], R).", "R = replaced.");
  same_answers(*native, *interp, "predicate_property(app(_, _, _), number_of_clauses(N)).", "N = 1.");
  same_answers(*native, *interp, "predicate_property(app(_, _, _), static).", "true ; false");
  check(hits().app == app_before, "native_reconsult_replaces: app/3 detached");
  check(hits().nrev > nrev_before, "native_reconsult_replaces: nrev/2 still native");
}

// multifile の追加も節を書く。付けたあとに足した節は、生成関数が知らない節である。
void check_multifile_detaches() {
  constexpr std::string_view kMore = ":- multifile(app/3).\napp(extra, x, y).\n";
  auto native = native_list_machine();
  auto interp = interp_machine(native_units::kListSource);
  check(native->load_program(kMore).ok, "multifile load (native)");
  check(interp->load_program(kMore).ok, "multifile load (interp)");
  const auto before = hits().app;
  same_answers(*native, *interp, "predicate_property(app(_, _, _), number_of_clauses(N)).", "N = 3.");
  same_answers(*native, *interp, "findall(A-B, app(extra, A, B), L).", "A = A, B = B, L = [x-y].");
  check(hits().app == before, "multifile addition detaches app/3");
}

// 読み込みが失敗して述語を写しへ戻しても、その述語は付け直さない（ADR 0009）。答えは元の節のまま。
void check_rollback_detaches() {
  constexpr std::string_view kBroken = "app(_, _, gone).\nbroken(.\n";
  auto native = native_list_machine();
  auto interp = interp_machine(native_units::kListSource);
  check(!native->load_program(kBroken).ok && !interp->load_program(kBroken).ok, "broken load fails");
  const auto before = hits().app;
  same_answers(*native, *interp, "app([1], [2], L).", "L = [1,2].");
  check(hits().app == before, "rolled-back load detaches app/3");
}

// 指示のゴールの中の op/3 が rel/1 の IR を変える。rel/1 はインタプリタで動き、same/1 だけが付く。
void check_fingerprint_mismatch() {
  const auto view = native_units::kOpTranslatedView;
  const std::vector<NativeEntry> entries{entry_of(view, "rel", 1, &native_units::rel_1),
                                         entry_of(view, "same", 1, &native_units::same_1)};
  check(entries[0].fingerprint != 0 && entries[1].fingerprint != 0, "fingerprints computed");
  check(entries[0].fingerprint != fingerprint_of(native_units::kOpSource, "rel", 1), "rel/1 IR changes at load");
  check(entries[1].fingerprint == fingerprint_of(native_units::kOpSource, "same", 1), "same/1 IR is unchanged");
  auto native = Machine::create();
  const mosa::rt::NativeUnit unit{"native_op", native_units::kOpSource, &native_units::op_tag(), entries,
                                  native_units::op_atoms(), {}};
  check(mosa::rt::install_unit(*native, unit), "install_unit op");
  auto interp = interp_machine(native_units::kOpSource);
  const auto rel_before = hits().rel;
  const auto same_before = hits().same;
  // 実行時の ===> は xfx 700 なので、= の右の被演算子（699 まで）としては括弧に入る（レビュー M27）。
  same_answers(*native, *interp, "rel(X), X = (L ===> R).", "X = (a===>b-c), L = a, R = b-c.");
  same_answers(*native, *interp, "same(X).", "X = f(a,2.5,-3).");
  same_answers(*native, *interp, "same(f(A, B, C)).", "A = a, B = 2.5, C = -3.");
  same_answers(*native, *interp, "same(f(a, 2.5, -4)).", "false");
  same_answers(*native, *interp, "same(f(b, _, _)).", "false");
  check(hits().rel == rel_before, "fingerprint_mismatch_falls_back: rel/1 not attached");
  check(hits().same > same_before, "fingerprint_mismatch_falls_back: same/1 attached");
}

// meta_predicate を宣言した述語も、指紋が合えば付く（計画 Task 7）。限定は生成関数が rt::qualify で行い、
// 呼び手の文脈モジュールが M: に出る。もう M: が付いた引数は包み直さない。
void check_meta_attached() {
  const auto source = native_units::kMetaSource;
  const std::vector<NativeEntry> entries{entry_of(source, "twice", 1, &native_units::twice_1),
                                         entry_of(source, "keep", 2, &native_units::keep_2)};
  check(entries[0].fingerprint != 0, "twice/1 fingerprint computed");
  auto native = Machine::create();
  const mosa::rt::NativeUnit unit{"native_meta", source, &native_units::meta_tag(), entries, {},
                                  native_units::meta_calls()};
  check(mosa::rt::install_unit(*native, unit), "install_unit meta");
  auto interp = interp_machine(source);
  const auto before = hits().twice;
  const auto kept = hits().keep;
  same_answers(*native, *interp, "findall(x, twice(true), L).", "L = [x].");
  same_answers(*native, *interp, "twice(fail).", "false");
  same_answers(*native, *interp, "findall(X, twice((X = a ; X = b)), L).", "X = X, L = [a,b].");
  same_answers(*native, *interp, "predicate_property(twice(_), meta_predicate(M)).", "M = twice(0) ; false");
  same_answers(*native, *interp, "keep(foo, Q).", "Q = user:foo.");
  same_answers(*native, *interp, "keep(m:foo, Q).", "Q = m:foo.");
  check(hits().twice > before, "meta_predicate twice/1 attached");
  check(hits().keep > kept, "meta_predicate keep/2 attached");
}

}  // namespace

// 計画 Task 5。ファイルの無いパスで embed した原文を install_unit で読む。include/1 と use_module/1 は
// ファイルシステムより先に埋め込みを引く。後の単位（m）は根の use_module が読み終えているので付けるだけになる。
constinit mosa::rt::UnitTag kEmbedRoot{};
constinit mosa::rt::UnitTag kEmbedModule{};

void check_embedded_first() {
  const auto dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "native_embed_absent";
  std::filesystem::remove_all(dir);
  const std::string root = mosa::utf8_from_path(dir / "app.pl");
  const std::string module = mosa::utf8_from_path(dir / "m.pl");
  const std::string root_text = ":- include(inc).\n:- use_module(m).\nboth(X, Y) :- inc_fact(X), twice(X, Y).\n";
  const std::string module_text = ":- module(m, [twice/2]).\ntwice(X, Y) :- Y is X * 2.\n";
  auto machine = Machine::create();
  mosa::rt::embed(*machine, root, root_text);
  mosa::rt::embed(*machine, mosa::utf8_from_path(dir / "inc.pl"), "inc_fact(21).\n");
  mosa::rt::embed(*machine, module, module_text);
  const mosa::rt::NativeUnit root_unit{root, root_text, &kEmbedRoot, {}, {}, {}};
  const mosa::rt::NativeUnit module_unit{module, module_text, &kEmbedModule, {}, {}, {}};
  check(mosa::rt::install_unit(*machine, root_unit), "embedded root loads: " + std::string{machine->diagnostic()});
  check(mosa::rt::install_unit(*machine, module_unit), "embedded module attaches");
  check(!std::filesystem::exists(dir), "embedded sources are not on disk");
  check(machine->query("inc_fact(21).").kind == mosa::StopKind::Success, "included predicate");
  check(machine->query("twice(3, 6).").kind == mosa::StopKind::Success, "used predicate");
  check(machine->query("both(21, 42).").kind == mosa::StopKind::Success, "root predicate");
  check(machine->query("findall(c, predicate_property(m:twice(_, _), number_of_clauses(1)), [c]).").kind ==
            mosa::StopKind::Success,
        "module read once");
}

// フェーズ13 Task 4（ADR 0027）。根でない単位は install_loaded_unit で付ける。埋め込みにあるファイルを起動時の読み込みが
// 読んでいなければ（ビルド時にだけ取った分岐のモジュール）、読まず、付けない。読んでいれば install_unit と同じく付ける。
void check_loaded_unit() {
  static const std::vector<NativeEntry> entries = list_entries();
  const auto file = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "p13_native_list.pl";
  const std::string path = mosa::utf8_from_path(file);
  const mosa::rt::NativeUnit unit{path, native_units::kListSource, &native_units::list_tag(), entries,
                                  native_units::list_atoms(), native_units::list_calls()};
  auto unread = Machine::create();
  mosa::rt::embed(*unread, path, native_units::kListSource);
  check(mosa::rt::install_loaded_unit(*unread, unit), "a unit whose file was not read installs as nothing");
  check(answers(*unread, "app(X, Y, [1]).").find("existence_error") != std::string::npos,
        "the unread unit defines nothing");
  auto read = Machine::create();
  mosa::rt::embed(*read, path, native_units::kListSource);
  check(read->load_program(":- ensure_loaded(" + prolog_path(file) + ").\n").ok, "the start-up load reads the file");
  check(mosa::rt::install_loaded_unit(*read, unit), "a unit whose file was read installs");
  auto& impl = mosa::engine_impl(*read);
  const auto* app = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("app"), 3});
  check(app != nullptr && app->native != nullptr, "the read unit attaches app/3");
}

// 計画 Task 10。実行ファイルに同梱したライブラリは use_module(library(Name)) が SPEC 第5節の探索より先に引く。
// 一覧はプロセスで 1 つなので、後から作ったマシンも同じ物を読む。単位は原文を読み終えてから指紋の合う述語に付く。
// bx/1 の proc は付いたことだけを見るので呼ばない（same_1 は別の述語の生成関数で、番地が要るだけ）。
constinit mosa::rt::UnitTag kBundledTag{};

void check_bundled_library() {
  const std::string_view source = ":- module(bundled_x, [bx/1, by/1]).\nbx(1).\nby(2).\n";
  auto scratch = Machine::create();
  check(scratch->load_program(source).ok, "bundled source loads as text");
  auto& scratch_impl = mosa::engine_impl(*scratch);
  const auto module = scratch_impl.atoms.intern("bundled_x");
  const auto* bx = mosa::find_pred(scratch_impl, mosa::PredKey{module, scratch_impl.atoms.intern("bx"), 1});
  check(bx != nullptr, "bx/1 in bundled_x");
  static const std::array<NativeEntry, 2> entries{
      NativeEntry{"bundled_x", "bx", 1, bx == nullptr ? 0 : mosa::clause_fingerprint(scratch_impl.atoms, *bx),
                  &native_units::same_1},
      NativeEntry{"bundled_x", "by", 1, 0x1234, &native_units::same_1}};
  mosa::rt::bundle_library("bundled_x", mosa::rt::NativeUnit{"library(bundled_x)", source, &kBundledTag, entries, {}, {}});
  mosa::rt::bundle_library("bundled_y", ":- module(bundled_y, [yy/0]).\nyy.\n");
  auto machine = Machine::create();
  check(machine->load_program(":- use_module(library(bundled_x)).\n:- use_module(library('bundled_y.pl')).\n").ok,
        "use_module finds the bundled libraries before any file: " + std::string{machine->diagnostic()});
  check(machine->query("by(2).").kind == mosa::StopKind::Success, "the interpreted clause of a bundled unit runs");
  check(machine->query("yy.").kind == mosa::StopKind::Success, "a bundled source without a unit is consulted");
  auto& impl = mosa::engine_impl(*machine);
  const auto* attached = mosa::find_pred(impl, mosa::PredKey{impl.atoms.intern("bundled_x"), impl.atoms.intern("bx"), 1});
  const auto* skipped = mosa::find_pred(impl, mosa::PredKey{impl.atoms.intern("bundled_x"), impl.atoms.intern("by"), 1});
  check(attached != nullptr && attached->native == &native_units::same_1, "the bundled unit attaches by fingerprint");
  check(skipped != nullptr && skipped->native == nullptr, "a mismatched fingerprint stays interpreted");
  check(!std::filesystem::exists(mosa::bundled_library_path("bundled_x")), "no library/ file is written");
  auto second = Machine::create();
  check(second->load_program(":- use_module(library(bundled_y)).").ok && second->query("yy.").kind == mosa::StopKind::Success,
        "a later machine sees the same bundled list");
}

// 複数の Machine でアトム番号がずれても、UnitState::dispatches から全種別のキーが引け、未知キーで空を返すこと。
void verify_dispatch_machine(Machine& machine, const mosa::rt::UnitTag& tag, const mosa::BigInt& big,
                             const mosa::BigInt& unknown_big) {
  auto& impl = mosa::engine_impl(machine);
  const mosa::rt::Regs regs = mosa::rt::regs(impl, tag);
  const auto expect_one = [&](mosa::Cell cell, std::uint32_t clause, std::string_view label) {
    const auto states = mosa::rt::lookup_dispatch(impl, regs, 0, cell);
    check(states.size() == 1 && states.front() == mosa::rt::state_of(clause, 0), label);
  };
  const auto expect_empty = [&](mosa::Cell cell, std::string_view label) {
    check(mosa::rt::lookup_dispatch(impl, regs, 0, cell).empty(), label);
  };
  expect_one(impl.heap.atom(impl.atoms.intern("alpha")), 1, "dispatch atom");
  expect_one(impl.heap.integer(42), 2, "dispatch small int");
  const auto int_min = impl.heap.integer(std::numeric_limits<std::int64_t>::min());
  check(int_min.tag() == mosa::Tag::IntBox, "int64 min uses IntBox");
  expect_one(int_min, 3, "dispatch int box");
  expect_one(impl.heap.big(big), 4, "dispatch big");
  expect_one(impl.heap.floating(0.0), 5, "dispatch +0.0");
  expect_one(impl.heap.floating(-0.0), 6, "dispatch -0.0");
  const double qnan = std::numeric_limits<double>::quiet_NaN();
  expect_one(impl.heap.floating(qnan), 7, "dispatch +NaN");
  expect_one(impl.heap.floating(-qnan), 7, "dispatch -NaN");
  expect_one(impl.heap.list(impl.heap.fresh_ref(), impl.heap.fresh_ref()), 8, "dispatch list");
  const std::array<mosa::Cell, 2> pair_args{impl.heap.fresh_ref(), impl.heap.fresh_ref()};
  expect_one(impl.heap.structure(impl.atoms.intern("pair"), pair_args), 9, "dispatch functor");
  expect_empty(impl.heap.atom(impl.atoms.intern("unknown_atom")), "dispatch unknown atom");
  expect_empty(impl.heap.integer(99), "dispatch unknown small int");
  expect_empty(impl.heap.integer(std::numeric_limits<std::int64_t>::max()), "dispatch unknown int box");
  expect_empty(impl.heap.big(unknown_big), "dispatch unknown big");
  expect_empty(impl.heap.floating(1.5), "dispatch unknown float");
  const std::array<mosa::Cell, 3> wrong_arity{pair_args[0], pair_args[1], impl.heap.fresh_ref()};
  expect_empty(impl.heap.structure(impl.atoms.intern("pair"), wrong_arity), "dispatch wrong arity");
  expect_empty(impl.heap.structure(impl.atoms.intern("other"), pair_args), "dispatch unknown functor");
  expect_empty(impl.heap.fresh_ref(), "dispatch unbound ref");
  check(mosa::rt::lookup_dispatch(impl, regs, 1, impl.heap.integer(42)).empty(), "dispatch out-of-range table");
}

constinit mosa::rt::UnitTag kDispatchTag{};

void dispatch_lookup_multi_machine() {
  using mosa::rt::DispatchKind;
  using mosa::rt::DispatchSpec;
  const mosa::BigInt big = mosa::BigInt::from_words(std::array<std::uint64_t, 2>{0, std::uint64_t{1} << 36}, false);
  const mosa::BigInt unknown_big = mosa::BigInt::from_words(std::array<std::uint64_t, 2>{1, std::uint64_t{1} << 36}, false);
  const auto big_words = big.words();
  const std::uint64_t big_hash = mosa::big_key(big.negative(), big_words);
  static constexpr std::array<std::string_view, 2> kAtoms{"alpha", "pair"};
  static constexpr std::array<std::uint32_t, 9> kStates{
      mosa::rt::state_of(1, 0), mosa::rt::state_of(2, 0), mosa::rt::state_of(3, 0),
      mosa::rt::state_of(4, 0), mosa::rt::state_of(5, 0), mosa::rt::state_of(6, 0),
      mosa::rt::state_of(7, 0), mosa::rt::state_of(8, 0), mosa::rt::state_of(9, 0)};
  const std::array<DispatchSpec, 9> specs{
      DispatchSpec{DispatchKind::Atom, 0, 0, 0, std::span{kStates}.subspan(0, 1)},
      DispatchSpec{DispatchKind::Int, 0, 0, 42, std::span{kStates}.subspan(1, 1)},
      DispatchSpec{DispatchKind::Int, 0, 0, std::bit_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::min()),
                   std::span{kStates}.subspan(2, 1)},
      DispatchSpec{DispatchKind::Big, 0, 0, big_hash, std::span{kStates}.subspan(3, 1)},
      DispatchSpec{DispatchKind::Float, 0, 0, std::bit_cast<std::uint64_t>(0.0), std::span{kStates}.subspan(4, 1)},
      DispatchSpec{DispatchKind::Float, 0, 0, std::bit_cast<std::uint64_t>(-0.0), std::span{kStates}.subspan(5, 1)},
      DispatchSpec{DispatchKind::Float, 0, 0, std::bit_cast<std::uint64_t>(-std::numeric_limits<double>::quiet_NaN()),
                   std::span{kStates}.subspan(6, 1)},
      DispatchSpec{DispatchKind::List, 0, 0, 0, std::span{kStates}.subspan(7, 1)},
      DispatchSpec{DispatchKind::Fun, 2, 1, 0, std::span{kStates}.subspan(8, 1)}};
  const std::array<std::span<const DispatchSpec>, 1> tables{specs};
  const mosa::rt::NativeUnit unit{"dispatch_multi", "", &kDispatchTag, {}, kAtoms, {}, tables};
  auto first = Machine::create();
  check(mosa::rt::install_unit(*first, unit), "install dispatch unit in first machine");
  verify_dispatch_machine(*first, kDispatchTag, big, unknown_big);
  auto second = Machine::create();
  for (int i = 0; i < 50; ++i) (void)second->atoms().intern("shift_" + std::to_string(i));
  check(mosa::rt::install_unit(*second, unit), "install dispatch unit in shifted machine");
  check(first->atoms().intern("alpha") != second->atoms().intern("alpha"), "atom ids shifted in second machine");
  verify_dispatch_machine(*second, kDispatchTag, big, unknown_big);
}

constinit mosa::rt::UnitTag kMergeTag{};
std::size_t g_merge_hits = 0;

void merge_p_2(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  ++g_merge_hits;
  static constexpr std::array<std::uint32_t, 2> kKeyed{mosa::rt::state_of(1, 0), mosa::rt::state_of(3, 0)};
  static constexpr std::array<std::uint32_t, 2> kOther{mosa::rt::state_of(2, 0), mosa::rt::state_of(4, 0)};
  switch (state) {
    case mosa::rt::kCall:
      static_cast<void>(mosa::rt::push_alternative(m, r, frame, &merge_p_2, kKeyed, kOther));
      return mosa::rt::fail(m);
    case mosa::rt::state_of(1, 0): return mosa::rt::interpret_clause(m, r, 0, frame, 1);
    case mosa::rt::state_of(2, 0): return mosa::rt::interpret_clause(m, r, 0, frame, 2);
    case mosa::rt::state_of(3, 0): return mosa::rt::interpret_clause(m, r, 0, frame, 3);
    case mosa::rt::state_of(4, 0): return mosa::rt::interpret_clause(m, r, 0, frame, 4);
    default: return mosa::rt::fail(m);
  }
}

std::unique_ptr<Machine> make_merge_machine(std::string_view source) {
  const std::vector<NativeEntry> entries{entry_of(source, "merge_p", 2, &merge_p_2)};
  auto machine = Machine::create();
  const mosa::rt::NativeUnit unit{"merge_unit", source, &kMergeTag, entries, {}, {}};
  check(mosa::rt::install_unit(*machine, unit), "install merge_unit");
  return machine;
}

// 2 本の span [1,3] と [2,4] を遅延マージし、再 consult で detach_native した後も残りの節 2,3,4 が正しく返ること。
void lazy_merge_and_detach(const std::filesystem::path& dir) {
  constexpr std::string_view kSource = "merge_p(a, 1).\nmerge_p(_, 2).\nmerge_p(a, 3).\nmerge_p(_, 4).\n";
  auto direct = make_merge_machine(kSource);
  const auto hits_before = g_merge_hits;
  auto s1 = direct->query("merge_p(a, X).");
  check(s1.kind == mosa::StopKind::Success && s1.more && mosa::format_answer(*direct, s1) == "X = 1", "merge 1");
  auto s2 = direct->next();
  check(s2.kind == mosa::StopKind::Success && s2.more && mosa::format_answer(*direct, s2) == "X = 2", "merge 2");
  auto s3 = direct->next();
  check(s3.kind == mosa::StopKind::Success && s3.more && mosa::format_answer(*direct, s3) == "X = 3", "merge 3");
  auto s4 = direct->next();
  check(s4.kind == mosa::StopKind::Success && !s4.more && mosa::format_answer(*direct, s4) == "X = 4", "merge 4 det");
  check(direct->next().kind == mosa::StopKind::Failure, "merge next after 4 fails");
  check(g_merge_hits > hits_before, "merge_p ran natively");
  const auto file = dir / "merge_replace.pl";
  const auto dir_file = dir / "merge_dir.pl";
  check(write_text(file, "merge_p(_, replaced).\n"), "write merge_replace.pl");
  check(write_text(dir_file, ":- consult(" + prolog_path(file) + "), true.\n"), "write merge_dir.pl");
  auto detached = make_merge_machine(kSource);
  auto d1 = detached->query("merge_p(a, X).");
  check(d1.kind == mosa::StopKind::Success && d1.more && mosa::format_answer(*detached, d1) == "X = 1", "detach 1");
  check(detached->consult(mosa::utf8_from_path(dir_file)), "reconsult detaches merge_p");
  auto& impl = mosa::engine_impl(*detached);
  const auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("merge_p"), 2});
  check(pred != nullptr && pred->native == nullptr, "merge_p detached after consult");
  auto d2 = detached->next();
  check(d2.kind == mosa::StopKind::Success && d2.more && mosa::format_answer(*detached, d2) == "X = 2", "detach 2");
  auto d3 = detached->next();
  check(d3.kind == mosa::StopKind::Success && d3.more && mosa::format_answer(*detached, d3) == "X = 3", "detach 3");
  auto d4 = detached->next();
  check(d4.kind == mosa::StopKind::Success && !d4.more && mosa::format_answer(*detached, d4) == "X = 4", "detach 4");
  check(detached->next().kind == mosa::StopKind::Failure, "detach next after 4 fails");
  auto after = detached->query("merge_p(a, X).");
  check(after.kind == mosa::StopKind::Success && !after.more && mosa::format_answer(*detached, after) == "X = replaced",
        "reconsulted definition active on next query");
}

// デバッガ有効時（PB-I01）の 4 ポート箱検査に使うコンソール接続補助。
void attach_creep_console(Machine& machine, std::string& out) {
  auto& impl = mosa::engine_impl(machine);
  impl.message_lang = mosa::MessageLanguage::En;
  mosa::DebugConsole console;
  console.write = [&out](std::string_view text) { out += text; };
  console.read_line = [](std::string& line) {
    line = "c\n";
    return true;
  };
  impl.debug.console = std::move(console);
}

constinit mosa::rt::UnitTag kDbgLibTag{};
std::size_t g_dbg_lib_hits = 0;
constexpr std::string_view kDbgLibSrc = ":- module(dbg_lib_x, [dl_top/1]).\ndl_top(X) :- dl_inner(X).\ndl_inner(ok).\n";
constexpr std::array<std::string_view, 1> kDbgLibAtoms{"ok"};
constexpr std::array<mosa::rt::NativeCallee, 1> kDbgLibCalls{mosa::rt::NativeCallee{"dbg_lib_x", "dl_inner", 1}};

void dl_inner_1(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != mosa::rt::kCall) return mosa::rt::fail(m);
  ++g_dbg_lib_hits;
  if (!mosa::rt::unify(m, mosa::rt::arg(r, frame, 0), mosa::rt::atom_cell(r.atoms[0]))) return mosa::rt::fail(m);
  mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
}

void dl_top_1(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != mosa::rt::kCall) return mosa::rt::fail(m);
  ++g_dbg_lib_hits;
  const std::array<mosa::Cell, 1> args{mosa::rt::arg(r, frame, 0)};
  mosa::rt::call_goal(m, r, 0, args, mosa::rt::frame_cont(r, frame), r.cut);
}

void check_bundled_library_hides_internal_ports() {
  auto scratch = Machine::create();
  check(scratch->load_program(kDbgLibSrc).ok, "scratch load dbg_lib_x");
  auto& s_impl = mosa::engine_impl(*scratch);
  const auto mod = s_impl.atoms.intern("dbg_lib_x");
  const auto* top = mosa::find_pred(s_impl, mosa::PredKey{mod, s_impl.atoms.intern("dl_top"), 1});
  const auto* inner = mosa::find_pred(s_impl, mosa::PredKey{mod, s_impl.atoms.intern("dl_inner"), 1});
  check(top != nullptr && inner != nullptr, "dbg_lib_x preds found");
  static const std::array<NativeEntry, 2> kEntries{
      NativeEntry{"dbg_lib_x", "dl_top", 1, mosa::clause_fingerprint(s_impl.atoms, *top), &dl_top_1},
      NativeEntry{"dbg_lib_x", "dl_inner", 1, mosa::clause_fingerprint(s_impl.atoms, *inner), &dl_inner_1}};
  mosa::rt::bundle_library("dbg_lib_x", mosa::rt::NativeUnit{"library(dbg_lib_x)", kDbgLibSrc, &kDbgLibTag, kEntries,
                                                             kDbgLibAtoms, kDbgLibCalls});
  auto native = Machine::create();
  auto interp = Machine::create();
  check(native->load_program(":- use_module(library(dbg_lib_x)).\n").ok, "native use dbg_lib_x");
  check(interp->load_program(kDbgLibSrc).ok, "interp load dbg_lib_x");
  auto& i_impl = mosa::engine_impl(*interp);
  if (auto* lib_mod = mosa::find_module(i_impl, i_impl.atoms.intern("dbg_lib_x"))) lib_mod->library = true;
  check(interp->load_program(":- use_module(dbg_lib_x).\n").ok ||
            interp->query("dbg_lib_x:dl_top(ok).").kind == mosa::StopKind::Success,
        "interp dbg_lib_x ready");
  std::string n_out, i_out;
  attach_creep_console(*native, n_out);
  attach_creep_console(*interp, i_out);
  g_dbg_lib_hits = 0;
  check(answers(*native, "(trace, dbg_lib_x:dl_top(X)).") == "X = ok.", "native dbg_lib_x answer");
  check(answers(*interp, "(trace, dbg_lib_x:dl_top(X)).") == "X = ok.", "interp dbg_lib_x answer");
  check(g_dbg_lib_hits == 0, "dbg_lib_x bypasses native under trace (M-10)");
  check(n_out == i_out && n_out.find("dl_top(") != std::string::npos && n_out.find("dl_inner") == std::string::npos,
        "bundled library hides internal native call ports: " + n_out);
  check(answers(*native, "(nodebug, dbg_lib_x:dl_top(X)).") == "X = ok." && g_dbg_lib_hits == 2,
        "dbg_lib_x resumes native execution after nodebug");
}

// M-10: デバッガ有効時は翻訳済み関数をバイパスして IR 実行し、nodebug 後にネイティブ実行へ戻る。
void check_native_debugger_boxes() {
  auto native = native_list_machine();
  auto interp = interp_machine(native_units::kListSource);
  std::string n_out, i_out;
  attach_creep_console(*native, n_out);
  attach_creep_console(*interp, i_out);

  hits() = {};
  check(answers(*native, "(trace, nrev([a, b], R)).") == "R = [b,a].", "creep nrev native answer");
  check(answers(*interp, "(trace, nrev([a, b], R)).") == "R = [b,a].", "creep nrev interp answer");
  check(n_out == i_out && !n_out.empty() && n_out.find("nrev([b]") != std::string::npos &&
            n_out.find("app(") != std::string::npos,
        "creep native_out == interp_out with inner nrev/app ports");
  check(hits().nrev == 0 && hits().app == 0, "creep nrev and app bypass native to IR (M-10)");

  n_out.clear();
  i_out.clear();
  hits() = {};
  check(answers(*native, "(nodebug, spy(app/3), debug, nrev([a, b], R)).") == "R = [b,a].", "spy leap native answer");
  check(answers(*interp, "(nodebug, spy(app/3), debug, nrev([a, b], R)).") == "R = [b,a].", "spy leap interp answer");
  check(n_out == i_out && !n_out.empty() && n_out.find("app(") != std::string::npos &&
            n_out.find("nrev(") == std::string::npos,
        "spy leap opens app/3 boxes only and matches interpreter");
  check(hits().nrev == 0 && hits().app == 0, "spy leap nrev and app bypass native to IR (M-10)");
  check(answers(*native, "(nodebug, nrev([a, b], R)).") == "R = [b,a]." && hits().nrev == 5 && hits().app == 3,
        "nrev and app resume native execution after nodebug");

  n_out.clear();
  i_out.clear();
  check(answers(*native, "(trace, app(X, Y, [a]), X = [b]).") == "false", "trace redo/fail native false");
  check(answers(*interp, "(trace, app(X, Y, [a]), X = [b]).") == "false", "trace redo/fail interp false");
  check(n_out == i_out && n_out.find("Redo:") != std::string::npos && n_out.find("Fail:") != std::string::npos,
        "trace redo/fail ports match interpreter");

  check_bundled_library_hides_internal_ports();
}

constinit mosa::rt::UnitTag kEphTag{};
std::size_t g_eph_hits = 0;

void eph_leaf_1(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != mosa::rt::kCall) return mosa::rt::fail(m);
  ++g_eph_hits;
  if (!mosa::rt::unify(m, mosa::rt::arg(r, frame, 0), mosa::rt::atom_cell(r.atoms[0]))) return mosa::rt::fail(m);
  mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
}

void eph_top_1(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != mosa::rt::kCall) return mosa::rt::fail(m);
  ++g_eph_hits;
  const std::array<mosa::Cell, 1> args{mosa::rt::arg(r, frame, 0)};
  mosa::rt::call_goal(m, r, 0, args, mosa::rt::frame_cont(r, frame), r.cut);
}

void register_ephemeral_bundle() {
  std::string mod_name = "ephemeral_uaf_mod_long_heap_name";
  std::string unit_name = "library(ephemeral_uaf_lib_long_name)";
  std::string pred_top = "eph_top_long_pred_name";
  std::string pred_leaf = "eph_leaf_long_pred_name";
  std::string atom_ok = "eph_ok_long_atom_value";
  std::string source = ":- module(" + mod_name + ", [" + pred_top + "/1]).\n" + pred_top + "(X) :- " + pred_leaf +
                       "(X).\n" + pred_leaf + "(" + atom_ok + ").\n";
  auto scratch = Machine::create();
  check(scratch->load_program(source).ok, "scratch load ephemeral bundle");
  auto& s_impl = mosa::engine_impl(*scratch);
  const auto mod_id = s_impl.atoms.intern(mod_name);
  const auto* top = mosa::find_pred(s_impl, mosa::PredKey{mod_id, s_impl.atoms.intern(pred_top), 1});
  const auto* leaf = mosa::find_pred(s_impl, mosa::PredKey{mod_id, s_impl.atoms.intern(pred_leaf), 1});
  check(top != nullptr && leaf != nullptr, "ephemeral bundle preds found");
  std::vector<NativeEntry> entries{
      NativeEntry{mod_name, pred_top, 1, mosa::clause_fingerprint(s_impl.atoms, *top), &eph_top_1},
      NativeEntry{mod_name, pred_leaf, 1, mosa::clause_fingerprint(s_impl.atoms, *leaf), &eph_leaf_1}};
  std::vector<std::string_view> atoms{atom_ok};
  std::vector<mosa::rt::NativeCallee> calls{mosa::rt::NativeCallee{mod_name, pred_leaf, 1}};
  std::vector<std::uint32_t> states{mosa::rt::state_of(1, 0)};
  std::vector<mosa::rt::DispatchSpec> specs{
      mosa::rt::DispatchSpec{mosa::rt::DispatchKind::Atom, 0, 0, 0, states}};
  std::vector<std::span<const mosa::rt::DispatchSpec>> dispatches{specs};
  const mosa::rt::NativeUnit unit{unit_name, source, &kEphTag, entries, atoms, calls, dispatches};
  mosa::rt::bundle_library("ephemeral_uaf_lib", unit);
  // 登録直後にローカル文字列と配列を別内容で上書きし、関数終了で解放する。
  mod_name.assign(mod_name.size(), 'z');
  unit_name.assign(unit_name.size(), 'z');
  pred_top.assign(pred_top.size(), 'z');
  pred_leaf.assign(pred_leaf.size(), 'z');
  atom_ok.assign(atom_ok.size(), 'z');
  source.assign(source.size(), 'z');
  std::fill(states.begin(), states.end(), 0xDEADBEEFU);
  entries.clear();
  atoms.clear();
  calls.clear();
  specs.clear();
  dispatches.clear();
}

// PB-I03: bundle_library に一時ベクタ・一時文字列で登録した単位がスコープ外でも UAF なく使えること。
void check_ephemeral_bundled_library_lifetime() {
  register_ephemeral_bundle();
  auto machine = Machine::create();
  check(machine->load_program(":- use_module(library(ephemeral_uaf_lib)).\n").ok, "load ephemeral_uaf_lib");
  g_eph_hits = 0;
  const auto stop = machine->query("eph_top_long_pred_name(X).");
  check(stop.kind == mosa::StopKind::Success && mosa::format_answer(*machine, stop) == "X = eph_ok_long_atom_value",
        "ephemeral bundled predicate returns expected answer");
  check(g_eph_hits == 2, "ephemeral bundled top and leaf ran natively");
  auto& impl = mosa::engine_impl(*machine);
  const mosa::rt::Regs regs = mosa::rt::regs(impl, kEphTag);
  const auto matched = mosa::rt::lookup_dispatch(impl, regs, 0, impl.heap.atom(impl.atoms.intern("eph_ok_long_atom_value")));
  check(matched.size() == 1 && matched.front() == mosa::rt::state_of(1, 0),
        "ephemeral bundled dispatch table survives source buffer destruction");
}

constinit mosa::rt::UnitTag kCleanupTag{};
std::size_t g_spurious_reg_call = 0;
constexpr std::string_view kCleanupSrc =
    ":- dynamic(cc_done/0).\ncc_spurious.\n"
    "cc_open(X) :- setup_call_cleanup(true, (X = 1 ; X = 2), assertz(cc_done)).\n";
constexpr std::array<mosa::rt::NativeCallee, 1> kCleanupCalls{mosa::rt::NativeCallee{"user", "cc_spurious", 0}};

void cc_spurious_0(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state != mosa::rt::kCall) return mosa::rt::fail(m);
  ++g_spurious_reg_call;
  mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
}

// PB-m01: close_cleanups / run_abort_cleanups が未消費の kRegFrame 予約を清掃し、drop_run が native_pred を戻すこと。
void check_cleanup_and_drop_run_clear_native_state() {
  const std::vector<NativeEntry> entries{entry_of(kCleanupSrc, "cc_spurious", 0, &cc_spurious_0)};
  auto machine = Machine::create();
  check(mosa::rt::install_unit(*machine, mosa::rt::NativeUnit{"cc_unit", kCleanupSrc, &kCleanupTag, entries, {},
                                                              kCleanupCalls}),
        "install cleanup unit");
  auto& impl = mosa::engine_impl(*machine);
  const mosa::rt::Regs regs = mosa::rt::regs(impl, kCleanupTag);

  g_spurious_reg_call = 0;
  check(machine->query("cc_spurious.").kind == mosa::StopKind::Success && g_spurious_reg_call == 1,
        "cc_spurious ran natively");
  check(impl.native_pred.name != 0, "native_pred populated after native call");
  mosa::drop_run(impl);
  check(impl.native_pred.module == 0 && impl.native_pred.name == 0 && impl.native_pred.arity == 0,
        "drop_run clears native_pred");

  g_spurious_reg_call = 0;
  const auto open1 = machine->query("cc_open(X).");
  check(open1.kind == mosa::StopKind::Success && open1.more, "cc_open leaves CallCleanup choice point");
  mosa::rt::call_goal(impl, regs, 0, {}, mosa::kNoFrame, 0);
  check(impl.native_reg_active && impl.ip == mosa::rt::kRegFrame, "staged kRegFrame before close_cleanups");
  check(machine->query("cc_done.").kind == mosa::StopKind::Success && g_spurious_reg_call == 0,
        "close_cleanups runs cleanup without executing discarded staged kRegFrame");

  check(machine->query("retractall(cc_done).").kind == mosa::StopKind::Success, "clear cc_done");
  const auto open2 = machine->query("cc_open(X).");
  check(open2.kind == mosa::StopKind::Success && open2.more, "cc_open leaves CallCleanup before abort");
  mosa::rt::call_goal(impl, regs, 0, {}, mosa::kNoFrame, 0);
  impl.abort_now = true;
  const auto aborted = mosa::run_loop(impl);
  check(aborted.kind == mosa::StopKind::Abort && !impl.native_reg_active && impl.native_next == nullptr &&
            impl.ip == mosa::kNoFrame && g_spurious_reg_call == 0,
        "abort cleanup leaves no active native register state or spurious execution");
  check(machine->query("cc_done.").kind == mosa::StopKind::Success, "abort cleanup executed assertz(cc_done)");
}

int main() {
  auto native = native_list_machine();
  auto interp = interp_machine(native_units::kListSource);
  check_app_solutions(*native, *interp);
  check_bind_direction(*native, *interp);
  check_nrev_and_cut(*native, *interp);
  check_body_exception(*native, *interp);
  check_assert_static(*native, *interp);
  const auto dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "native1";
  std::filesystem::create_directories(dir);
  check_reconsult_replaces(dir);
  check_multifile_detaches();
  check_rollback_detaches();
  check_fingerprint_mismatch();
  check_meta_attached();
  check_embedded_first();
  check_loaded_unit();
  check_bundled_library();
  dispatch_lookup_multi_machine();
  lazy_merge_and_detach(dir);
  check_native_debugger_boxes();
  check_ephemeral_bundled_library_lifetime();
  check_cleanup_and_drop_run_clear_native_state();
  return mosa_test::failures() == 0 ? 0 : 1;
}
