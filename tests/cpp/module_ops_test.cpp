// モジュール演算子（BUG-08 / M-09）の公開・再公開・取り込み・一括適用・巻き戻しテスト（module_load_test から分割）。
#include "harness.hpp"
#include "../../src/machine/internal.hpp"
#include "../../src/module/module.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"
#include "mosa/writer.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

bool succeeds(mosa::Machine& machine, std::string_view goal) {
  return machine.query(goal).kind == mosa::StopKind::Success;
}

bool mentions(const mosa::Machine& machine, std::string_view text) {
  return std::string{machine.diagnostic()}.find(text) != std::string::npos;
}

// 並列実行時に module_load_test と衝突しないよう専用の一時ディレクトリを使う。
std::string temp_file(std::string_view name, std::string_view text) {
  const std::filesystem::path dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "module_ops";
  std::filesystem::create_directories(dir);
  const auto path = dir / mosa::path_from_utf8(name);
  std::ofstream{path, std::ios::binary} << text;
  return mosa::utf8_from_path(path);
}

std::string use_text(std::string_view module, std::string_view before, const std::string& file, std::string_view after) {
  return ":- module(" + std::string{module} + ", []).\n" + std::string{before} + ":- use_module('" + file + "'" +
         std::string{after} + ").\n";
}

// BUG-08: 公開リストの op(0, Spec, Name) も指定子完全一致で隠蔽し、異指定子の基底演算子を壊さない。
void check_exported_zero_operator() {
  const auto exp1 = temp_file("moz_exp1.pl", ":- module(moz_exp1, [op(0, xfx, +), p1/1]).\np1(1 + 2).\n");
  auto keep = mosa::Machine::create();
  mosa_test::check(keep->load_program(use_text("moz_imp1", "", exp1, "") + "q1(3 + 4).\n").ok,
                   "exported op(0, xfx, +) keeps 500 yfx + in exporter and importer");
  mosa_test::check(succeeds(*keep, "moz_imp1:p1('+'(1, 2)), moz_imp1:q1('+'(3, 4))."),
                   "clauses parsed with surviving 500 yfx +");
  const auto exp2 = temp_file("moz_exp2.pl", ":- module(moz_exp2, [op(0, yfx, +)]).\n");
  auto hide = mosa::Machine::create();
  mosa_test::check(hide->load_program(use_text("moz_imp2", "", exp2, "")).ok,
                   "exported op(0, yfx, +) loads into importer");
  mosa_test::check(succeeds(*hide, "moz_imp2:current_op(200, fy, +), \\+ moz_imp2:current_op(_, yfx, +)."),
                   "exported op(0, yfx, +) hides infix + and keeps prefix + in importer");
  mosa_test::check(succeeds(*hide, "current_op(500, yfx, +)."), "user 500 yfx + remains untouched");
}

// BUG-08 R2 High: モジュールが局所マスク＋後置を持っていても、user 側のマスク済み指定子の op/3 や
// 公開演算子列の user 取り込みは拒否せず、非マスク指定子の衝突だけを拒否する。
void check_user_op_with_masked_module() {
  const auto masked = temp_file("moz_r2_mask.pl", ":- module(moz_r2_mask, []).\n:- op(0, yfx, +).\n:- op(300, xf, +).\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->load_program(":- use_module('" + masked + "').\n").ok, "load masked postfix module");
  mosa_test::check(succeeds(*machine, "op(500, yfx, +), op(450, yfx, +), current_op(450, yfx, +)."),
                   "user op on masked specifier succeeds");
  mosa_test::check(succeeds(*machine, "findall(P-S, moz_r2_mask:current_op(P, S, +), [200-fy, 300-xf])."),
                   "masked module keeps prefix and postfix without infix");
  mosa_test::check(
      succeeds(*machine, "catch(op(450, xfx, +), error(permission_error(create, operator, +), _), true)."),
      "user op on unmasked infix specifier still conflicts with module postfix");
  const auto exp_seq =
      temp_file("moz_r2_seq.pl", ":- module(moz_r2_seq, [op(450, xfx, *), op(0, xfx, *), op(300, xf, *)]).\n");
  auto seq = mosa::Machine::create();
  mosa_test::check(seq->load_program(":- use_module('" + exp_seq + "').\n").ok,
                   "exported override-delete-postfix sequence imports into user");
  mosa_test::check(succeeds(*seq, "current_op(300, xf, *), \\+ current_op(_, yfx, *)."),
                   "user received exported postfix *");
  const auto exp_chain = temp_file(
      "moz_r2_chain.pl",
      ":- module(moz_r2_chain, [op(450, xfy, *), op(460, xfx, *), op(0, xfx, *), op(300, xf, *)]).\n");
  auto chain = mosa::Machine::create();
  mosa_test::check(chain->load_program(":- use_module('" + exp_chain + "').\n").ok,
                   "exported multi-step infix-to-postfix sequence imports into user");
  mosa_test::check(succeeds(*chain, "current_op(300, xf, *), \\+ current_op(_, yfx, *)."),
                   "user received exported chained postfix *");
}

// BUG-08 R2 Medium: reexport 時の export_ops は重複スキップせず最新適用順へ移す。
void check_reexport_zero_order() {
  const auto ra0 = temp_file("moz_r2_ra0.pl", ":- module(moz_r2_ra0, [op(0, xfx, re_bar)]).\n");
  const auto rb0 = temp_file("moz_r2_rb0.pl",
                             ":- module(moz_r2_rb0, [op(0, xfx, re_bar), op(400, xfx, re_bar)]).\n"
                             ":- reexport('" + ra0 + "').\n");
  const auto rc0 = temp_file("moz_r2_rc0.pl", ":- module(moz_r2_rc0, []).\n:- use_module('" + rb0 + "').\n");
  auto m0 = mosa::Machine::create();
  mosa_test::check(m0->load_program(":- use_module('" + rc0 + "').\n").ok, "load reexport zero chain");
  mosa_test::check(succeeds(*m0, "\\+ moz_r2_rb0:current_op(_, _, re_bar), \\+ moz_r2_rc0:current_op(_, _, re_bar)."),
                   "reexported op(0) deletes operator in importer as well as reexporter");
  const auto ra1 = temp_file("moz_r2_ra1.pl", ":- module(moz_r2_ra1, [op(400, xfx, re_foo)]).\n");
  const auto rb1 = temp_file("moz_r2_rb1.pl",
                             ":- module(moz_r2_rb1, [op(400, xfx, re_foo), op(0, xfx, re_foo)]).\n"
                             ":- reexport('" + ra1 + "').\n");
  const auto rc1 = temp_file("moz_r2_rc1.pl", ":- module(moz_r2_rc1, []).\n:- use_module('" + rb1 + "').\n");
  auto m1 = mosa::Machine::create();
  mosa_test::check(m1->load_program(":- use_module('" + rc1 + "').\n").ok, "load reexport restore chain");
  mosa_test::check(
      succeeds(*m1, "moz_r2_rb1:current_op(400, xfx, re_foo), moz_r2_rc1:current_op(400, xfx, re_foo)."),
      "reexported positive op restores operator in importer as well as reexporter");
}

// BUG-08 R3 High 1: 一時定義を含む公開演算子列の再取り込み・別モジュール取り込み・ダイヤモンド reexport・再 consult。
void check_reimport_and_diamond_ops() {
  const auto seq =
      temp_file("moz_r3_seq.pl", ":- module(moz_r3_seq, [op(450, xfx, *), op(0, xfx, *), op(300, xf, *)]).\n");
  auto twice_user = mosa::Machine::create();
  mosa_test::check(twice_user->load_program(":- use_module('" + seq + "').\n:- use_module('" + seq + "').\n").ok &&
                       succeeds(*twice_user, "use_module('" + seq + "'), ensure_loaded('" + seq + "')."),
                   "repeated use_module and ensure_loaded into user succeed");
  mosa_test::check(
      twice_user->load_program(use_text("moz_r3_client", "", seq, "") + ":- use_module('" + seq + "').\n").ok &&
          succeeds(*twice_user, "moz_r3_client:current_op(300, xf, *), \\+ moz_r3_client:current_op(_, yfx, *)."),
      "another module imports seq after user already converted * to postfix");
  auto reconsult = mosa::Machine::create();
  mosa_test::check(reconsult->consult(seq) && reconsult->consult(seq) &&
                       succeeds(*reconsult, "current_op(300, xf, *), \\+ current_op(_, yfx, *)."),
                   "consult seq.pl twice succeeds");
  const auto m1 = temp_file("moz_r3_m1.pl", ":- module(moz_r3_m1, [op(400, xfx, ~)]).\n");
  const auto m2 = temp_file("moz_r3_m2.pl", ":- module(moz_r3_m2, [op(0, xfx, ~), op(300, xf, ~)]).\n");
  const auto m3 = temp_file("moz_r3_m3.pl",
                            ":- module(moz_r3_m3, []).\n:- reexport('" + m1 + "').\n:- reexport('" + m2 + "').\n");
  auto diamond = mosa::Machine::create();
  mosa_test::check(diamond->load_program(use_text("moz_r3_dc", "", m2, "") + ":- use_module('" + m3 + "').\n").ok &&
                       succeeds(*diamond, "moz_r3_dc:current_op(300, xf, ~), \\+ moz_r3_dc:current_op(_, xfx, ~)."),
                   "diamond use_module of m2 then m3 succeeds in client module");
  const auto m1u = temp_file("moz_r3_m1u.pl", ":- module(moz_r3_m1u, [op(0, xf, ~), op(400, xfx, ~)]).\n");
  const auto m3u = temp_file("moz_r3_m3u.pl",
                             ":- module(moz_r3_m3u, []).\n:- reexport('" + m1u + "').\n:- reexport('" + m2 + "').\n");
  auto diamond_user = mosa::Machine::create();
  mosa_test::check(diamond_user->load_program(":- use_module('" + m2 + "').\n:- use_module('" + m3u + "').\n").ok &&
                       succeeds(*diamond_user, "current_op(300, xf, ~), \\+ current_op(_, xfx, ~)."),
                   "diamond use_module of m2 then m3u succeeds in user");
  const auto exp_inf =
      temp_file("moz_r3_exp_inf.pl", ":- module(moz_r3_exp_inf, [op(300, xf, foo), op(0, xf, foo), op(400, xfx, foo)]).\n");
  auto pre_inf = mosa::Machine::create();
  mosa_test::check(pre_inf->load_program(":- op(500, yfx, foo).\n:- use_module('" + exp_inf + "').\n").ok &&
                       pre_inf->load_program(":- module(moz_r3_ic, []).\n:- op(500, yfx, foo).\n:- use_module('" +
                                             exp_inf + "').\n")
                           .ok &&
                       succeeds(*pre_inf, "current_op(400, xfx, foo), \\+ current_op(_, yfx, foo), "
                                          "moz_r3_ic:current_op(400, xfx, foo), \\+ moz_r3_ic:current_op(_, yfx, foo)."),
                   "caller with pre-existing 500 yfx foo imports exp_infix cleanly");
}

// BUG-08 R3 Medium 1 & 境界拒否: 上書き消滅済み正定義の exported_operators 整理と、真の列内衝突・不正順序の拒否。
void check_exported_op_dedup_and_rejections() {
  const auto ra = temp_file("moz_r3_ra.pl", ":- module(moz_r3_ra, [op(400, xfx, foo)]).\n");
  const auto rb = temp_file("moz_r3_rb.pl",
                            ":- module(moz_r3_rb, [op(500, xfx, foo)]).\n:- reexport('" + ra + "').\n");
  const auto rc = temp_file("moz_r3_rc.pl",
                            ":- module(moz_r3_rc, [op(500, yfx, foo)]).\n:- reexport('" + ra + "').\n");
  const auto rd = temp_file(
      "moz_r3_rd.pl",
      ":- module(moz_r3_rd, [op(500, yfx, bar), op(400, xfx, bar), op(300, xf, baz), op(0, xf, baz), op(400, xfx, baz)]).\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->load_program(":- use_module('" + rb + "').\n:- use_module('" + rc + "').\n"
                                         ":- use_module('" + rd + "').\n")
                       .ok,
                   "load reexport and single-list override modules");
  mosa_test::check(succeeds(*machine, "module_property(moz_r3_rb, exported_operators([op(400, xfx, foo)])), "
                                      "module_property(moz_r3_rc, exported_operators([op(400, xfx, foo)])), "
                                      "module_property(moz_r3_rd, exported_operators("
                                      "[op(400, xfx, bar), op(0, xf, baz), op(400, xfx, baz)]))."),
                   "exported_operators omits overwritten and deleted positive definitions");
  auto bad_intra = mosa::Machine::create();
  mosa_test::check(!bad_intra->load_program(":- module(moz_r3_bi, [op(300, xf, foo), op(400, xfx, foo), op(0, xf, foo)]).\n").ok &&
                       mentions(*bad_intra, "permission_error(create,operator,foo)"),
                   "intra-export-list infix/postfix coexistence is still rejected");
  auto bad_order = mosa::Machine::create();
  mosa_test::check(!bad_order->load_program(":- module(moz_r3_bo, [op(300, xf, +), op(0, yfx, +)]).\n").ok &&
                       mentions(*bad_order, "permission_error(create,operator,+)"),
                   "exporting postfix + before hiding base yfx + is still rejected");
  auto sneaky = mosa::Machine::create();
  mosa_test::check(!sneaky->load_program(":- module(moz_r3_sn, [op(300, xf, foo)]).\n:- op(0, xf, foo).\n"
                                         ":- reexport('" + ra + "').\n")
                        .ok &&
                       mentions(*sneaky, "permission_error(create,operator,foo)"),
                   "reexporting infix after local-only deletion of exported postfix is rejected");
}

// BUG-08 R3 追補: 重複 op(0, ...) や反対分類の一時消去バッチを交えたダイヤモンド reexport と左から右の culprit 順序。
void check_reexport_merge_and_culprit_order() {
  const auto dup0 = temp_file("moz_r4_dup0.pl",
                              ":- module(moz_r4_dup0, [op(450, xfx, *), op(0, xfx, *), op(300, xf, *), op(0, xfx, *)]).\n");
  auto m_dup = mosa::Machine::create();
  mosa_test::check(m_dup->load_program(":- use_module('" + dup0 + "').\n").ok &&
                       succeeds(*m_dup, "current_op(300, xf, *), "
                                        "module_property(moz_r4_dup0, exported_operators([op(300, xf, *), op(0, xfx, *)]))."),
                   "trailing duplicate op(0) does not unpair cancelled infix export");
  const auto d1 = temp_file("moz_r4_d1.pl", ":- module(moz_r4_d1, [op(400, xfx, ~)]).\n");
  const auto d0 = temp_file("moz_r4_d0.pl", ":- module(moz_r4_d0, [op(0, xfx, ~)]).\n");
  const auto dp = temp_file("moz_r4_dp.pl", ":- module(moz_r4_dp, [op(300, xf, ~)]).\n");
  const auto d3 = temp_file("moz_r4_d3.pl",
                            ":- module(moz_r4_d3, []).\n:- reexport('" + d1 + "').\n"
                            ":- reexport('" + d0 + "').\n:- reexport('" + dp + "').\n");
  const auto d4 = temp_file("moz_r4_d4.pl",
                            ":- module(moz_r4_d4, []).\n:- reexport('" + d3 + "').\n:- reexport('" + d0 + "').\n");
  auto m_dia = mosa::Machine::create();
  mosa_test::check(m_dia->load_program(use_text("moz_r4_dc", "", d4, "")).ok &&
                       succeeds(*m_dia, "moz_r4_dc:current_op(300, xf, ~), \\+ moz_r4_dc:current_op(_, xfx, ~), "
                                        "module_property(moz_r4_d4, exported_operators([op(300, xf, ~), op(0, xfx, ~)]))."),
                   "3-hop diamond reexport with trailing op(0) preserves closed cancellation pair");
  const auto inf = temp_file("moz_r4_inf.pl", ":- module(moz_r4_inf, [op(300, xf, foo), op(0, xf, foo), op(400, xfx, foo)]).\n");
  const auto clr = temp_file("moz_r4_clr.pl", ":- module(moz_r4_clr, [op(300, xf, foo), op(0, xf, foo)]).\n");
  const auto rev = temp_file("moz_r4_rev.pl",
                             ":- module(moz_r4_rev, []).\n:- reexport('" + inf + "').\n:- reexport('" + clr + "').\n");
  auto m_rev = mosa::Machine::create();
  mosa_test::check(m_rev->load_program(":- op(500, yfx, foo).\n:- use_module('" + rev + "').\n").ok &&
                       succeeds(*m_rev, "current_op(400, xfx, foo), "
                                        "module_property(moz_r4_rev, exported_operators([op(400, xfx, foo), op(0, xf, foo)]))."),
                   "reexporting cancelled postfix clear after surviving infix succeeds");
  auto m_ord = mosa::Machine::create();
  mosa_test::check(m_ord->load_program(":- module(moz_r4_ma, []).\n:- op(300, xf, a).\n").ok &&
                       succeeds(*m_ord, "op(300, xf, b), "
                                        "catch(op(450, xfx, [a, b]), error(permission_error(create, operator, a), _), true), "
                                        "catch(op(450, xfx, [a, ',', a]), error(permission_error(create, operator, a), _), true)."),
                   "define_user_ops reports earliest left-to-right culprit across module and user checks");
  auto m_mod_ord = mosa::Machine::create();
  mosa_test::check(m_mod_ord->load_program(":- op(300, xf, a).\n").ok &&
                       !m_mod_ord->load_program(":- module(moz_r4_mb, [op(400, xfx, a), op(500, xfx, ',')]).\n").ok &&
                       mentions(*m_mod_ord, "permission_error(create,operator,a)"),
                   "define_local_ops reports base conflict at index 0 before comma failure at index 1");
}

// BUG-08 R4 High 1: 反対分類正定義の前の op(0, ...) を後続の同指定子 op(0, ...) が落とさない。
void check_leading_zero_guard_export() {
  const auto single =
      temp_file("moz_r5_single.pl", ":- module(moz_r5_single, [op(0, yfx, +), op(300, xf, +), op(0, yfx, +)]).\n");
  auto u_single = mosa::Machine::create();
  mosa_test::check(u_single->load_program(":- use_module('" + single + "').\n").ok &&
                       succeeds(*u_single, "current_op(300, xf, +), \\+ current_op(_, yfx, +), "
                                           "module_property(moz_r5_single, exported_operators([op(300, xf, +), op(0, yfx, +)]))."),
                   "single module leading/trailing op(0) imports into user");
  auto c_single = mosa::Machine::create();
  mosa_test::check(c_single->load_program(use_text("moz_r5_sc", "", single, "")).ok &&
                       succeeds(*c_single, "moz_r5_sc:current_op(300, xf, +), \\+ moz_r5_sc:current_op(_, yfx, +), "
                                           "current_op(500, yfx, +)."),
                   "single module leading/trailing op(0) imports into client module");
  const auto m1 = temp_file("moz_r5_m1.pl", ":- module(moz_r5_m1, [op(0, yfx, +), op(300, xf, +)]).\n");
  const auto m2 = temp_file("moz_r5_m2.pl", ":- module(moz_r5_m2, [op(0, yfx, +)]).\n");
  const auto m3 = temp_file("moz_r5_m3.pl",
                            ":- module(moz_r5_m3, []).\n:- reexport('" + m1 + "').\n:- reexport('" + m2 + "').\n");
  const auto m4 = temp_file("moz_r5_m4.pl",
                            ":- module(moz_r5_m4, []).\n:- reexport('" + m3 + "').\n:- reexport('" + m3 + "').\n");
  const auto m1d = temp_file("moz_r5_m1d.pl",
                             ":- module(moz_r5_m1d, []).\n:- reexport('" + m1 + "').\n:- reexport('" + m1 + "').\n"
                             ":- reexport('" + m1 + "').\n");
  auto u_re = mosa::Machine::create();
  mosa_test::check(u_re->load_program(":- use_module('" + m3 + "').\n").ok &&
                       u_re->load_program(":- use_module('" + m4 + "').\n").ok &&
                       succeeds(*u_re, "current_op(300, xf, +), \\+ current_op(_, yfx, +), "
                                       "module_property(moz_r5_m3, exported_operators([op(300, xf, +), op(0, yfx, +)]))."),
                   "reexport m1 then m2 preserves leading op(0) guard into user");
  auto c_re = mosa::Machine::create();
  mosa_test::check(c_re->load_program(use_text("moz_r5_rc", "", m3, "")).ok &&
                       c_re->load_program(use_text("moz_r5_r4", "", m4, "")).ok &&
                       c_re->load_program(use_text("moz_r5_r1", "", m1d, "")).ok &&
                       succeeds(*c_re, "moz_r5_rc:current_op(300, xf, +), \\+ moz_r5_rc:current_op(_, yfx, +), "
                                       "moz_r5_r4:current_op(300, xf, +), moz_r5_r1:current_op(300, xf, +), "
                                       "module_property(moz_r5_m4, exported_operators([op(300, xf, +), op(0, yfx, +)])), "
                                       "module_property(moz_r5_m1d, exported_operators([op(0, yfx, +), op(300, xf, +)]))."),
                   "reexport m1+m2 and repeated reexports succeed in client modules");
  auto& impl = mosa::engine_impl(*c_re);
  const auto* mod4 = mosa::find_module(impl, impl.atoms.intern("moz_r5_m4"));
  const auto* mod1d = mosa::find_module(impl, impl.atoms.intern("moz_r5_m1d"));
  mosa_test::check(mod4 != nullptr && mod4->export_ops.size() == 3 && mod1d != nullptr && mod1d->export_ops.size() == 2,
                   "repeated reexport export_ops stays bounded");
}

// BUG-08 R4 Low 2: define_user_ops は同分類の別指定子に最終的に置き換わる中間指定子で既存モジュールと誤衝突しない。
void check_define_user_ops_overwritten() {
  const std::array<mosa::OpDef, 2> batch{mosa::OpDef{450, mosa::Specifier::Xfx, "+"},
                                         mosa::OpDef{480, mosa::Specifier::Yfx, "+"}};
  auto ok_m = mosa::Machine::create();
  mosa_test::check(ok_m->load_program(":- module(moz_r5_my, []).\n:- op(0, yfx, +).\n:- op(300, xf, +).\n").ok,
                   "load module masking yfx +");
  const auto ok_fail = mosa::define_user_ops(mosa::engine_impl(*ok_m), batch);
  mosa_test::check(!ok_fail.has_value() &&
                       succeeds(*ok_m, "current_op(480, yfx, +), \\+ current_op(_, xfx, +), "
                                       "findall(P-S, moz_r5_my:current_op(P, S, +), [200-fy, 300-xf])."),
                   "define_user_ops skips overwritten xfx when surviving yfx is masked");
  auto bad_m = mosa::Machine::create();
  mosa_test::check(bad_m->load_program(":- op(500, xfx, +).\n").ok &&
                       bad_m->load_program(":- module(moz_r5_mx, []).\n:- op(0, xfx, +).\n:- op(300, xf, +).\n").ok,
                   "load module masking xfx +");
  const auto bad_fail = mosa::define_user_ops(mosa::engine_impl(*bad_m), batch);
  mosa_test::check(bad_fail.has_value() && bad_fail->index == 1 && bad_fail->result == mosa::OpResult::InfixAndPostfix &&
                       succeeds(*bad_m, "current_op(500, xfx, +), \\+ current_op(_, yfx, +)."),
                   "define_user_ops still rejects unmasked surviving yfx at index 1");
  const std::array<mosa::OpDef, 3> aba{mosa::OpDef{450, mosa::Specifier::Xfx, "+"},
                                       mosa::OpDef{480, mosa::Specifier::Yfx, "+"},
                                       mosa::OpDef{490, mosa::Specifier::Xfx, "+"}};
  mosa_test::check(!mosa::define_user_ops(mosa::engine_impl(*bad_m), aba).has_value() &&
                       succeeds(*bad_m, "current_op(490, xfx, +), \\+ current_op(_, yfx, +)."),
                   "define_user_ops skips intermediate yfx when final surviving xfx is masked");
}

// BUG-08 R4 Low 3: apply_imports は import_ops / add_all 失敗時に target->imports と target->aliased を巻き戻す。
void check_apply_imports_op_rollback() {
  const auto src = temp_file("moz_r5_src.pl", ":- module(moz_r5_src, [src_p/1, op(300, xf, moz_r5_op)]).\nsrc_p(ok).\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->load_program(":- use_module('" + src + "', []).\n").ok &&
                       machine->load_program(":- module(moz_r5_dst, []).\n:- op(400, xfx, moz_r5_op).\n").ok,
                   "prepare conflicting source and target modules");
  auto& impl = mosa::engine_impl(*machine);
  const auto from = impl.atoms.intern("moz_r5_src");
  const auto into = impl.atoms.intern("moz_r5_dst");
  const auto op_fail = mosa::apply_imports(impl, from, into, mosa::ImportSpec{});
  const mosa::Module* dst = mosa::find_module(impl, into);
  mosa_test::check(op_fail.has_value() &&
                       mosa::write_term(impl.heap, impl.operators, *op_fail, {}, {}) ==
                           "permission_error(create,operator,moz_r5_op)" &&
                       dst != nullptr && dst->imports.empty() && !dst->aliased &&
                       machine->query("moz_r5_dst:src_p(_).").kind == mosa::StopKind::Exception,
                   "direct apply_imports rolls back imports on import_ops failure");
  const mosa::ImportSpec bad_alias{mosa::ImportSpec::Kind::Only,
                                   {mosa::Import{impl.atoms.intern("src_p"), 1, impl.atoms.intern("src_alias"), 0, 0},
                                    mosa::Import{impl.atoms.intern("src_p"), 1, impl.atoms.intern("atom"), 0, 0}},
                                   {}};
  const auto add_fail = mosa::apply_imports(impl, from, into, bad_alias);
  dst = mosa::find_module(impl, into);
  mosa_test::check(add_fail.has_value() && dst != nullptr && dst->imports.empty() && !dst->aliased &&
                       machine->query("moz_r5_dst:src_alias(_).").kind == mosa::StopKind::Exception,
                   "apply_imports rolls back imports and aliased on add_all failure");
  const auto tol = temp_file("moz_r5_tol.pl",
                             ":- module(moz_r5_tol, []).\n:- op(400, xfx, moz_r5_op).\n"
                             ":- true.\n:- if(true).\n:- use_module('" + src + "').\n:- endif.\n");
  mosa::TranslationLog log;
  impl.translation = &log;
  const bool tol_ok = machine->consult(tol);
  impl.translation = nullptr;
  const mosa::Module* tol_mod = mosa::find_module(impl, impl.atoms.intern("moz_r5_tol"));
  mosa_test::check(tol_ok && tol_mod != nullptr && tol_mod->imports.empty() && !tol_mod->aliased &&
                       machine->query("moz_r5_tol:src_p(_).").kind == mosa::StopKind::Exception,
                   "tolerated load does not leak imports when import_ops fails");
}

// BUG-08 R5 Medium 1: 正定義で解除した op(0, ...) が後続の異指定子正定義で幽霊公開されない。
void check_cancelled_zero_export_not_leaked() {
  const auto m1 = temp_file("moz_r5_cz1.pl",
                            ":- module(moz_r5_cz1, [op(0, xfx, foo), op(300, xfx, foo), op(400, xfy, foo)]).\n");
  const auto m2 = temp_file(
      "moz_r5_cz2.pl",
      ":- module(moz_r5_cz2, [op(0, xfx, foo), op(300, xfx, foo), op(300, xfy, foo), op(0, xfy, foo)]).\n");
  const auto c2 = temp_file("moz_r5_czc2.pl", ":- module(moz_r5_czc2, []).\n:- use_module('" + m2 + "').\n");
  const auto c3 = temp_file("moz_r5_czc3.pl",
                            ":- module(moz_r5_czc3, []).\n:- use_module('" + m2 + "').\n:- op(300, xf, foo).\n");
  auto machine = mosa::Machine::create();
  mosa_test::check(machine->load_program(":- use_module('" + m1 + "', []).\n:- use_module('" + c2 + "', []).\n").ok,
                   "load cancelled-zero export fixtures");
  mosa_test::check(succeeds(*machine, "module_property(moz_r5_cz1, exported_operators([op(400, xfy, foo)])), "
                                      "module_property(moz_r5_cz2, exported_operators([op(0, xfy, foo)])), "
                                      "op(500, xfx, foo), "
                                      "findall(P-S, moz_r5_cz2:current_op(P, S, foo), [500-xfx]), "
                                      "findall(P-S, moz_r5_czc2:current_op(P, S, foo), [500-xfx])."),
                   "cancelled op(0) is omitted from exported_operators and does not poison importer");
  auto clash = mosa::Machine::create();
  mosa_test::check(clash->load_program(":- use_module('" + c3 + "', []).\n").ok &&
                       succeeds(*clash,
                                "catch(op(500, xfx, foo), error(permission_error(create, operator, foo), _), true), "
                                "\\+ current_op(_, xfx, foo)."),
                   "user op(500, xfx, foo) is rejected when importer has unmasked postfix foo");
}

// BUG-08 R5 Medium 2: :- op/3 指令もリスト全体の型検査を先に行い、拒否時は部分適用を残さない。
void check_op_directive_atomic_and_order() {
  const auto other = temp_file("moz_r5_other.pl", ":- module(moz_r5_other, [calc/1]).\ncalc(X) :- X is 1 + 2.\n");
  const auto main_pl = temp_file("moz_r5_main_dir.pl",
                                 ":- dynamic(flag/0).\n:- assertz(flag).\n"
                                 ":- if(\\+ flag).\n:- op(0, yfx, [+, ',']).\n:- endif.\n"
                                 ":- use_module('" + other + "').\n");
  auto trans = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*trans);
  mosa::TranslationLog log;
  impl.translation = &log;
  const bool ok = trans->consult(main_pl);
  impl.translation = nullptr;
  mosa_test::check(ok && succeeds(*trans, "current_op(500, yfx, +), calc(3)."),
                   "failed :- op/3 directive in tolerated branch does not leak partial deletion");
  const auto mod_pl = temp_file("moz_r5_mod_dir.pl",
                                ":- module(moz_r5_mod_dir, [val/1]).\n:- dynamic(flag/0).\n:- assertz(flag).\n"
                                ":- if(\\+ flag).\n:- op(0, yfx, [+, ',']).\n:- endif.\nval(1 + 2).\n");
  auto mod_t = mosa::Machine::create();
  mosa::TranslationLog mod_log;
  mosa::engine_impl(*mod_t).translation = &mod_log;
  const bool mod_ok = mod_t->consult(mod_pl);
  mosa::engine_impl(*mod_t).translation = nullptr;
  mosa_test::check(mod_ok && succeeds(*mod_t, "moz_r5_mod_dir:current_op(500, yfx, +), moz_r5_mod_dir:val('+'(1, 2))."),
                   "module-local :- op/3 directive in tolerated branch is atomic");
  auto ord = mosa::Machine::create();
  mosa_test::check(succeeds(*ord, "set_prolog_flag(message_language, en).") &&
                       !ord->load_program(":- op(500, xfx, [',', 123]).\n").ok && mentions(*ord, "atom") &&
                       !ord->load_program(":- op(0, yfx, [+, 123]).\n").ok && succeeds(*ord, "current_op(500, yfx, +)."),
                   ":- op/3 checks atom types across the whole list before permission errors");
}

// BUG-08 R5 Low 1: :- reexport/1 が add_reexports で失敗したとき、直前の apply_imports の取り込みと演算子を戻す。
void check_reexport_rollback_on_failure() {
  const auto ra2 = temp_file("moz_r5_ra2.pl",
                             ":- module(moz_r5_ra2, [ra_pred/1, op(400, xfx, moz_r5_bad)]).\n"
                             ":- op(0, xfx, moz_r5_bad).\nra_pred(42).\n");
  const auto reexp = temp_file("moz_r5_reexp.pl",
                               ":- module(moz_r5_reexp, [op(300, xf, moz_r5_bad)]).\n"
                               ":- use_module('" + ra2 + "', []).\n:- op(0, xf, moz_r5_bad).\n"
                               ":- dynamic(flag/0).\n:- assertz(flag).\n"
                               ":- if(\\+ flag).\n:- reexport('" + ra2 + "').\n:- endif.\n"
                               ":- dynamic(ra_pred/1).\nra_pred(1).\n");
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  mosa::TranslationLog log;
  impl.translation = &log;
  const bool ok = machine->consult(reexp);
  impl.translation = nullptr;
  const mosa::Module* mod = mosa::find_module(impl, impl.atoms.intern("moz_r5_reexp"));
  mosa_test::check(ok && mod != nullptr && mod->imports.empty() && !mod->aliased &&
                       succeeds(*machine, "moz_r5_reexp:ra_pred(1), \\+ moz_r5_reexp:current_op(_, xfx, moz_r5_bad)."),
                   "failed :- reexport in tolerated branch rolls back apply_imports predicates and ops");
}

// BUG-08 R5 Low 2: define_user_ops は最終生存指定子でも衝突するモジュールに対して最左の衝突添字を報告する。
void check_define_user_ops_surviving_culprit() {
  const std::array<mosa::OpDef, 3> batch{mosa::OpDef{450, mosa::Specifier::Xfx, "a"},
                                         mosa::OpDef{500, mosa::Specifier::Xfx, ","},
                                         mosa::OpDef{480, mosa::Specifier::Yfx, "a"}};
  auto unmasked = mosa::Machine::create();
  mosa_test::check(unmasked->load_program(":- module(moz_r5_um, []).\n:- op(300, xf, a).\n").ok,
                   "load module with unmasked postfix a");
  const auto um_fail = mosa::define_user_ops(mosa::engine_impl(*unmasked), batch);
  mosa_test::check(um_fail.has_value() && um_fail->index == 0 && um_fail->result == mosa::OpResult::InfixAndPostfix,
                   "define_user_ops reports index 0 when surviving yfx also conflicts with module");
  auto masked = mosa::Machine::create();
  mosa_test::check(masked->load_program(":- module(moz_r5_my2, []).\n:- op(0, yfx, a).\n:- op(300, xf, a).\n").ok,
                   "load module masking surviving yfx a");
  const auto my_fail = mosa::define_user_ops(mosa::engine_impl(*masked), batch);
  mosa_test::check(my_fail.has_value() && my_fail->index == 1 && my_fail->result == mosa::OpResult::ModifyComma,
                   "define_user_ops skips index 0 when surviving yfx is masked and fails at comma index 1");
}

// BUG-08 R6 Medium 1: declare_module は公開演算子の検証に失敗したとき既存モジュールやファイル対応を壊さない。
void check_declare_module_op_failure_atomic() {
  const auto good = temp_file("moz_r6_good.pl", ":- module(moz_r6_shared, [good_p/1]).\ngood_p(42).\n");
  const auto hijack = temp_file("moz_r6_hijack.pl",
                                ":- module(moz_r6_shared, [bad_p/1, op(300, xf, +)]).\nbad_p(99).\n");
  const auto ghost = temp_file("moz_r6_ghost.pl", ":- module(moz_r6_ghost, [op(300, xf, +)]).\n");
  const auto client = temp_file("moz_r6_client.pl",
                                ":- module(moz_r6_client, [run_client/1]).\n"
                                ":- use_module('" + good + "', [good_p/1]).\nrun_client(X) :- good_p(X).\n");
  const auto main_pl = temp_file("moz_r6_main.pl",
                                 ":- use_module('" + good + "').\n:- dynamic(flag/0).\n:- assertz(flag).\n"
                                 ":- if(\\+ flag).\n:- use_module('" + hijack + "').\n"
                                 ":- use_module('" + ghost + "').\n:- endif.\n:- use_module('" + client + "').\n");
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  mosa::TranslationLog log;
  impl.translation = &log;
  const bool ok = machine->consult(main_pl);
  impl.translation = nullptr;
  const mosa::Module* shared = mosa::find_module(impl, impl.atoms.intern("moz_r6_shared"));
  const mosa::Module* phantom = mosa::find_module(impl, impl.atoms.intern("moz_r6_ghost"));
  mosa_test::check(ok && shared != nullptr && shared->file.find("moz_r6_good.pl") != std::string::npos &&
                       shared->exports.size() == 1 && phantom == nullptr &&
                       succeeds(*machine, "run_client(42), moz_r6_shared:good_p(42).") &&
                       machine->query("moz_r6_shared:bad_p(_).").kind == mosa::StopKind::Exception,
                   "failed declare_module export_ops in tolerated branch keeps existing module and adds no ghost");
}

// BUG-08 R6 Low 1: 到達不能なバッチ内失敗（反対分類衝突等）を飛び越えて消去・置換扱いしない。
void check_batch_unreachable_failure_cutoff() {
  auto loc = mosa::Machine::create();
  mosa_test::check(loc->load_program(":- op(300, xf, a).\n:- op(300, xf, b).\n").ok &&
                       !loc->load_program(":- module(moz_r6_bad, [op(450, xfx, a), op(450, xfx, b), "
                                          "op(300, xf, a), op(0, xfx, a)]).\n")
                            .ok &&
                       mentions(*loc, "permission_error(create,operator,a)"),
                   "define_local_ops reports index 0 culprit a when later op(0) is unreachable");
  auto masked = mosa::Machine::create();
  mosa_test::check(masked->load_program(":- module(moz_r6_my, []).\n:- op(0, yfx, a).\n:- op(300, xf, a).\n").ok,
                   "load module masking yfx a");
  const std::array<mosa::OpDef, 4> clash_before{
      mosa::OpDef{450, mosa::Specifier::Xfx, "a"}, mosa::OpDef{500, mosa::Specifier::Xfx, ","},
      mosa::OpDef{300, mosa::Specifier::Xf, "a"}, mosa::OpDef{480, mosa::Specifier::Yfx, "a"}};
  const auto f1 = mosa::define_user_ops(mosa::engine_impl(*masked), clash_before);
  mosa_test::check(f1.has_value() && f1->index == 0 && f1->result == mosa::OpResult::InfixAndPostfix,
                   "define_user_ops stops surviving scan before intra-batch infix/postfix clash");
  const std::array<mosa::OpDef, 4> clash_after{
      mosa::OpDef{450, mosa::Specifier::Xfx, "a"}, mosa::OpDef{480, mosa::Specifier::Yfx, "a"},
      mosa::OpDef{500, mosa::Specifier::Xfx, ","}, mosa::OpDef{300, mosa::Specifier::Xf, "a"}};
  const auto f2 = mosa::define_user_ops(mosa::engine_impl(*masked), clash_after);
  mosa_test::check(f2.has_value() && f2->index == 0 && f2->result == mosa::OpResult::InfixAndPostfix,
                   "define_user_ops does not treat aborted override sequence as surviving");
}

// BUG-08 R7 Low 1: merge_export_ops は反対分類 op(0) との順序制約と異指定子の明示マスク解除作用を保つ。
void check_export_order_warp_and_mask_cancel() {
  const auto warp = temp_file("moz_r7_warp.pl",
                              ":- module(moz_r7_warp, [op(400, xfx, r7_w), op(0, xf, r7_w), op(450, yfx, r7_w)]).\n");
  const auto warp2 = temp_file("moz_r7_warp2.pl",
                               ":- module(moz_r7_warp2, [op(400, xfx, r7_w2), op(0, xf, r7_w2), op(450, xfx, r7_w2)]).\n");
  auto m_warp = mosa::Machine::create();
  mosa_test::check(!m_warp->load_program(":- module(moz_r7_cw, []).\n:- op(300, xf, r7_w).\n:- use_module('" + warp + "').\n").ok &&
                       mentions(*m_warp, "permission_error(create,operator,r7_w)"),
                   "infix before op(0, xf, ...) still conflicts even when later overwritten by yfx");
  mosa_test::check(!m_warp->load_program(":- module(moz_r7_cw2, []).\n:- op(300, xf, r7_w2).\n:- use_module('" + warp2 + "').\n").ok &&
                       mentions(*m_warp, "permission_error(create,operator,r7_w2)"),
                   "infix before op(0, xf, ...) still conflicts even when later overwritten by same xfx");
  mosa_test::check(m_warp->load_program(use_text("moz_r7_ok", "", warp, "")).ok &&
                       succeeds(*m_warp, "moz_r7_ok:current_op(450, yfx, r7_w), "
                                         "module_property(moz_r7_warp, exported_operators([op(0, xf, r7_w), op(450, yfx, r7_w)]))."),
                   "warp module still imports cleanly into clean module and reports effective exported_operators");
  const auto ma = temp_file("moz_r7_ma.pl", ":- module(moz_r7_ma, [op(300, xfx, r7_f)]).\n");
  const auto mb = temp_file("moz_r7_mb.pl", ":- module(moz_r7_mb, [op(450, yfx, r7_f), op(0, yfx, r7_f)]).\n");
  const auto mre = temp_file("moz_r7_mre.pl",
                             ":- module(moz_r7_mre, []).\n:- reexport('" + ma + "').\n:- reexport('" + mb + "').\n");
  const auto mrep = temp_file("moz_r7_mrep.pl",
                              ":- module(moz_r7_mrep, []).\n:- reexport('" + mre + "').\n"
                              ":- reexport('" + mre + "').\n:- reexport('" + mre + "').\n");
  const auto msingle = temp_file("moz_r7_msingle.pl",
                                 ":- module(moz_r7_msingle, [op(300, xfx, r7_f), op(450, yfx, r7_f), op(0, yfx, r7_f)]).\n");
  auto m_mask = mosa::Machine::create();
  mosa_test::check(
      m_mask->load_program(":- module(moz_r7_cseq, []).\n:- op(0, xfx, r7_f).\n:- use_module('" + ma + "').\n:- use_module('" + mb + "').\n").ok &&
          m_mask->load_program(":- module(moz_r7_cmrg, []).\n:- op(0, xfx, r7_f).\n:- use_module('" + mre + "').\n").ok &&
          m_mask->load_program(":- module(moz_r7_csng, []).\n:- op(0, xfx, r7_f).\n:- use_module('" + msingle + "').\n").ok &&
          m_mask->load_program(":- use_module('" + mrep + "', []).\n").ok &&
          succeeds(*m_mask, "op(500, xfx, r7_f), "
                            "findall(P-T, moz_r7_cseq:current_op(P, T, r7_f), [500-xfx]), "
                            "findall(P-T, moz_r7_cmrg:current_op(P, T, r7_f), [500-xfx]), "
                            "findall(P-T, moz_r7_csng:current_op(P, T, r7_f), [500-xfx]), "
                            "module_property(moz_r7_mre, exported_operators([op(0, yfx, r7_f)])), "
                            "module_property(moz_r7_msingle, exported_operators([op(0, yfx, r7_f)]))."),
      "merged reexport and single export preserve explicit op(0, xfx) mask cancellation");
  auto& impl = mosa::engine_impl(*m_mask);
  const auto* rep_mod = mosa::find_module(impl, impl.atoms.intern("moz_r7_mrep"));
  mosa_test::check(rep_mod != nullptr && rep_mod->export_ops.size() <= 4,
                   "repeated reexport of overridden cleared span stays bounded");
}

// BUG-08 R8 Medium 1 & 2: 未閉鎖スパン内の誤閉鎖と reexport による反対分類衝突の消失を防ぐ。
void check_r8_export_span_and_reexport_conflicts() {
  const auto f1 = temp_file(
      "moz_r8_f1.pl",
      ":- module(moz_r8_f1, [op(450, yfx, r8_w1), op(0, xf, r8_w1), op(300, xfx, r8_w1), "
      "op(300, xfy, r8_w1), op(0, xfx, r8_w1), op(450, xfy, r8_w1)]).\n");
  auto m1 = mosa::Machine::create();
  mosa_test::check(!m1->load_program(":- module(moz_r8_c1, []).\n:- op(300, xf, r8_w1).\n:- use_module('" + f1 + "').\n").ok &&
                       mentions(*m1, "permission_error(create,operator,r8_w1)") &&
                       m1->load_program(use_text("moz_r8_c1ok", "", f1, "")).ok &&
                       succeeds(*m1, "moz_r8_c1ok:current_op(450, xfy, r8_w1), "
                                     "module_property(moz_r8_f1, exported_operators("
                                     "[op(0, xf, r8_w1), op(0, xfx, r8_w1), op(450, xfy, r8_w1)]))."),
                   "R8 M1: open span deletion does not fabricate false closed span");
  const auto f2a = temp_file("moz_r8_f2a.pl", ":- module(moz_r8_f2a, [op(450, xfx, r8_w2), op(0, yf, r8_w2)]).\n");
  const auto f2b = temp_file("moz_r8_f2b.pl", ":- module(moz_r8_f2b, [op(300, yf, r8_w2), op(0, yf, r8_w2)]).\n");
  const auto f2re = temp_file("moz_r8_f2re.pl",
                              ":- module(moz_r8_f2re, []).\n:- reexport('" + f2a + "').\n:- reexport('" + f2b + "').\n");
  auto m2 = mosa::Machine::create();
  mosa_test::check(!m2->load_program(":- module(moz_r8_c2, []).\n:- op(200, yf, r8_w2).\n:- use_module('" + f2re + "').\n").ok &&
                       mentions(*m2, "permission_error(create,operator,r8_w2)"),
                   "R8 M2-A: reexport preserves unguarded leading infix conflict");
  const auto f2ma = temp_file("moz_r8_f2ma.pl", ":- module(moz_r8_f2ma, [op(0, yf, r8_w2m), op(450, xfx, r8_w2m)]).\n");
  const auto f2mb = temp_file("moz_r8_f2mb.pl",
                              ":- module(moz_r8_f2mb, [op(300, yf, r8_w2m), op(300, xf, r8_w2m), op(0, xf, r8_w2m)]).\n");
  const auto f2mre = temp_file("moz_r8_f2mre.pl",
                               ":- module(moz_r8_f2mre, []).\n:- reexport('" + f2ma + "').\n:- reexport('" + f2mb + "').\n");
  auto m2m = mosa::Machine::create();
  mosa_test::check(!m2m->load_program(":- module(moz_r8_c2m, []).\n:- op(200, xf, r8_w2m).\n:- use_module('" + f2mre + "').\n").ok &&
                       mentions(*m2m, "permission_error(create,operator,r8_w2m)") &&
                       m2m->load_program(use_text("moz_r8_c2mok", "", f2mre, "")).ok &&
                       succeeds(*m2m, "catch(op(200, yf, r8_w2m), error(permission_error(create, operator, r8_w2m), _), true)."),
                   "R8 M2-A: multi-specifier unmask leaves yf unmasked and rejects 200 xf");
  const auto f2b1 = temp_file(
      "moz_r8_f2b1.pl",
      ":- module(moz_r8_f2b1, [op(300, xfy, r8_w2b), op(0, xfy, r8_w2b), op(450, xfx, r8_w2b), op(0, yf, r8_w2b)]).\n");
  const auto f2bre = temp_file("moz_r8_f2bre.pl",
                               ":- module(moz_r8_f2bre, []).\n:- reexport('" + f2b1 + "').\n:- reexport('" + f2b1 + "').\n");
  auto m2b = mosa::Machine::create();
  mosa_test::check(m2b->load_program(":- use_module('" + f2bre + "', []).\n").ok &&
                       !m2b->load_program(":- module(moz_r8_c2b, []).\n:- op(200, yf, r8_w2b).\n:- use_module('" + f2bre + "').\n").ok &&
                       mentions(*m2b, "permission_error(create,operator,r8_w2b)"),
                   "R8 M2-B: repeated reexport does not close unguarded infix");
  auto& impl = mosa::engine_impl(*m2b);
  const auto* bre_mod = mosa::find_module(impl, impl.atoms.intern("moz_r8_f2bre"));
  mosa_test::check(bre_mod != nullptr && bre_mod->export_ops.size() <= 6,
                   "R8 M2-B: repeated reexport stays bounded");
}

// BUG-08 R8 Low 1 & 2: exported_operators(L) の実効順と複数名バッチの最左 culprit 順を保つ。
void check_r8_export_visible_and_culprit_order() {
  const auto f3 = temp_file(
      "moz_r8_f3.pl",
      ":- module(moz_r8_f3, [op(450, xfx, r8_w3), op(450, xfy, r8_w3), op(0, xfy, r8_w3), "
      "op(450, yf, r8_w3), op(0, yf, r8_w3), op(450, xfx, r8_w3), op(450, xfy, r8_w3), op(0, xfy, r8_w3)]).\n");
  const auto f3re = temp_file("moz_r8_f3re.pl",
                              ":- module(moz_r8_f3re, []).\n:- reexport('" + f3 + "').\n:- reexport('" + f3 + "').\n"
                              ":- reexport('" + f3 + "').\n");
  auto m3 = mosa::Machine::create();
  mosa_test::check(m3->load_program(":- use_module('" + f3re + "', []).\n").ok &&
                       succeeds(*m3, "module_property(moz_r8_f3, exported_operators([op(0, yf, r8_w3), op(0, xfy, r8_w3)])), "
                                     "module_property(moz_r8_f3re, exported_operators([op(0, yf, r8_w3), op(0, xfy, r8_w3)]))."),
                   "R8 L1: duplicate closed spans preserve latest effective exported_operators order");
  auto& impl = mosa::engine_impl(*m3);
  const auto* f3re_mod = mosa::find_module(impl, impl.atoms.intern("moz_r8_f3re"));
  mosa_test::check(f3re_mod != nullptr && f3re_mod->export_ops.size() <= 6,
                   "R8 L1: repeated reexport of duplicate closed spans stays bounded");
  const auto f4 = temp_file("moz_r8_f4.pl",
                            ":- module(moz_r8_f4, [op(450, xf, r8_a4), op(300, xfx, r8_b4), op(300, xf, r8_a4)]).\n");
  auto m4_loc = mosa::Machine::create();
  mosa_test::check(!m4_loc->load_program(":- module(moz_r8_c4, []).\n:- op(200, xfy, r8_a4).\n"
                                         ":- op(200, xf, r8_b4).\n:- use_module('" + f4 + "').\n")
                        .ok &&
                       mentions(*m4_loc, "permission_error(create,operator,r8_a4)") &&
                       m4_loc->load_program(use_text("moz_r8_c4ok", "", f4, "")).ok &&
                       succeeds(*m4_loc, "module_property(moz_r8_f4, exported_operators([op(300, xfx, r8_b4), op(300, xf, r8_a4)]))."),
                   "R8 L2: client import reports leftmost culprit r8_a4 while exported_operators keeps final order");
  auto m4_usr = mosa::Machine::create();
  mosa_test::check(m4_usr->load_program(":- op(200, xfy, r8_a4).\n:- op(200, xf, r8_b4).\n").ok &&
                       !m4_usr->load_program(":- use_module('" + f4 + "').\n").ok &&
                       mentions(*m4_usr, "permission_error(create,operator,r8_a4)"),
                   "R8 L2: user import reports leftmost culprit r8_a4");
}

// BUG-08 R9 Medium 1 & Low 2: グループ化多段 reexport の途中閉鎖昇格・反対分類保護と自己エイリアシング保護。
void check_r9_grouped_reexport_and_self_alias() {
  const auto check_group = [](std::string_view tag, std::string_view m1_body, std::string_view m2_body,
                              std::string_view m4_body, std::string_view exp_ops) {
    const std::string pfx = "moz_r9_" + std::string{tag};
    const auto f1 = temp_file(pfx + "_1.pl", ":- module(" + pfx + "_1, [" + std::string{m1_body} + "]).\n");
    const auto f2 = temp_file(pfx + "_2.pl", ":- module(" + pfx + "_2, [" + std::string{m2_body} + "]).\n");
    const auto f4 = temp_file(pfx + "_4.pl", ":- module(" + pfx + "_4, [" + std::string{m4_body} + "]).\n");
    const auto f24 = temp_file(pfx + "_24.pl", ":- module(" + pfx + "_24, []).\n:- reexport('" + f2 + "').\n:- reexport('" + f4 + "').\n");
    const auto fq = temp_file(pfx + "_q.pl", ":- module(" + pfx + "_q, []).\n:- reexport('" + f1 + "').\n:- reexport('" + f24 + "').\n");
    auto m = mosa::Machine::create();
    const bool ok_dia = m->load_program(use_text(pfx + "_dc", "", f2, "") + ":- use_module('" + fq + "').\n").ok;
    const bool ok_cli = m->load_program(":- module(" + pfx + "_cq, []).\n:- op(200, xf, " + pfx + ").\n:- use_module('" + fq + "').\n").ok;
    mosa_test::check(ok_dia && ok_cli && succeeds(*m, std::string{exp_ops}), "R9 M1 grouped reexport " + std::string{tag});
  };
  check_group("yfx", "op(400, xfx, moz_r9_yfx)", "op(0, xfx, moz_r9_yfx), op(300, xf, moz_r9_yfx)",
              "op(0, xf, moz_r9_yfx), op(450, yfx, moz_r9_yfx)",
              "moz_r9_yfx_cq:current_op(450, yfx, moz_r9_yfx), "
              "module_property(moz_r9_yfx_24, exported_operators([op(0, xfx, moz_r9_yfx), op(0, xf, moz_r9_yfx), op(450, yfx, moz_r9_yfx)])).");
  check_group("same", "op(400, xfx, moz_r9_same)", "op(0, xfx, moz_r9_same), op(300, xf, moz_r9_same)",
              "op(0, xf, moz_r9_same), op(450, xfx, moz_r9_same)",
              "moz_r9_same_cq:current_op(450, xfx, moz_r9_same), "
              "module_property(moz_r9_same_24, exported_operators([op(0, xf, moz_r9_same), op(450, xfx, moz_r9_same)])).");
  check_group("pl", "op(400, xfx, moz_r9_pl)", "op(0, xfx, moz_r9_pl)",
              "op(0, xf, moz_r9_pl), op(450, xfx, moz_r9_pl)",
              "moz_r9_pl_cq:current_op(450, xfx, moz_r9_pl), "
              "module_property(moz_r9_pl_24, exported_operators([op(0, xf, moz_r9_pl), op(450, xfx, moz_r9_pl)])).");
  check_group("ovr", "op(400, xfx, moz_r9_ovr)", "op(420, yfx, moz_r9_ovr), op(0, yfx, moz_r9_ovr), op(300, xf, moz_r9_ovr)",
              "op(0, xf, moz_r9_ovr), op(450, yfx, moz_r9_ovr)",
              "moz_r9_ovr_cq:current_op(450, yfx, moz_r9_ovr), "
              "module_property(moz_r9_ovr_24, exported_operators([op(0, xf, moz_r9_ovr), op(450, yfx, moz_r9_ovr)])).");
  auto same_vec = [](const std::vector<mosa::ExportOp>& a, const std::vector<mosa::ExportOp>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
      if (a[i].cleared != b[i].cleared || a[i].def.priority != b[i].def.priority ||
          a[i].def.specifier != b[i].def.specifier || a[i].def.name != b[i].def.name) return false;
    }
    return true;
  };
  const std::array<mosa::OpDef, 3> seed{
      mosa::OpDef{400, mosa::Specifier::Xfx, "self_a"}, mosa::OpDef{0, mosa::Specifier::Xfx, "self_a"},
      mosa::OpDef{300, mosa::Specifier::Xfx, "self_a"}};
  std::vector<mosa::ExportOp> v_self = mosa::make_export_ops(seed);
  v_self.shrink_to_fit();
  std::vector<mosa::ExportOp> v_ref = v_self;
  const std::vector<mosa::ExportOp> v_copy = v_ref;
  mosa::merge_export_ops(v_self, v_self);
  mosa::merge_export_ops(v_ref, v_copy);
  mosa_test::check(same_vec(v_self, v_ref), "R9 L2: merge_export_ops(v, v) matches copied merge");
  std::vector<mosa::ExportOp> sub_self = mosa::make_export_ops(seed);
  sub_self.shrink_to_fit();
  std::vector<mosa::ExportOp> sub_ref = sub_self;
  const std::vector<mosa::ExportOp> sub_copy(sub_ref.begin() + 1, sub_ref.end());
  mosa::merge_export_ops(sub_self, std::span<const mosa::ExportOp>(sub_self).subspan(1));
  mosa::merge_export_ops(sub_ref, sub_copy);
  mosa_test::check(same_vec(sub_self, sub_ref), "R9 L2: merge_export_ops overlapping subspan matches copied merge");
}

// BUG-08 R9 Medium 2: 大規模 module/2 公開演算子列でも compact_export_ops と visible_export_ops が O(N) で完了する。
void check_r9_export_ops_linear_scale() {
  std::vector<mosa::OpDef> rep(5000, mosa::OpDef{500, mosa::Specifier::Xfx, "rep_a"});
  std::vector<mosa::ExportOp> rep_ops;
  mosa::merge_export_ops(rep_ops, mosa::make_export_ops(rep));
  mosa_test::check(rep_ops.size() == 1 && mosa::visible_export_ops(rep_ops).size() == 1,
                   "R9 M2: 5000 repeated entries compact to 1");
  std::vector<mosa::OpDef> mixed;
  mixed.reserve(2500);
  std::string exports_text;
  for (int i = 0; i < 2000; ++i) {
    const std::string name = "moz_r9_d" + std::to_string(i);
    mixed.push_back(mosa::OpDef{500, mosa::Specifier::Xfx, name});
    if (i > 0) exports_text += ", ";
    exports_text += "op(500, xfx, " + name + ")";
  }
  for (int i = 0; i < 500; ++i) {
    mixed.push_back(mosa::OpDef{500, mosa::Specifier::Xfx, "rep_a"});
    exports_text += ", op(500, xfx, rep_a)";
  }
  std::vector<mosa::ExportOp> mixed_ops;
  mosa::merge_export_ops(mixed_ops, mosa::make_export_ops(mixed));
  mosa_test::check(mixed_ops.size() == 2001 && mosa::visible_export_ops(mixed_ops).size() == 2001,
                   "R9 M2: 2000 distinct + 500 repeated entries compact to 2001");
  auto m = mosa::Machine::create();
  mosa_test::check(m->load_program(":- module(moz_r9_scale, [" + exports_text + "]).\n").ok &&
                       succeeds(*m, "module_property(moz_r9_scale, exported_operators(L)), length(L, 2001)."),
                   "R9 M2: load_program handles 2000 distinct + 500 repeated exported operators");
}

}  // namespace

int main() {
  check_exported_zero_operator();
  check_user_op_with_masked_module();
  check_reexport_zero_order();
  check_reimport_and_diamond_ops();
  check_exported_op_dedup_and_rejections();
  check_reexport_merge_and_culprit_order();
  check_leading_zero_guard_export();
  check_define_user_ops_overwritten();
  check_apply_imports_op_rollback();
  check_cancelled_zero_export_not_leaked();
  check_op_directive_atomic_and_order();
  check_reexport_rollback_on_failure();
  check_define_user_ops_surviving_culprit();
  check_declare_module_op_failure_atomic();
  check_batch_unreachable_failure_cutoff();
  check_export_order_warp_and_mask_cancel();
  check_r8_export_span_and_reexport_conflicts();
  check_r8_export_visible_and_culprit_order();
  check_r9_grouped_reexport_and_self_alias();
  check_r9_export_ops_linear_scale();
  return mosa_test::failures();
}
