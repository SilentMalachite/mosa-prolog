// ADR 0006 の改訂 1（レビュー L19 の A1、持ち主の決定 A）。library(...) で見つけたファイルは、user の表の代わりに
// ISO の核と自分のモジュールの演算子で読む。ctest の library_ops が、tests.cmake の書くライブラリを MOSA_LIB に置く。
#include "harness.hpp"
#include "mosa/repl.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct Session {
  std::string_view input;
  std::string_view out;
  std::string_view err;
};

void check_session(const Session& item) {
  const std::string arg0 = "mosa";
  std::vector<std::string_view> args{arg0};
  const std::string input = "set_prolog_flag(message_language, en).\n" + std::string{item.input};
  auto result = mosa::run_session(args, input, true);
  const bool out_ok = item.out.empty() || result.out.find(item.out) != std::string::npos;
  const bool err_ok = item.err.empty() || result.err.find(item.err) != std::string::npos;
  mosa_test::check(out_ok && err_ok, std::string{item.input} + " -> " + result.out + result.err);
}

void check_local_op_conflicts() {
  const std::array<Session, 5> cases{{
      // user の + を xfx に変えた後、library の op(0, yfx, +) は user の xfx を隠せないため、
      // 後続の後置 op(500, xf, +) は set_aside_ops と衝突して拒否される（BUG-08 R1 High）。
      {"op(300, xfx, +).\n:- use_module(library(local_plus_postfix)).\n"
       "findall(P-T, current_op(P, T, +), L).\n",
       "L = [200-fy,300-xfx].", "an operator cannot be both infix and postfix"},
      // ゴール形式の use_module/1 でも同じく拒否される。
      {"op(300, xfx, +).\nuse_module(library(local_plus_postfix)).\n",
       "false.", "an operator cannot be both infix and postfix"},
      // ISO 核に無い user 中置演算子と library 局所後置演算子の衝突も拒否される。
      {"op(300, xfx, ~~~).\n:- use_module(library(local_custom_postfix)).\ncurrent_op(P, T, ~~~).\n",
       "P = 300, T = xfx.", "an operator cannot be both infix and postfix"},
      // 空インポートリストで import_ops を通さず、export_ops → commit_op_request 経路でも set_aside_ops を検査する。
      {"op(300, xfx, ~~~).\n:- use_module(library(local_export_postfix), []).\ncurrent_op(P, T, ~~~).\n",
       "P = 300, T = xfx.", "permission_error(create,operator,~~~)"},
      // op(450, xfx, +) は ISO 核の yfx と退避中の user の xfy の両方を覆うため、op(0, xfx, +) 後に
      // op(300, xf, +) を置いても復帰後に user の xfy と共存せず、user 側の 300 xfy + も残る。
      {"op(300, xfy, +).\n:- use_module(library(local_override_postfix)).\n"
       "local_override_postfix:p(X), X == '+'(a), "
       "findall(P-S, local_override_postfix:current_op(P, S, +), L), current_op(300, xfy, +).\n",
       "L = [200-fy,300-xf].", ""},
  }};
  for (const Session& item : cases) check_session(item);
}

// BUG-08 R3 High 2: CoreOperatorScope 中の一時 ISO 核表（500 yfx +）と既存の通常モジュールを誤って突き合わせず、
// 本来の user 表に基づいて前置・削除・マスク済み指定子の user:op/3 を通しつつ、非マスク指定子の衝突は拒否する。
void check_user_ops_with_plain_masked_module() {
  const std::string masked =
      std::string(MOSA_SOURCE_DIR) + "/tests/cpp/data/library_ops/plain_masked_plus.pl";
  const std::string setup = "op(450, xfx, +).\nconsult('" + masked + "').\n";
  const std::array<Session, 6> cases{{
      {":- use_module(library(user_prefix_plus)).\n"
       "findall(P-T, current_op(P, T, +), U), findall(P-T, plain_masked_plus:current_op(P, T, +), M).\n",
       "U = [250-fy,450-xfx], M = [250-fy,300-xf].", ""},
      {":- use_module(library(user_zero_xfx_plus)).\n"
       "findall(P-T, current_op(P, T, +), U), findall(P-T, plain_masked_plus:current_op(P, T, +), M).\n",
       "U = [200-fy], M = [200-fy,300-xf].", ""},
      {":- use_module(library(user_masked_xfx_plus)).\n"
       "findall(P-T, current_op(P, T, +), U), findall(P-T, plain_masked_plus:current_op(P, T, +), M).\n",
       "U = [200-fy,480-xfx], M = [200-fy,300-xf].", ""},
      {":- use_module(library(nested_user_prefix_plus)).\ncurrent_op(250, fy, +).\n",
       "true.", ""},
      {":- use_module(library(user_unmasked_yfx_plus)).\ncurrent_op(P, xfx, +).\n",
       "P = 450.", "permission_error(create,operator,+)"},
      {":- use_module(library(nested_user_multi_bad)).\ncurrent_op(P, xfx, +).\n",
       "P = 450.", "permission_error(create,operator,+)"},
  }};
  for (const Session& item : cases) {
    const std::string full = setup + std::string{item.input};
    check_session(Session{full, item.out, item.err});
  }
}

}  // namespace

int main() {
  const std::string plain = std::string(MOSA_SOURCE_DIR) + "/tests/cpp/data/library_ops/plain.pl";
  const std::string consult = "op(700, xfx, ===).\nconsult('" + plain + "').\nq(X), X = (a === b).\n";
  const std::array<Session, 17> cases{{
      // user の -> を変えてからライブラリを読む。前は uselib.pl の節が読めなかった。
      {"op(700, xfx, ->).\n:- use_module(library(uselib)).\nop(1050, xfy, ->).\npick(1, Y).\n", "Y = pos.", ""},
      // :- を消しても、ライブラリの :- module(…) は読める。利用者の指令は ?- で書く。
      {"op(0, fx, (:-)).\n?- use_module(library(uselib)).\npick(-1, Y).\n", "Y = neg.", ""},
      // 敵対的レビュー A1 の再現。前は format.pl が別の節に読まれ、文面が鍵の形に落ちた。
      {"op(1100, xfy, ->).\n:- use_module(library(format)).\nop(1050, xfy, ->).\natom_length(X, Y).\n", "",
       "Warning: goal raised exception: error(instantiation_error"},
      {"op(1100, xfy, ->).\n:- use_module(library(format)).\nop(1050, xfy, ->).\n"
       "with_output_to(atom(A), format(\"~a~w\", [ok, 1])).\n",
       "A = ok1.", ""},
      // ライブラリが user に定義した演算子は、読み終えた後の user の表に残る。
      {":- use_module(library(userops)).\nX = (a === b), write(X), nl.\n", "a===b", ""},
      {":- use_module(library(rmops)).\ncurrent_op(P, T, =..).\n", "false.", ""},
      // ライブラリの固有層の演算子は、そのファイルを読むのに使える。
      {":- use_module(library(localops)).\nt(X), functor(X, N, A).\n", "N = ~~, A = 2.", ""},
      // パスで読むファイルは今までどおり user の表で読む。
      {consult, "true.", ""},
      // ライブラリの user:op/3 は、利用者の表へもその場で入る。ISO の既定と同じ値への変更と、利用者の演算子の削除も
      // 残る。前は読み終えた核を ISO の核と見比べて写したので、どちらも消えた（L19 A1 の Codex レビュー）。
      {"op(1100, xfy, ->).\nop(700, xfx, ===).\n:- use_module(library(resetops)).\ncurrent_op(P, xfy, ->).\n",
       "P = 1050.", ""},
      {"op(1100, xfy, ->).\nop(700, xfx, ===).\n:- use_module(library(resetops)).\ncurrent_op(P, T, ===).\n", "false.",
       ""},
      // 利用者の表の後置と同じ名前の中置は、パスで読むときと同じく拒否する。前は黙って捨て、読み込みは成功した。
      {"op(300, yf, ===).\n:- use_module(library(userops)).\ncurrent_op(P, T, ===).\n", "P = 300, T = yf.",
       "permission_error(create,operator,===)"},
      // 順に入れるので、後置を消してから中置を足すのは通る。
      {"op(300, yf, ===).\n:- use_module(library(swapops)).\nX = (a === b), write(X), nl.\n", "a===b", ""},
      // 断られた読み込みは、退けた利用者の表に入れた user:op/3 も戻す。ライブラリの中で consult したファイルも同じ。
      // その consult が開けずに失敗しても戻す物が無いまま通るので、断られた文面も見る（レビュー H-35）。
      {":- use_module(library(rejectops)).\ncurrent_op(P, T, ===).\n", "false.", ""},
      {":- use_module(library(nestops)).\ncurrent_op(P, T, ===).\n", "false.",
       "badops.pl: permission_error(modify,static_procedure,atom_length/2)"},
      // 節を残して失敗した読み込みは、user:op/3 も残す。前は核の表の範囲が抜けるとき戻し、演算子だけが消えた
      // （レビュー L-22）。パスで読むときは前から残った。
      {":- use_module(library(keptops)).\nkeptops:kept, X = (a ===> b), write(X), nl.\n", "a===>b", ""},
      // 節を残した読み込みの印は、同じ対話の後の断られた読み込みに残らない。指令でもゴールでも戻す。
      {":- use_module(library(keptops)).\n:- use_module(library(rejectops)).\ncurrent_op(P, T, ===).\n", "false.", ""},
      {":- use_module(library(keptops)).\nuse_module(library(rejectops)).\ncurrent_op(P, T, ===).\n", "false.", ""},
  }};
  for (const Session& item : cases) check_session(item);
  check_local_op_conflicts();
  check_user_ops_with_plain_masked_module();
  return mosa_test::failures();
}
