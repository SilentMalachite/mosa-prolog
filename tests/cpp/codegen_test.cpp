// フェーズ6 Task 4。翻訳器（src/codegen）が IR から出す C++ を文面で確かめる。出した C++ を実際に
// コンパイルして動かすのは Task 5 の mosac emit から。ここは名前の変換、コメント、数え方、呼び出しの形を見る。
// translated は生成関数を出した述語の数、interpreted は IR のまま動く節の数（codegen.hpp）。
// 目録（translate_program）と翻訳の読み込みの書き留めは codegen_project_test.cpp に分けた。

#include "harness.hpp"

#include "codegen/codegen.hpp"
#include "machine/internal.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>

namespace {

using mosa::Machine;
using mosa::codegen::EmitResult;
using mosa::codegen::emit_module;
using mosa::codegen::mangle;
using mosa_test::check;

bool has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

EmitResult emit_user(std::string_view source) {
  auto machine = Machine::create();
  check(machine->load_program(source).ok, "load_program");
  return emit_module(*machine, mosa::engine_impl(*machine).user_module, "t");
}

void mangle_names() {
  check(mangle("親") == "_e8_a6_aa", "mangle 親");
  check(mangle("a_b") == "a_5fb", "mangle a_b");
  check(mangle("app") == "app", "mangle app");
  check(mangle("=..") == "_3d_2e_2e", "mangle =..");
}

constexpr std::string_view kApp = "app([], L, L).\napp([H|T], L, [H|R]) :- app(T, L, R).\n";

void app_unit() {
  const EmitResult result = emit_user(kApp);
  check(has(result.source, "% app([], L, L)."), "app comment fact");
  check(has(result.source, "% app([H|T], L, [H|R]) :- app(T, L, R)."), "app comment rule");
  check(has(result.source, "void papp_3("), "app function");
  check(has(result.source, "namespace mosa_gen::muser"), "app namespace");
  check(has(result.source, "#include \"mosa/runtime.hpp\""), "app include");
  check(has(result.header, "papp_3"), "app header declares the function");
  check(result.translated == 1, "app translated == 1");
  check(result.interpreted == 0, "app interpreted == 0");
}

// 指紋は install_unit が起動時に出す値と同じ関数で出す。翻訳した Machine で同じ値を数えて比べる。
void app_fingerprint() {
  auto machine = Machine::create();
  check(machine->load_program(kApp).ok, "load_program fingerprint");
  auto& impl = mosa::engine_impl(*machine);
  const auto* predicate = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("app"), 3});
  check(predicate != nullptr, "app predicate");
  if (predicate == nullptr) return;
  const EmitResult result = emit_module(*machine, impl.user_module, "t");
  std::ostringstream text;
  text << "0x" << std::hex << std::setw(16) << std::setfill('0') << mosa::clause_fingerprint(impl.atoms, *predicate);
  check(has(result.source, text.str()), "app fingerprint literal");
}

// 2 つ目以降の本体のゴールは Ctrl::Native の継続枠から再開する。
void nrev_resume() {
  const EmitResult result = emit_user(std::string{"nrev([], []).\nnrev([H|T], R) :- nrev(T, S), app(S, [H], R).\n"} +
                                      std::string{kApp});
  check(has(result.source, "rt::resume_frame("), "nrev resume_frame");
  check(has(result.source, "case rt::state_of(2, 1):"), "nrev resume state");
  check(has(result.source, "rt::call_goal("), "nrev call_goal");
  check(result.translated == 2, "nrev translated == 2");
  check(result.interpreted == 0, "nrev interpreted == 0");
}

// 計画 Task 7。カットは節の境界まで切る。入口では r.cut、呼び出しのあとの再開では継続枠の語 2 が境界。
void cut_translated() {
  const EmitResult result = emit_user("cutc(first).\ncutc(X) :- !, X = second.\ncutc(third).\n");
  check(result.translated == 1, "cutc translated == 1");
  check(result.interpreted == 0, "cutc interpreted == 0");
  check(has(result.source, "rt::cut_to(m, r.cut);"), "cutc cut at entry");
  const EmitResult later = emit_user("first_color(C) :- color(C), !.\ncolor(red).\ncolor(green).\n");
  check(later.translated == 2, "first_color translated == 2");
  check(has(later.source, "rt::cut_to(m, rt::frame_cut(r, frame));"), "cut after a call uses the frame barrier");
}

// 計画 Task 7。; は else の枝を Pick::Native の選択点に積んでから左の枝を続ける。節はすべて生成コードで動く。
// 動かせない形（halt）を含む節だけが IR のまま残る。
void disjunction_translated() {
  const EmitResult only = emit_user("q(X) :- (X = a ; X = b).\n");
  check(only.translated == 1, "q translated == 1");
  check(only.interpreted == 0, "q interpreted == 0");
  check(has(only.source, "rt::push_branch("), "q pushes the else branch");
  const EmitResult mixed = emit_user("r(a).\nr(X) :- (X = b ; X = c), s(X).\nr(_) :- halt.\ns(_).\n");
  check(mixed.translated == 2, "r and s translated");
  check(mixed.interpreted == 1, "halt clause interpreted");
  check(has(mixed.source, "rt::interpret_clause(m, r, 0, frame, 3)"), "r clause 3 interpreted");
}

// 計画 Task 7。(A -> B ; C) は積む前の選択点の高さを then の枠の整数セルで運び、A の成功でそこまで切る。
void if_then_else_translated() {
  const EmitResult result =
      emit_user("sign(X, S) :- (X > 0 -> S = positive ; S = other).\nonly(X) :- (X = 1 -> true).\n");
  check(result.translated == 2, "if-then-else translated == 2");
  check(result.interpreted == 0, "if-then-else interpreted == 0");
  check(has(result.source, "rt::choice_mark(m);"), "condition takes the choice mark");
  check(has(result.source, "rt::cut_to(m, static_cast<std::size_t>(rt::small_value(rt::var(r, frame, 0))));"),
        "then cuts back to the mark");
  check(has(result.source, "rt::push_branch("), "else branch pushed");
}

// 計画 Task 7。(A *-> B ; C) は印の付く選択点に else を積み、A の成功で印を付ける。印の付いた else はやり直しで飛ぶ。
void soft_cut_translated() {
  const EmitResult result = emit_user(
      "soft(X) :- (color(X) *-> true ; X = none).\nbare(X) :- (color(X) *-> X \\== b).\n"
      "dead(X) :- (fail *-> X = yes ; X = none).\ncolor(a).\ncolor(b).\n");
  check(result.translated == 4, "soft cut translated == 4");
  check(result.interpreted == 0, "soft cut interpreted == 0");
  check(has(result.source, "rt::push_soft("), "soft else pushed");
  check(has(result.source, "rt::soft_commit(m, static_cast<std::size_t>(rt::small_value(rt::var(r, frame, 0))));"),
        "then commits the soft cut");
  // 条件が fail で始まれば then の枠は使われない。作ると未使用の変数で生成コードが通らないので、else だけになる。
  check(!has(result.source, "pdead_1_c1_s1("), "dead condition leaves only the else branch");
}

// 計画 Task 7。\+ A は床（Pick::Negation）を積み、A が成功すれば床まで切って失敗する。中が変数なら組み込みに任せる。
void negation_translated() {
  const EmitResult result = emit_user("nc(X) :- \\+ color(X).\nnv(G) :- \\+ G.\ncolor(a).\n");
  check(result.translated == 3, "negation translated == 3");
  check(result.interpreted == 0, "negation interpreted == 0");
  check(has(result.source, "rt::push_negation("), "negation floor pushed");
  check(has(result.source, "std::string_view{\"\\\\+\", 2}"), "variable inner calls the builtin");
  // 中が呼び出し無しに失敗する \+ は true と同じ。床を積むと done の枠が使われず、生成コードが通らない。
  const EmitResult dead = emit_user("nd(X) :- \\+ fail, X = 1.\n");
  check(dead.translated == 1, "dead negation translated == 1");
  check(!has(dead.source, "rt::push_negation("), "dead negation leaves no floor");
}

// 計画 Task 7。変数のゴールは call/1、リストのゴールは '.'/2 の呼び出しとして出す（launch_var、launch_list）。
// call/N は組み込みなので、他の組み込みと同じく call_goal で呼ぶ。
void var_goal_translated() {
  const EmitResult result =
      emit_user("ag(G) :- G.\nat(G, Y) :- G, Y = done.\nce(X) :- call(color, X).\nlg(F) :- [F].\ncolor(a).\n");
  check(result.translated == 5, "var goal translated == 5");
  check(result.interpreted == 0, "var goal interpreted == 0");
  check(has(result.source, "std::string_view{\"call\", 4}, 1}"), "var goal calls call/1");
  check(has(result.source, "std::string_view{\"call\", 4}, 2}"), "call/2 is an ordinary callee");
  check(has(result.source, "std::string_view{\".\", 1}, 2}"), "list goal calls ./2");
}

// 計画 Task 7。throw/1 はボールを組み立てて rt::throw_term に渡す。C++ の例外ではなく propagate_throw で巻き戻す。
void throw_translated() {
  const EmitResult result =
      emit_user("tb(B) :- throw(B).\nta(X) :- X = 1, throw(got(X)).\ntc(X) :- (throw(cond) -> X = 1 ; X = 2).\n");
  check(result.translated == 3, "throw translated == 3");
  check(result.interpreted == 0, "throw interpreted == 0");
  check(has(result.source, "return rt::throw_term(m, "), "throw passes the ball");
  // 条件が呼び出し無しに throw で終わる構文は、その throw と同じ。then と else の枠を作ると使われない。
  check(!has(result.source, "ptc_1_c1_s1("), "throwing condition leaves no branch frames");
}

// 計画 Task 7。catch/3 は回復ゴールの枠と抜けたあとの枠を先に作り、Catch を積んでからゴールを局所の境界で動かす。
void catch_translated() {
  const EmitResult result = emit_user(
      "ci(G, R) :- catch(G, E, R = caught(E)).\ncc(X) :- (X = 1 ; X = 2), catch(throw(t), t, !), X = 2.\n");
  check(result.translated == 2, "catch translated == 2");
  check(result.interpreted == 0, "catch interpreted == 0");
  check(has(result.source, "rt::push_catch("), "catch pushed");
  check(has(result.source, "rt::catch_exit(m, static_cast<std::size_t>(rt::small_value(rt::var(r, frame, 0))));"),
        "exit disarms the catch");
  // 回復ゴールのカットは回復ゴールに閉じる。境界は枠に入った時点の選択点の高さ。
  check(has(result.source, "rt::cut_to(m, cut0);"), "recovery cut is local");
}

// 計画 Task 7。M:G は、M が翻訳のときに読み込み済みなら G の並びを M の文脈で置く。変数の M や G は組み込みの :/2 へ。
void qualified_translated() {
  const EmitResult result = emit_user("q(X) :- user:color(X).\nqc(X) :- (user:(color(X), !) ; X = other).\ncolor(a).\n");
  check(result.translated == 3, "qualified translated == 3");
  check(result.interpreted == 0, "qualified interpreted == 0");
  check(!has(result.source, "std::string_view{\":\", 1}"), "known module is inlined, not called through :/2");
  // color(X) のあとの ! は再開の状態にあり、境界は継続枠の語 2（節の境界）。局所なら cutN になる。
  check(has(result.source, "rt::cut_to(m, rt::frame_cut(r, frame));"), "cut inside M:G is transparent");
  const EmitResult var = emit_user("qv(M, G) :- M:G.\nqm(X) :- no_such_module:color(X).\ncolor(a).\n");
  check(var.translated == 3, "qualified var translated == 3");
  check(has(var.source, "std::string_view{\":\", 1}, 2}"), "variable or unknown module calls :/2");
}

// 計画 Task 7。is/2 と算術比較は call_goal を通さず組み込みの C++ を直に呼び、同じ関数で続きを進める。
void arith_translated() {
  const EmitResult result = emit_user(
      "inc(X, Y) :- Y is X + 1.\nsign(X, S) :- (X > 0 -> S = positive ; X =:= 0 -> S = zero ; S = negative).\n");
  check(result.translated == 2, "arith translated == 2");
  check(result.interpreted == 0, "arith interpreted == 0");
  // 述語のアトムは単位の表から渡す（誤りの文脈のため）。呼び先の表には入らない。
  check(has(result.source, "if (!rt::arith_is(m, r.atoms["), "is/2 is a direct call");
  check(has(result.source, "if (!rt::arith_compare(m, rt::Compare::Gt, r.atoms["), "> is a direct call");
  check(has(result.source, "if (!rt::arith_compare(m, rt::Compare::Eq, r.atoms["), "=:= is a direct call");
  check(!has(result.source, "std::string_view{\"is\", 2}, 2}"), "is/2 is not a callee");
  check(!has(result.source, "std::string_view{\">\", 1}, 2}"), ">/2 is not a callee");
}

// 計画 Task 7。meta_predicate の述語も訳す。限定する引数だけを、呼び手の文脈（枠の語 1）で M: に包んでから頭部に渡す。
void meta_translated() {
  const EmitResult result = emit_user(":- meta_predicate twice(0).\ntwice(G) :- call(G), call(G).\n");
  check(result.translated == 1, "meta translated == 1");
  check(result.interpreted == 0, "meta interpreted == 0");
  check(has(result.source, "void ptwice_1("), "twice has a function");
  check(has(result.source, "rt::qualify(m, rt::arg(r, frame, 0), rt::frame_module(r, frame))"), "twice qualifies G");
  const EmitResult plain = emit_user(":- meta_predicate plain(+, 0).\nplain(X, G) :- call(G), X = 1.\n");
  check(has(plain.source, "rt::qualify(m, rt::arg(r, frame, 1), rt::frame_module(r, frame))"), "plain qualifies G");
  check(!has(plain.source, "rt::qualify(m, rt::arg(r, frame, 0)"), "plain leaves X unqualified");
}

// 動的述語は翻訳の対象ではない。
void dynamic_skipped() {
  const EmitResult result = emit_user(":- dynamic(counter/1).\ncounter(0).\n");
  check(result.translated == 0, "dynamic translated == 0");
  check(result.interpreted == 0, "dynamic interpreted == 0");
}

// Muse のレビューの中。rt::state_of は節の番号を 16 ビットに詰めるので、65536 節の述語は丸ごと IR のまま動かす。
// 前は state_of(65536, 0) が呼び出しの状態 0 と重なり、生成した C++ の case が重なった。
void clause_count_limit() {
  std::string many;
  for (int index = 1; index <= 65536; ++index) many += "many(" + std::to_string(index) + ").\n";
  const EmitResult over = emit_user(many);
  check(over.translated == 0 && over.interpreted == 65536, "65536 clauses stay in IR");
  check(!has(over.source, "rt::state_of(65536"), "no clause number past 16 bits");
}

// コメントと文字列を除いた識別子に __ が無いか見る（C++ は __ を含む識別子を予約する）。
bool has_double_underscore(std::string_view text) {
  std::string word;
  for (std::size_t at = 0; at < text.size(); ++at) {
    const char unit = text[at];
    if (unit == '/' && at + 1 < text.size() && text[at + 1] == '/') {
      while (at < text.size() && text[at] != '\n') ++at;
    } else if (unit == '"') {
      for (++at; at < text.size() && text[at] != '"'; ++at) {
        if (text[at] == '\\') ++at;
      }
    } else if (unit == '_' || (unit >= '0' && unit <= '9') || (unit >= 'a' && unit <= 'z') || (unit >= 'A' && unit <= 'Z')) {
      word += unit;
      continue;
    }
    if (word.find("__") != std::string::npos) return true;
    word.clear();
  }
  return word.find("__") != std::string::npos;
}

void no_double_underscore() {
  const EmitResult result = emit_user("a_b(1).\n親_子(太郎, _).\nx_(1).\n" + std::string{kApp});
  check(has(result.source, "void pa_5fb_1("), "underscore function");
  check(has(result.source, "void p_e8_a6_aa_5f_e5_ad_90_2("), "japanese underscore function");
  check(!has_double_underscore(result.source), "no double underscore in source");
  check(!has_double_underscore(result.header), "no double underscore in header");
}

// 日本語の名前は関数名を mangle し、アトムの字面は 8 進のエスケープにする。コメントは原文のまま。
void japanese_unit() {
  const EmitResult result = emit_user("親(太郎, 花子).\n");
  check(has(result.source, "% 親(太郎, 花子)."), "japanese comment");
  check(has(result.source, "void p_e8_a6_aa_2("), "japanese function");
  check(has(result.source, "\"\\345\\244\\252\\351\\203\\216\""), "japanese atom literal");
  check(result.translated == 1, "japanese translated == 1");
}

// 8 進の直後に 10 進の数字が続く字面は MSVC の /W4 で C4125 になる。そこで字面を閉じ、隣の字面としてつなぐこと。
void octal_before_digit() {
  const EmitResult result = emit_user("p('あ1').\n");
  check(has(result.source, "\"\\343\\201\\202\" \"1\", 4}"), "octal escape closed before a digit");
  check(!has(result.source, "\\2021"), "no digit directly after an octal escape");
}

// ??= などの並びは C++20 では 3 文字表記にならないが、GCC と Clang は字面の中で -Wtrigraphs を出し、MOSA_WERROR では
// 生成コードがコンパイルできない（レビュー L9）。字面の ? はどれも \? にする。GCC は行末の ??/ の // コメントにも出す。
void trigraph_literal() {
  const EmitResult result = emit_user("p('a?\?=b?\?/').\n");
  check(has(result.source, "{\"a\\?\\?=b\\?\\?/\", 8}"), "question marks escaped in the atom literal");
  check(has(result.source, "% p('a?\?=b?\?/')."), "clause comment keeps the text");
  check(mosa::codegen::comment_safe("dir?\?/") == "dir?\?/.", "comment_safe closes a trailing ?\?/");
  check(mosa::codegen::comment_safe("a?\?/ \n") == "a?\?/  .", "comment_safe closes ?\?/ before blanks");
  check(mosa::codegen::comment_safe("a?\?/b") == "a?\?/b", "comment_safe keeps an inner ?\?/");
  check(mosa::codegen::comment_safe("a?/") == "a?/", "comment_safe keeps a single ? before /");
}

// レビュー H-31。2048 バイトを超えるアトムの名前は字面にせず char の配列に置き、表はその配列を指す。MSVC は 1 つの
// 字面の長さに上限があり、64 KiB を超える字面は Clang が -Woverlength-strings を出す（MOSA_WERROR では誤り）。
// 2048 バイトちょうどは今までどおり字面にする。同じ名前は表の行をまたいで 1 つの配列を使う。
std::size_t count_of(const std::string& text, std::string_view part) {
  std::size_t count = 0;
  for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++count;
  return count;
}

void long_atom_text() {
  const std::string edge(2048, 'e');
  const std::string callee(3000, 'b');
  std::string japanese;
  for (int index = 0; index < 700; ++index) japanese += "あ";
  // 原文の 'a…a''\\??' は a が 2045 個と ' と \ と ? と ? の 2049 バイトのアトム。C++ の字面では ?\? と書く（-Wtrigraphs）。
  const std::string source = ":- dynamic('" + callee + "'/1).\n:- dynamic('" + callee + "'/2).\n" + "p('" + edge +
                             "').\np('" + std::string(2045, 'a') + "''\\\\?\?').\np('" + japanese + "').\nq :- '" +
                             callee + "'(1), '" + callee + "'(1, 2).\n";
  const EmitResult result = emit_user(source);
  check(has(result.source, "std::string_view{\"" + edge + "\", 2048}"), "an atom of 2048 bytes stays a literal");
  check(!has(result.source, "\"" + std::string(2045, 'a')), "an atom of 2049 bytes is not a literal");
  check(!has(result.source, "{\"" + callee), "a long callee name is not a literal");
  check(count_of(result.source, "constexpr std::array<char, ") == 3, "one array per long name");
  check(has(result.source, "constexpr std::array<char, 2049> kText"), "array of the 2049-byte atom");
  check(has(result.source, "'a', '\\'', '\\\\', '?', '?'"), "quote, backslash and ? as char literals");
  check(has(result.source, "constexpr std::array<char, 2100> kText"), "array of the Japanese atom");
  check(has(result.source, "'\\343', '\\201', '\\202'"), "UTF-8 bytes as octal char literals");
  check(count_of(result.source, "constexpr std::array<char, 3000> kText") == 1, "the callee name has one array");
  check(count_of(result.source, ".data(), 3000}") == 2, "both callee rows point at the array");
  check(has(result.source, ".data(), 2049},\n"), "the atom table points at the array");
}

// 訳す述語の長い名前とモジュールの名前は、kEntries の行と、呼ぶ節の kCalls の行の両方に出る。述語の行は表より先に
// pool に入るので、2 つの表が同じ配列を指すこと。訳した述語の長い名前は C++ の識別子にもなり、MSVC は先頭の 2,048 文字
// でしか区別しない（open-items）ので、ここは emit だけを見てビルドしない。
void long_entry_text() {
  const std::string name(3000, 'n');
  const std::string module(2500, 'm');
  auto machine = Machine::create();
  check(machine->load_program(":- module('" + module + "', [q/0]).\n'" + name + "'(1).\nq :- '" + name + "'(_).\n").ok,
        "load a module with long names");
  const EmitResult result = emit_module(*machine, machine->atoms().intern(module), "t");
  check(count_of(result.source, "constexpr std::array<char, 3000> kText") == 1, "one array for the predicate name");
  check(count_of(result.source, "constexpr std::array<char, 2500> kText") == 1, "one array for the module name");
  const std::string names = "std::string_view{kText0.data(), 2500}, std::string_view{kText1.data(), 3000}";
  check(has(result.source, "rt::NativeEntry{" + names + ", 1, "), "the entry row points at the arrays");
  check(has(result.source, "rt::NativeCallee{" + names + ", 1}"), "the callee row points at the same arrays");
  // 追跡の文は 2,048 バイトずつの字面を実行時につなぐので、名前の全体は 1 つの字面に入らない。
  check(!has(result.source, "\"" + name), "the predicate name is not one literal");
  check(!has(result.source, "\"" + module), "the module name is not one literal");
}

// レビュー L2（iso-notes 7.2.2 の決定 A）。-0.0 と 0.0 は別の鍵で、生成コードの same_float はビット列で比べる。
// 同じ鍵にまとめると、鍵の分かれ目の行が 1 つになる（L2 の敵対的レビュー A1）。
void signed_zero_keys() {
  const EmitResult result = emit_user("p(-0.0, neg).\np(0.0, pos).\np(1.0, one).\n");
  check(has(result.source, "{0x8000000000000000}))) return first_of("), "negative zero has its own key");
  check(has(result.source, "{0x0000000000000000}))) return first_of("), "positive zero has its own key");
  check(has(result.source, "std::bit_cast<std::uint64_t>(actual) == std::bit_cast<std::uint64_t>(value)"),
        "same_float compares the bits");
}

// 行末が \ の // コメントは次の行をつなぎ、生成コードが黙って消える。\ の後に空白を置いても GCC と Clang はつなぐ。
bool line_ends_in_backslash(const std::string& text) {
  std::istringstream lines{text};
  for (std::string line; std::getline(lines, line);) {
    const auto last = line.find_last_not_of(" \t\r");
    if (last != std::string::npos && line[last] == '\\') return true;
  }
  return false;
}

// 単位とモジュールと述語の名前、節の文面が \ で終わっても、コメントの行は \ で終わらない。
void comment_backslash() {
  check(mosa::codegen::comment_safe("dir\\") == "dir\\.", "comment_safe closes a trailing backslash");
  check(mosa::codegen::comment_safe("a\\ \n") == "a\\  .", "comment_safe closes a backslash before blanks");
  check(mosa::codegen::comment_safe("a\vb\fc") == "a b c", "comment_safe blanks vertical tab and form feed");
  check(mosa::codegen::comment_safe("a\\b") == "a\\b", "comment_safe keeps an inner backslash");
  auto machine = Machine::create();
  check(machine->load_program(":- module('m\\\\', []).\n'p\\\\'(\\).\n(\\).\n").ok, "load a module named m\\");
  const EmitResult result = emit_module(*machine, machine->atoms().intern("m\\"), "dir\\");
  check(has(result.source, "// mosac が単位 dir\\. のモジュール m\\. から"), "banner closes backslash names");
  check(has(result.source, "% 'p\\\\'(\\)."), "clause comment keeps the quoted name");
  // 図形の字の後ろの終止符は空白の後に置く。\. と続けると 1 つの名前になる（6.4.2、レビュー L17 の決定 A）。
  check(has(result.source, "% \\ ."), "clause comment for the atom \\");
  check(!line_ends_in_backslash(result.source), "no source line ends in a backslash");
  check(!line_ends_in_backslash(result.header), "no header line ends in a backslash");
}

// 8 キー未満の述語は直列 if のまま kKeyN にキー固有節だけを入れ、first_of で kOther と遅延マージする。
// kOther が空のときは {} を渡し未使用変数を出さない。
void small_dispatch_merges_other() {
  const EmitResult with_other = emit_user("sm(a, 1).\nsm(X, 2) :- X = c.\nsm(b, 3).\nsm(_, 4).\nsm(a, 5).\n");
  check(with_other.translated == 1 && with_other.interpreted == 0, "small_dispatch translated == 1");
  check(has(with_other.source, "kKey0{rt::state_of(1, 0), rt::state_of(5, 0)}"), "kKey0 has only keyed clauses");
  check(has(with_other.source, "kKey1{rt::state_of(3, 0)}"), "kKey1 has only keyed clause");
  check(has(with_other.source, "kOther{rt::state_of(2, 0), rt::state_of(4, 0)}"), "kOther has keyless clauses");
  check(has(with_other.source, ", kKey0, kOther)"), "kKey0 passes kOther");
  check(has(with_other.source, ", kKey1, kOther)"), "kKey1 passes kOther");
  check(!has(with_other.source, "rt::lookup_dispatch"), "under 8 keys does not emit lookup_dispatch");
  const EmitResult no_other = emit_user("no_other(a).\nno_other(b).\n");
  check(no_other.translated == 1 && !has(no_other.source, "kOther"), "no kOther when keyless is empty");
  check(has(no_other.source, ", kKey0, {})"), "empty other passes {}");
}

// 8 キー以上の述語は kKeyStates と DispatchSpec 表を出し、rt::lookup_dispatch で引いて kOther と遅延マージする。
void table_dispatch_emitted() {
  const EmitResult result = emit_user(
      "td(k0, 0).\ntd(k1, 1).\ntd(k2, 2).\ntd(10, 3).\ntd(-9223372036854775808, 4).\n"
      "td(1267650600228229401496703205376, 5).\ntd(0.0, 6).\ntd(-0.0, 7).\n"
      "td([_|_], 8).\ntd(f(_), 9).\ntd(_, fallback).\n");
  check(result.translated == 1 && result.interpreted == 0, "table_dispatch translated == 1");
  check(has(result.source, "kKeyStates{"), "table dispatch emits kKeyStates");
  check(has(result.source, "rt::DispatchSpec"), "table dispatch emits DispatchSpec");
  check(has(result.source, "kDispatches"), "table dispatch emits kDispatches");
  check(has(result.source, "rt::lookup_dispatch(m, r, 0, key_cell), kOther)"), "table dispatch calls lookup_dispatch");
  check(!has(result.source, "kKey0"), "table dispatch does not emit kKey0");
  check(!has_double_underscore(result.source), "table dispatch has no double underscore");
}

// 100 個の変数第1引数節と 4,000 個のアトム事実が混在しても、2 次膨張せず 4 MiB 未満に収まること。
void keyless_no_quadratic_bloat() {
  std::string source;
  source.reserve(90000);
  for (int i = 0; i < 100; ++i) source += "mix(_, " + std::to_string(i) + ").\n";
  for (int i = 0; i < 4000; ++i) source += "mix(a" + std::to_string(i) + ", " + std::to_string(100 + i) + ").\n";
  const EmitResult result = emit_user(source);
  check(result.translated == 1 && result.interpreted == 0, "keyless_no_quadratic_bloat translated == 1");
  check(result.source.size() < std::size_t{4} * 1024 * 1024,
        "source size under 4 MiB (got " + std::to_string(result.source.size()) + ")");
  check(has(result.source, "rt::lookup_dispatch("), "keyless_no_quadratic_bloat uses table dispatch");
  check(has(result.source, "kOther{"), "keyless_no_quadratic_bloat emits kOther once");
}

// 61bit 小整数 constexpr 補助の境界・オーバーフロー・符号付き4象限を検証する。
constexpr bool small_int_add_sub_ok() {
  namespace rt = mosa::rt;
  std::int64_t out = 0;
  if (!rt::is_small_int(rt::kSmallMin) || rt::is_small_int(rt::kSmallMin - 1)) return false;
  if (!rt::is_small_int(rt::kSmallMax) || rt::is_small_int(rt::kSmallMax + 1)) return false;
  if (!rt::small_neg(rt::kSmallMax, out) || out != -rt::kSmallMax) return false;
  if (rt::small_neg(rt::kSmallMin, out)) return false;
  if (!rt::small_add(rt::kSmallMax, 0, out) || out != rt::kSmallMax) return false;
  if (rt::small_add(rt::kSmallMax, 1, out) || rt::small_add(rt::kSmallMin, -1, out)) return false;
  if (!rt::small_sub(rt::kSmallMin, 0, out) || out != rt::kSmallMin) return false;
  if (rt::small_sub(rt::kSmallMin, 1, out) || rt::small_sub(rt::kSmallMax, -1, out)) return false;
  return true;
}

constexpr bool small_int_mul_div_ok() {
  namespace rt = mosa::rt;
  std::int64_t out = 0;
  constexpr std::int64_t p30 = std::int64_t{1} << 30;
  if (!rt::small_mul(p30 - 1, p30 - 1, out) || out != (p30 - 1) * (p30 - 1)) return false;
  if (rt::small_mul(p30, p30, out)) return false;
  if (!rt::small_mul(-p30, p30, out) || out != rt::kSmallMin) return false;
  if (rt::small_mul(-p30, p30 + 1, out) || rt::small_mul(rt::kSmallMin, -1, out)) return false;
  if (!rt::small_mul(0, rt::kSmallMin, out) || out != 0) return false;
  if (rt::small_quot(rt::kSmallMin, -1, out) || rt::small_quot(7, 0, out)) return false;
  if (!rt::small_quot(-7, 3, out) || out != -2) return false;
  if (!rt::small_mod(7, 3, out) || out != 1 || !rt::small_mod(-7, 3, out) || out != 2) return false;
  if (!rt::small_mod(7, -3, out) || out != -2 || !rt::small_mod(-7, -3, out) || out != -1) return false;
  if (!rt::small_mod(rt::kSmallMin, -1, out) || out != 0 || rt::small_mod(7, 0, out)) return false;
  if (!rt::small_rem(7, 3, out) || out != 1 || !rt::small_rem(-7, 3, out) || out != -1) return false;
  if (!rt::small_rem(7, -3, out) || out != 1 || !rt::small_rem(-7, -3, out) || out != -1) return false;
  return rt::small_rem(rt::kSmallMin, -1, out) && out == 0 && !rt::small_rem(7, 0, out);
}

static_assert(small_int_add_sub_ok(), "small_int_add_sub_ok");
static_assert(small_int_mul_div_ok(), "small_int_mul_div_ok");

std::string balanced_sum(int leaves, std::string_view leaf = "1") {
  if (leaves <= 1) return std::string{leaf};
  return "(" + balanced_sum(leaves / 2, leaf) + " + " + balanced_sum(leaves - leaves / 2, leaf) + ")";
}

std::string repeated_neg(int depth) {
  std::string out;
  for (int i = 0; i < depth; ++i) out += "-(";
  out += "X";
  for (int i = 0; i < depth; ++i) out += ")";
  return out;
}

void arith_fast_path() {
  const EmitResult inc = emit_user("inc(X, Y) :- Y is X + 1.\n");
  check(has(inc.source, "rt::small_add("), "inc emits small_add fast path");
  check(has(inc.source, "rt::unify(m, "), "inc unifies fast-path result");
  const auto alloc_pos = inc.source.find("rt::alloc(");
  const auto else_pos = inc.source.find("} else {");
  check(alloc_pos != std::string::npos && else_pos != std::string::npos && alloc_pos > else_pos,
        "inc isolates expression rt::alloc in fallback else branch");

  const EmitResult ops =
      emit_user("calc(X, Y, Z) :- Z is -(X * 2) + +Y - (Y // 3) + (Y mod 5) + (Y rem 7), X + 1 < Y * 2.\n");
  check(has(ops.source, "rt::small_neg(") && has(ops.source, "rt::small_mul(") &&
            has(ops.source, "rt::small_sub(") && has(ops.source, "rt::small_quot(") &&
            has(ops.source, "rt::small_mod(") && has(ops.source, "rt::small_rem("),
        "calc emits all small-int operators");
  check(!has_double_underscore(ops.source), "arith fast path has no double underscore");

  const EmitResult pure_const = emit_user("pc_ok :- 1 < 2.\npc_ng :- 2 < 1.\npc_is(Y) :- Y is 10 + 20 * 3.\n");
  check(!has(pure_const.source, "rt::arith_compare(") && !has(pure_const.source, "rt::arith_is("),
        "constant small-int arithmetic omits dead fallback");
  check(has(pure_const.source, "std::int64_t iv"), "false constant comparison holds lhs in non-const variable");
  check(has(pure_const.source, "rt::small_int(70)"), "constant is/2 folds expression directly");
  const EmitResult lit_ov = emit_user("lit_ov(Y) :- Y is 1152921504606846975 + 1.\n");
  check(has(lit_ov.source, "rt::arith_is("), "overflowing constant expression still falls back to rt::arith_is");

  // 浮動小数・範囲外整数・Big・アトム・未対応関数子・深さ>32・節点数>64 はファストパス非対象でフォールバックのみ。
  for (const std::string& prog : {
           std::string{"fl(X, Y) :- Y is X + 0.5.\n"},
           std::string{"bigc(X, Y) :- Y is X + 1152921504606846976.\n"},
           std::string{"biglit(X, Y) :- Y is X + 1267650600228229401496703205376.\n"},
           std::string{"at(Y) :- Y is pi + 1.\n"},
           std::string{"fn(X, Y) :- Y is abs(X).\n"},
           "d33(X, Y) :- Y is " + repeated_neg(33) + ".\n",
           "n65(Y) :- Y is " + balanced_sum(33) + ".\n",
       }) {
    const EmitResult skip = emit_user(prog);
    check(!has(skip.source, "rt::small_add(") && !has(skip.source, "rt::small_neg("),
          "non-fast expression emits fallback only: " + prog);
  }

  // 深さ 32・節点数 63 の境界内式はファストパス（定数式は定数畳み込み）を通る。
  const EmitResult edge = emit_user("d32(X, Y) :- Y is " + repeated_neg(32) + ".\nn63v(X, Y) :- Y is " +
                                    balanced_sum(32, "X") + ".\nn63c(Y) :- Y is " + balanced_sum(32) + ".\n");
  check(has(edge.source, "rt::small_neg(") && has(edge.source, "rt::small_add(") &&
            has(edge.source, "rt::small_int(32)"),
        "depth 32 and nodes 63 use fast path and constant folding");
}

void basic_builtins_inlined() {
  const EmitResult result = emit_user(
      "bt(X, Y) :- true, X = Y, var(X), nonvar(Y), atom(X), integer(X), float(X), number(X), atomic(X), compound(X).\n");
  check(result.translated == 1 && result.interpreted == 0, "bt translated");
  check(!has(result.source, "rt::call_goal("), "basic builtins emit no call_goal");
  check(has(result.source, "rt::unify(m, "), "=/2 emits rt::unify");
  check(has(result.source, "rt::unbound(") && has(result.source, ".tag() == Tag::Atom") &&
            has(result.source, "mosa::is_integer_tag(") && has(result.source, ".tag() == Tag::Float") &&
            has(result.source, ".tag() == Tag::Str") && has(result.source, ".tag() == Tag::Lis"),
        "unary type tests emit inline deref and tag checks");
  const auto calls_at = result.source.find("kCalls{");
  const auto calls_end = result.source.find("};", calls_at);
  check(calls_at != std::string::npos && calls_end != std::string::npos, "kCalls present");
  if (calls_at != std::string::npos && calls_end != std::string::npos) {
    check(calls_end - calls_at <= 12, "kCalls table is empty");
  }
  check(!has_double_underscore(result.source), "inlined builtins have no double underscore");
}

void cut_cleanup_yield_inlined() {
  for (const std::string_view prog : {"yc_eq(X) :- !, X = 1.\n", "yc_ty(X) :- !, integer(X).\n",
                                      "yc_ar(X, Y) :- !, Y is X + 1.\n", "yc_it(X) :- (p(X) -> X = 1 ; X = 2).\np(1).\n"}) {
    const EmitResult res = emit_user(prog);
    check(has(res.source, "if (rt::cleanup_pending(m)) {"), "cut before inline goal yields to pending cleanup");
    check(has(res.source, "return rt::proceed(m, "), "yield_after_cut proceeds to continuation frame");
  }
}

void unreachable_cont_frames_skipped() {
  const EmitResult result = emit_user(
      "uc_catch(X, R) :- catch((X = ok, throw(b(X))), b(R), true).\n"
      "uc_not(X) :- \\+ (X = 1, fail).\n"
      "uc_ite(X, Z) :- ((X = 1, fail) -> Z = 2 ; Z = 3).\n"
      "uc_soft_else(X, Z) :- ((X = 1, fail) *-> Z = 2 ; Z = 3).\n"
      "uc_if(X, Z) :- ((X = 1, fail) -> Z = 2), Z = 3.\n"
      "uc_soft(X, Z) :- ((X = 1, fail) *-> Z = 2), Z = 3.\n");
  check(result.translated == 6 && result.interpreted == 0, "unreachable cont cases all translated");
  check(!has(result.source, "rt::catch_exit("), "inline throw in catch skips exit frame");
  check(!has(result.source, "rt::cut_to(m, static_cast<std::size_t>(rt::small_value(rt::var(r, frame, 0))));"),
        "inline dead condition skips done/then cut frames");
  check(!has(result.source, "rt::push_soft("), "inline dead soft-if skips push_soft");
  check(!has(result.source, "rt::small_int(2)"), "unreachable then branch is skipped");
}

std::string tail_arity_prog(std::string_view name, int arity) {
  std::string head = std::string{name} + "(X0";
  std::string body = std::string{name} + "(X1";
  for (int i = 1; i < arity; ++i) {
    head += ", X" + std::to_string(i);
    body += ", X" + std::to_string((i + 1) % arity);
  }
  return head + ") :- " + body + ").\n";
}

// Phase B Task 4（ADR 0031 Decision 3）。!kTrace かつ arity <= 16 の真の自己末尾呼び出しでのみ有界ループを出す。
void self_tail_loop_emitted() {
  const std::string p16 = tail_arity_prog("t16", 16);
  const std::string p17 = tail_arity_prog("t17", 17);
  for (const std::string& prog : {
           std::string{kApp},
           std::string{"inf :- inf.\n"},
           p16,
           std::string{"rs(0) :- !.\nrs(N) :- h(N), N1 is N - 1, rs(N1).\nh(_).\n"},
           std::string{"br(N) :- (h(N) -> br(0) ; br(1)).\nh(_).\n"},
       }) {
    const EmitResult res = emit_user(prog);
    check(has(res.source, "rt::can_tail_loop(m, r, &p") && has(res.source, "r.tail_budget = rt::kTailLoopBudget;") &&
              has(res.source, "_step(") && !has(res.source, "goto") && !has_double_underscore(res.source) &&
              !has_double_underscore(res.header),
          "self-tail loop emitted: " + prog);
  }
  check(!has(emit_user("inf :- inf.\n").source, "std::array<Cell, 0>"), "0-arity tail loop emits no empty args array");
  for (const std::string& prog : {
           p17,
           std::string{"len([], 0).\nlen([_|T], N) :- len(T, M), N is M + 1.\n"},
           std::string{"even(0).\neven(N) :- N > 0, N1 is N - 1, odd(N1).\nodd(N) :- N > 0, N1 is N - 1, even(N1).\n"},
           std::string{"ac(X, Y) :- X =< 0, !, Y = 0.\nac(X, Y) :- X1 is X - 1, ac(X1, Y).\n"},
       }) {
    const EmitResult res = emit_user(prog);
    check(!has(res.source, "rt::can_tail_loop(") && !has(res.source, "tail_budget") && !has(res.source, "_step"),
          "non-tail/17-arg/mutual/always-choice omits tail loop: " + prog);
  }
  auto machine = Machine::create();
  check(machine->load_program(std::string{kApp} + "inf :- inf.\n").ok, "load trace program");
  const EmitResult traced = emit_module(*machine, mosa::engine_impl(*machine).user_module, "t", {}, true);
  check(!has(traced.source, "rt::can_tail_loop(") && !has(traced.source, "tail_budget") && !has(traced.source, "_step"),
        "trace=true disables self-tail loop");
}

// BUG-05 2次レビュー修正: M:[...] や \+ [...] のリストゴール（IrTag::List）も、Atom / Fun と同じく
// qualified_goal / negated_goal で展開され、実行時の :/2・\+/1 フォールバックや一時リスト確保を出さない。
void dot_list_qualified_and_negated_translated() {
  const EmitResult result = emit_user("q(X) :- user:[X, 1].\nn(X) :- \\+ [X, 1].\n");
  check(result.translated == 2 && result.interpreted == 0, "dot list qualified/negated translated");
  check(has(result.source, "std::string_view{\".\", 1}, 2}"), "dot/2 callee emitted directly");
  check(!has(result.source, "std::string_view{\":\", 1}, 2}"), "user:[X,1] is inlined without :/2 fallback");
  check(!has(result.source, "std::string_view{\"\\\\+\", 2}, 1}"), "\\+ [X,1] is inlined without \\+/1 fallback");
  check(has(result.source, "rt::push_negation("), "\\+ [X,1] uses inline push_negation");
}

}  // namespace

int main() {
  mangle_names();
  no_double_underscore();
  app_unit();
  app_fingerprint();
  nrev_resume();
  cut_translated();
  disjunction_translated();
  if_then_else_translated();
  soft_cut_translated();
  negation_translated();
  var_goal_translated();
  throw_translated();
  catch_translated();
  qualified_translated();
  arith_translated();
  meta_translated();
  dynamic_skipped();
  clause_count_limit();
  japanese_unit();
  octal_before_digit();
  trigraph_literal();
  long_atom_text();
  long_entry_text();
  signed_zero_keys();
  comment_backslash();
  small_dispatch_merges_other();
  table_dispatch_emitted();
  keyless_no_quadratic_bloat();
  check(small_int_add_sub_ok() && small_int_mul_div_ok(), "small_int constexpr helpers");
  arith_fast_path();
  basic_builtins_inlined();
  cut_cleanup_yield_inlined();
  unreachable_cont_frames_skipped();
  self_tail_loop_emitted();
  dot_list_qualified_and_negated_translated();
  return mosa_test::failures() == 0 ? 0 : 1;
}
