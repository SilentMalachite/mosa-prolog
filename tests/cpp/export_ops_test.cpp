// 公開演算子正規形（ExportOpSet）の代数則・マスク解除・グループ化 reexport・大規模性能テスト（module_ops_test から分割）。
#include "harness.hpp"
#include "../../src/machine/internal.hpp"
#include "../../src/module/module.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"

#include <array>
#include <filesystem>
#include <fstream>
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

bool same_export_set(const mosa::ExportOpSet& a, const mosa::ExportOpSet& b) {
  if (a.visible.size() != b.visible.size() || a.effects.size() != b.effects.size()) return false;
  for (std::size_t i = 0; i < a.visible.size(); ++i) {
    if (a.visible[i].priority != b.visible[i].priority || a.visible[i].specifier != b.visible[i].specifier ||
        a.visible[i].name != b.visible[i].name) {
      return false;
    }
  }
  for (std::size_t i = 0; i < a.effects.size(); ++i) {
    if (a.effects[i].name != b.effects[i].name || a.effects[i].wiped != b.effects[i].wiped ||
        a.effects[i].unmask != b.effects[i].unmask) {
      return false;
    }
  }
  return true;
}

// 並列実行時に module_ops_test 等と衝突しないよう専用の一時ディレクトリを使う。
std::string temp_file(std::string_view name, std::string_view text) {
  const std::filesystem::path dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "export_ops";
  std::filesystem::create_directories(dir);
  const auto path = dir / mosa::path_from_utf8(name);
  std::ofstream{path, std::ios::binary} << text;
  return mosa::utf8_from_path(path);
}

std::string use_text(std::string_view module, std::string_view before, const std::string& file,
                     std::string_view after) {
  return ":- module(" + std::string{module} + ", []).\n" + std::string{before} + ":- use_module('" + file + "'" +
         std::string{after} + ").\n";
}

// 案A: ExportOpSet のべき等性・自己エイリアス・結合律・深層ダイヤモンド有界性・通常正定義の effects 空性を検証する。
void check_canonical_export_ops_algebra() {
  const std::array<mosa::OpDef, 2> raw_a{mosa::OpDef{400, mosa::Specifier::Xfx, "alg"},
                                           mosa::OpDef{0, mosa::Specifier::Xfx, "alg"}};
  const std::array<mosa::OpDef, 2> raw_b{mosa::OpDef{420, mosa::Specifier::Yfx, "alg"},
                                           mosa::OpDef{0, mosa::Specifier::Yf, "alg"}};
  const std::array<mosa::OpDef, 2> raw_c{mosa::OpDef{0, mosa::Specifier::Yfx, "alg"},
                                           mosa::OpDef{300, mosa::Specifier::Xf, "alg"}};
  const mosa::ExportOpSet sa = mosa::make_export_ops(raw_a);
  const mosa::ExportOpSet sb = mosa::make_export_ops(raw_b);
  const mosa::ExportOpSet sc = mosa::make_export_ops(raw_c);
  mosa::ExportOpSet self_merged = sa;
  mosa::merge_export_ops(self_merged, self_merged);
  mosa::ExportOpSet copy_merged = sa;
  mosa::merge_export_ops(copy_merged, sa);
  mosa_test::check(same_export_set(self_merged, sa) && same_export_set(copy_merged, sa),
                   "ExportOpSet merge is idempotent and self-alias safe");
  mosa::ExportOpSet ab = sa;
  mosa::merge_export_ops(ab, sb);
  mosa::ExportOpSet lhs = ab;
  mosa::merge_export_ops(lhs, sc);
  mosa::ExportOpSet bc = sb;
  mosa::merge_export_ops(bc, sc);
  mosa::ExportOpSet rhs = sa;
  mosa::merge_export_ops(rhs, bc);
  mosa_test::check(same_export_set(lhs, rhs), "ExportOpSet merge is associative on visible and effects");
  const std::array<mosa::OpDef, 2> plain{mosa::OpDef{500, mosa::Specifier::Xfx, "p1"},
                                           mosa::OpDef{300, mosa::Specifier::Xf, "p2"}};
  mosa_test::check(mosa::make_export_ops(plain).effects.empty(),
                   "plain positive exports produce empty residual effects");
  mosa::ExportOpSet dag = lhs;
  for (int depth = 0; depth < 30; ++depth) {
    mosa::ExportOpSet next = dag;
    mosa::merge_export_ops(next, dag);
    dag = std::move(next);
  }
  mosa_test::check(dag.visible.size() <= 7 && dag.effects.size() <= 1 && same_export_set(dag, lhs),
                   "depth-30 diamond merge stays bounded and unchanged");
}

// make_export_ops が未検証の無効バッチ（範囲外指定子・優先度・禁止名・列内衝突）を安全に空集合へ倒すことを検証する。
void check_make_export_ops_defensive_guards() {
  const std::array<mosa::OpDef, 1> bad_spec_hi{mosa::OpDef{500, static_cast<mosa::Specifier>(99), "bs"}};
  const std::array<mosa::OpDef, 1> bad_spec_lo{mosa::OpDef{500, static_cast<mosa::Specifier>(-1), "bs"}};
  const std::array<mosa::OpDef, 1> bad_prio_lo{mosa::OpDef{-1, mosa::Specifier::Xfx, "bp"}};
  const std::array<mosa::OpDef, 1> bad_prio_hi{mosa::OpDef{1201, mosa::Specifier::Xfx, "bp"}};
  const std::array<mosa::OpDef, 1> bad_comma_p{mosa::OpDef{1000, mosa::Specifier::Xfy, ","}};
  const std::array<mosa::OpDef, 1> bad_comma_z{mosa::OpDef{0, mosa::Specifier::Xfy, ","}};
  const std::array<mosa::OpDef, 1> bad_empty_l{mosa::OpDef{500, mosa::Specifier::Xfx, "[]"}};
  const std::array<mosa::OpDef, 1> bad_empty_b{mosa::OpDef{500, mosa::Specifier::Xfx, "{}"}};
  const std::array<mosa::OpDef, 1> bad_bar_lo{mosa::OpDef{500, mosa::Specifier::Xfx, "|"}};
  const std::array<mosa::OpDef, 1> bad_bar_pre{mosa::OpDef{1100, mosa::Specifier::Fx, "|"}};
  const std::array<mosa::OpDef, 1> bad_bar_post{mosa::OpDef{1100, mosa::Specifier::Xf, "|"}};
  const std::array<mosa::OpDef, 2> bad_clash{mosa::OpDef{500, mosa::Specifier::Xfx, "cl"},
                                             mosa::OpDef{300, mosa::Specifier::Xf, "cl"}};
  const std::array<mosa::OpDef, 3> bad_clash_mid{mosa::OpDef{500, mosa::Specifier::Xfx, "cl"},
                                                 mosa::OpDef{0, mosa::Specifier::Yfx, "cl"},
                                                 mosa::OpDef{300, mosa::Specifier::Xf, "cl"}};
  mosa_test::check(
      mosa::make_export_ops(bad_spec_hi).empty() && mosa::make_export_ops(bad_spec_lo).empty() &&
          mosa::make_export_ops(bad_prio_lo).empty() && mosa::make_export_ops(bad_prio_hi).empty() &&
          mosa::make_export_ops(bad_comma_p).empty() && mosa::make_export_ops(bad_comma_z).empty() &&
          mosa::make_export_ops(bad_empty_l).empty() && mosa::make_export_ops(bad_empty_b).empty() &&
          mosa::make_export_ops(bad_bar_lo).empty() && mosa::make_export_ops(bad_bar_pre).empty() &&
          mosa::make_export_ops(bad_bar_post).empty() && mosa::make_export_ops(bad_clash).empty() &&
          mosa::make_export_ops(bad_clash_mid).empty(),
      "make_export_ops rejects invalid or conflicting unvalidated batches safely");
  const std::array<mosa::OpDef, 1> bar_ok{mosa::OpDef{1100, mosa::Specifier::Xfy, "|"}};
  const std::array<mosa::OpDef, 1> bar_zero{mosa::OpDef{0, mosa::Specifier::Xfx, "|"}};
  const std::array<mosa::OpDef, 3> cleared_ok{mosa::OpDef{500, mosa::Specifier::Xfx, "ok"},
                                              mosa::OpDef{0, mosa::Specifier::Xfx, "ok"},
                                              mosa::OpDef{300, mosa::Specifier::Xf, "ok"}};
  const auto r1 = mosa::make_export_ops(bar_ok);
  const auto r2 = mosa::make_export_ops(bar_zero);
  const auto r3 = mosa::make_export_ops(cleared_ok);
  mosa_test::check(r1.visible.size() == 1 && r1.effects.empty() && r2.visible.size() == 1 && r2.effects.empty() &&
                       r3.visible.size() == 2 && r3.effects.size() == 1,
                   "make_export_ops accepts valid boundary batches");
}

// 案A: 明示マスク解除効果（unmask）の保持と、取り込み時に既存の基底演算子がある場合の自動シャドウマスクを検証する。
void check_canonical_mask_cancel_and_shadow() {
  const auto ma = temp_file("moz_opt_ma.pl", ":- module(moz_opt_ma, [op(300, xfx, r7_f)]).\n");
  const auto mb = temp_file("moz_opt_mb.pl", ":- module(moz_opt_mb, [op(450, yfx, r7_f), op(0, yfx, r7_f)]).\n");
  const auto mre = temp_file("moz_opt_mre.pl",
                             ":- module(moz_opt_mre, []).\n:- reexport('" + ma + "').\n:- reexport('" + mb + "').\n");
  const auto mrep = temp_file("moz_opt_mrep.pl",
                              ":- module(moz_opt_mrep, []).\n:- reexport('" + mre + "').\n"
                              ":- reexport('" + mre + "').\n:- reexport('" + mre + "').\n");
  const auto msingle = temp_file("moz_opt_msingle.pl",
                                 ":- module(moz_opt_msingle, [op(300, xfx, r7_f), op(450, yfx, r7_f), op(0, yfx, r7_f)]).\n");
  auto m_mask = mosa::Machine::create();
  mosa_test::check(
      m_mask->load_program(":- module(moz_opt_cseq, []).\n:- op(0, xfx, r7_f).\n:- use_module('" + ma + "').\n:- use_module('" + mb + "').\n").ok &&
          m_mask->load_program(":- module(moz_opt_cmrg, []).\n:- op(0, xfx, r7_f).\n:- use_module('" + mre + "').\n").ok &&
          m_mask->load_program(":- module(moz_opt_csng, []).\n:- op(0, xfx, r7_f).\n:- use_module('" + msingle + "').\n").ok &&
          m_mask->load_program(":- use_module('" + mrep + "', []).\n").ok &&
          succeeds(*m_mask, "op(500, xfx, r7_f), "
                            "findall(P-T, moz_opt_cseq:current_op(P, T, r7_f), [500-xfx]), "
                            "findall(P-T, moz_opt_cmrg:current_op(P, T, r7_f), [500-xfx]), "
                            "findall(P-T, moz_opt_csng:current_op(P, T, r7_f), [500-xfx]), "
                            "module_property(moz_opt_mre, exported_operators([op(0, yfx, r7_f)])), "
                            "module_property(moz_opt_msingle, exported_operators([op(0, yfx, r7_f)]))."),
      "canonical ExportOpSet preserves unmask effect for late user op");
  auto& impl = mosa::engine_impl(*m_mask);
  const auto* rep_mod = mosa::find_module(impl, impl.atoms.intern("moz_opt_mrep"));
  mosa_test::check(rep_mod != nullptr && rep_mod->export_ops.visible.size() == 1 &&
                       rep_mod->export_ops.effects.size() == 1,
                   "repeated reexport keeps exactly 1 visible and 1 residual effect");
  // 取り込み時点で既に user に 500 xfx r7_f がある場合、wipe_local_class が自動墓石を張るため復活せず後置とも共存する。
  auto m_pre = mosa::Machine::create();
  mosa_test::check(m_pre->load_program(":- op(500, xfx, r7_f).\n").ok &&
                       m_pre->load_program(use_text("moz_opt_pre", "", mre, "")).ok &&
                       succeeds(*m_pre, "findall(P-T, moz_opt_pre:current_op(P, T, r7_f), []), "
                                        "moz_opt_pre:op(300, xf, r7_f), "
                                        "findall(P-T, moz_opt_pre:current_op(P, T, r7_f), [300-xf]), "
                                        "current_op(500, xfx, r7_f)."),
                   "wipe_local_class shadows pre-existing base operator without resurrection");
}

// 案A: exported_operators の実効順と、local/user/reexport 取り込みでの最左実効 culprit 順を確認する。
void check_canonical_visible_and_culprit_order() {
  const auto f3 = temp_file(
      "moz_opt_f3.pl",
      ":- module(moz_opt_f3, [op(450, xfx, r8_w3), op(450, xfy, r8_w3), op(0, xfy, r8_w3), "
      "op(450, yf, r8_w3), op(0, yf, r8_w3), op(450, xfx, r8_w3), op(450, xfy, r8_w3), op(0, xfy, r8_w3)]).\n");
  const auto f3re = temp_file("moz_opt_f3re.pl",
                              ":- module(moz_opt_f3re, []).\n:- reexport('" + f3 + "').\n:- reexport('" + f3 + "').\n"
                              ":- reexport('" + f3 + "').\n");
  auto m3 = mosa::Machine::create();
  mosa_test::check(m3->load_program(":- use_module('" + f3re + "', []).\n").ok &&
                       succeeds(*m3, "module_property(moz_opt_f3, exported_operators([op(0, yf, r8_w3), op(0, xfy, r8_w3)])), "
                                     "module_property(moz_opt_f3re, exported_operators([op(0, yf, r8_w3), op(0, xfy, r8_w3)]))."),
                   "duplicate closed spans preserve effective exported_operators order");
  auto& impl3 = mosa::engine_impl(*m3);
  const auto* f3re_mod = mosa::find_module(impl3, impl3.atoms.intern("moz_opt_f3re"));
  mosa_test::check(f3re_mod != nullptr && f3re_mod->export_ops.visible.size() == 2,
                   "repeated reexport of duplicate closed spans stays bounded");
  // f4 の実効列は [op(300, xfx, r8_b4), op(300, xf, r8_a4)] のため、最左実効 culprit は r8_b4 になる。
  const auto f4 = temp_file("moz_opt_f4.pl",
                            ":- module(moz_opt_f4, [op(450, xf, r8_a4), op(300, xfx, r8_b4), op(300, xf, r8_a4)]).\n");
  auto m4_loc = mosa::Machine::create();
  mosa_test::check(!m4_loc->load_program(":- module(moz_opt_c4, []).\n:- op(200, xfy, r8_a4).\n"
                                         ":- op(200, xf, r8_b4).\n:- use_module('" + f4 + "').\n")
                        .ok &&
                       mentions(*m4_loc, "permission_error(create,operator,r8_b4)") &&
                       m4_loc->load_program(use_text("moz_opt_c4ok", "", f4, "")).ok &&
                       succeeds(*m4_loc, "module_property(moz_opt_f4, exported_operators([op(300, xfx, r8_b4), op(300, xf, r8_a4)]))."),
                   "client import reports leftmost effective culprit r8_b4");
  // f4_u は末尾で局所演算子を消してあるので user の事前定義と共存でき、import_ops の define_user_export_ops 経路を直接検証できる。
  const auto f4_u = temp_file("moz_opt_f4_u.pl",
                              ":- module(moz_opt_f4_u, [op(450, xf, r8_a4), op(300, xfx, r8_b4), op(300, xf, r8_a4)]).\n"
                              ":- op(0, xf, r8_a4).\n:- op(0, xfx, r8_b4).\n");
  auto m4_usr = mosa::Machine::create();
  mosa_test::check(m4_usr->load_program(":- use_module('" + f4_u + "', []).\n").ok &&
                       m4_usr->load_program(":- op(200, xfy, r8_a4).\n:- op(200, xf, r8_b4).\n").ok &&
                       !m4_usr->load_program(":- use_module('" + f4_u + "').\n").ok &&
                       mentions(*m4_usr, "permission_error(create,operator,r8_b4)"),
                   "user import reports leftmost effective culprit r8_b4");
  const std::array<mosa::OpDef, 2> tgt_raw{mosa::OpDef{200, mosa::Specifier::Xfy, "r8_a4"},
                                           mosa::OpDef{200, mosa::Specifier::Xf, "r8_b4"}};
  const std::array<mosa::OpDef, 3> src_raw{mosa::OpDef{450, mosa::Specifier::Xf, "r8_a4"},
                                           mosa::OpDef{300, mosa::Specifier::Xfx, "r8_b4"},
                                           mosa::OpDef{300, mosa::Specifier::Xf, "r8_a4"}};
  const mosa::ExportOpSet src = mosa::make_export_ops(src_raw);
  std::size_t failed = 99;
  const mosa::OpResult res = mosa::check_reexport_ops(mosa::make_export_ops(tgt_raw), src, &failed);
  mosa_test::check(res == mosa::OpResult::InfixAndPostfix && failed == 0 && src.visible[failed].name == "r8_b4",
                   "check_reexport_ops reports leftmost effective culprit in source.visible");
}

void check_grouped_case(std::string_view tag, std::string_view b1, std::string_view b2, std::string_view b3,
                        std::string_view cli_op, std::string_view verify_goal) {
  const std::string p = "opt_g_" + std::string{tag};
  const auto f1 = temp_file(p + "_1.pl", ":- module(" + p + "_1, [" + std::string{b1} + "]).\n");
  const auto f2 = temp_file(p + "_2.pl", ":- module(" + p + "_2, [" + std::string{b2} + "]).\n");
  const auto f3 = temp_file(p + "_3.pl", ":- module(" + p + "_3, [" + std::string{b3} + "]).\n");
  const auto f23 = temp_file(p + "_23.pl", ":- module(" + p + "_23, []).\n:- reexport('" + f2 + "').\n:- reexport('" + f3 + "').\n");
  const auto fq = temp_file(p + "_q.pl", ":- module(" + p + "_q, []).\n:- reexport('" + f1 + "').\n:- reexport('" + f23 + "').\n");
  auto m = mosa::Machine::create();
  mosa_test::check(m->load_program(":- module(" + p + "_c, []).\n:- " + std::string{cli_op} + ".\n:- use_module('" + fq + "').\n").ok &&
                       succeeds(*m, verify_goal),
                   "grouped reexport equivalence " + std::string{tag});
}

// グループ化多段 reexport の R9/R10 ケース（yfx, same, pl, ovr, 1A, 1B, 1B', 1C）を検証する。
void check_grouped_reexport_equivalence() {
  check_grouped_case("yfx", "op(400, xfx, opt_g_yfx)", "op(0, xfx, opt_g_yfx), op(300, xf, opt_g_yfx)",
                     "op(0, xf, opt_g_yfx), op(450, yfx, opt_g_yfx)", "op(200, xf, opt_g_yfx)",
                     "opt_g_yfx_c:current_op(450, yfx, opt_g_yfx), "
                     "module_property(opt_g_yfx_23, exported_operators([op(0, xfx, opt_g_yfx), op(0, xf, opt_g_yfx), op(450, yfx, opt_g_yfx)])).");
  check_grouped_case("same", "op(400, xfx, opt_g_same)", "op(0, xfx, opt_g_same), op(300, xf, opt_g_same)",
                     "op(0, xf, opt_g_same), op(450, xfx, opt_g_same)", "op(200, xf, opt_g_same)",
                     "opt_g_same_c:current_op(450, xfx, opt_g_same), "
                     "module_property(opt_g_same_23, exported_operators([op(0, xf, opt_g_same), op(450, xfx, opt_g_same)])).");
  check_grouped_case("pl", "op(400, xfx, opt_g_pl)", "op(0, xfx, opt_g_pl)",
                     "op(0, xf, opt_g_pl), op(450, xfx, opt_g_pl)", "op(200, xf, opt_g_pl)",
                     "opt_g_pl_c:current_op(450, xfx, opt_g_pl), "
                     "module_property(opt_g_pl_23, exported_operators([op(0, xf, opt_g_pl), op(450, xfx, opt_g_pl)])).");
  check_grouped_case("ovr", "op(400, xfx, opt_g_ovr)",
                     "op(420, yfx, opt_g_ovr), op(0, yfx, opt_g_ovr), op(300, xf, opt_g_ovr)",
                     "op(0, xf, opt_g_ovr), op(450, yfx, opt_g_ovr)", "op(200, xf, opt_g_ovr)",
                     "opt_g_ovr_c:current_op(450, yfx, opt_g_ovr), "
                     "module_property(opt_g_ovr_23, exported_operators([op(0, xf, opt_g_ovr), op(450, yfx, opt_g_ovr)])).");
  check_grouped_case("1b", "op(400, xfx, opt_g_1b)", "op(420, yfx, opt_g_1b), op(0, yfx, opt_g_1b)",
                     "op(0, xf, opt_g_1b), op(450, yfx, opt_g_1b)", "op(200, xf, opt_g_1b)",
                     "opt_g_1b_c:current_op(450, yfx, opt_g_1b).");
  check_grouped_case("1bp", "op(400, xfx, opt_g_1bp)",
                     "op(0, xf, opt_g_1bp), op(420, yfx, opt_g_1bp), op(0, yfx, opt_g_1bp)",
                     "op(450, yfx, opt_g_1bp)", "op(200, xf, opt_g_1bp)",
                     "opt_g_1bp_c:current_op(450, yfx, opt_g_1bp).");
  check_grouped_case("1c", "op(300, xf, opt_g_1c)", "op(0, yfx, opt_g_1c), op(0, xf, opt_g_1c)",
                     "op(350, xf, opt_g_1c)", "op(400, yfx, opt_g_1c)",
                     "opt_g_1c_c:current_op(350, xf, opt_g_1c).");
  const auto a1 = temp_file("opt_1a_1.pl", ":- module(opt_1a_1, [op(400, xfx, opt_ta)]).\n");
  const auto a2a = temp_file("opt_1a_2a.pl", ":- module(opt_1a_2a, [op(0, xfx, opt_ta)]).\n");
  const auto a2b = temp_file("opt_1a_2b.pl",
                             ":- module(opt_1a_2b, [op(410, yfx, opt_ta), op(0, yfx, opt_ta), op(300, xf, opt_ta)]).\n");
  const auto a4 = temp_file("opt_1a_4.pl", ":- module(opt_1a_4, [op(0, xf, opt_ta), op(450, yfx, opt_ta)]).\n");
  const auto a2b4 = temp_file("opt_1a_2b4.pl",
                              ":- module(opt_1a_2b4, []).\n:- reexport('" + a2b + "').\n:- reexport('" + a4 + "').\n");
  const auto a234 = temp_file("opt_1a_234.pl",
                              ":- module(opt_1a_234, []).\n:- reexport('" + a2a + "').\n:- reexport('" + a2b4 + "').\n");
  const auto aq = temp_file("opt_1a_q.pl",
                            ":- module(opt_1a_q, []).\n:- reexport('" + a1 + "').\n:- reexport('" + a234 + "').\n");
  auto ma = mosa::Machine::create();
  mosa_test::check(ma->load_program(":- module(opt_1a_c, []).\n:- op(200, xf, opt_ta).\n:- use_module('" + aq + "').\n").ok &&
                       ma->load_program(use_text("opt_1a_dc", "", a2b, "") + ":- use_module('" + aq + "').\n").ok &&
                       succeeds(*ma, "opt_1a_c:current_op(450, yfx, opt_ta), opt_1a_dc:current_op(450, yfx, opt_ta)."),
                   "grouped multi-close reexport 1A matches flat reexport");
}

// 複数名グループ化 reexport の culprit 一致（1D, 1DB, 1DA）を検証する。
void check_grouped_reexport_culprit() {
  const auto check_culprit = [](std::string_view tag, std::string_view b1, std::string_view b2, std::string_view b3,
                                std::string_view cli_ops, std::string_view expected_err) {
    const std::string p = "opt_c_" + std::string{tag};
    const auto f1 = temp_file(p + "_1.pl", ":- module(" + p + "_1, [" + std::string{b1} + "]).\n");
    const auto f2 = temp_file(p + "_2.pl", ":- module(" + p + "_2, [" + std::string{b2} + "]).\n");
    const auto f3 = temp_file(p + "_3.pl", ":- module(" + p + "_3, [" + std::string{b3} + "]).\n");
    const auto fp = temp_file(p + "_p.pl", ":- module(" + p + "_p, []).\n:- reexport('" + f1 + "').\n:- reexport('" + f2 + "').\n:- reexport('" + f3 + "').\n");
    const auto f23 = temp_file(p + "_23.pl", ":- module(" + p + "_23, []).\n:- reexport('" + f2 + "').\n:- reexport('" + f3 + "').\n");
    const auto fq = temp_file(p + "_q.pl", ":- module(" + p + "_q, []).\n:- reexport('" + f1 + "').\n:- reexport('" + f23 + "').\n");
    auto mp = mosa::Machine::create();
    auto mq = mosa::Machine::create();
    mosa_test::check(!mp->load_program(":- module(" + p + "_cp, []).\n" + std::string{cli_ops} + ":- use_module('" + fp + "').\n").ok &&
                         mentions(*mp, expected_err) &&
                         !mq->load_program(":- module(" + p + "_cq, []).\n" + std::string{cli_ops} + ":- use_module('" + fq + "').\n").ok &&
                         mentions(*mq, expected_err),
                     "grouped reexport culprit " + std::string{tag});
  };
  const std::string cli_ab = ":- op(200, xf, r10_gb).\n:- op(200, xfx, r10_ga).\n";
  check_culprit("1d", "op(400, xfx, r10_gb)", "op(0, xfx, r10_gb), op(300, xf, r10_ga)",
                "op(450, xfx, r10_gb)", cli_ab, "permission_error(create,operator,r10_ga)");
  check_culprit("1db", "op(400, xfx, r10_gb)", "op(300, xf, r10_ga), op(0, xfx, r10_gb)",
                "op(450, xfx, r10_gb)", cli_ab, "permission_error(create,operator,r10_ga)");
  check_culprit("1da", "op(400, xfx, r10_gb)",
                "op(420, yfx, r10_gb), op(0, yfx, r10_gb), op(300, xf, r10_ga)",
                "op(450, xfx, r10_gb)", cli_ab, "permission_error(create,operator,r10_ga)");
}

// R12 Low 1 相当: 最終生存正定義が無い公開列は第三者モジュールと衝突せず、生存正定義があれば確実に拒否する。
void check_user_export_null_surviving_and_conflicts() {
  const auto m_mod = temp_file("opt_r12_mod.pl", ":- module(opt_r12_mod, []).\n:- op(200, xf, r12_u).\n");
  const auto ma = temp_file("opt_r12_ma.pl", ":- module(opt_r12_ma, [op(450, yfx, r12_u)]).\n");
  const auto mb = temp_file("opt_r12_mb.pl", ":- module(opt_r12_mb, [op(0, xf, r12_u)]).\n");
  const auto mab = temp_file("opt_r12_mab.pl", ":- module(opt_r12_mab, []).\n:- reexport('" + ma + "').\n:- reexport('" + mb + "').\n");
  const auto my = temp_file("opt_r12_my.pl", ":- module(opt_r12_my, [op(0, yfx, r12_u)]).\n");
  const auto mxy = temp_file("opt_r12_mxy.pl", ":- module(opt_r12_mxy, []).\n:- reexport('" + mab + "').\n:- reexport('" + my + "').\n");
  auto mu = mosa::Machine::create();
  mosa_test::check(mu->load_program(":- use_module('" + m_mod + "', []).\n:- use_module('" + mxy + "').\n").ok &&
                       succeeds(*mu, "\\+ user:current_op(_, _, r12_u), opt_r12_mod:current_op(200, xf, r12_u)."),
                   "user import of zero-only ExportOpSet does not falsely clash with third-party module");
  auto mc = mosa::Machine::create();
  mosa_test::check(mc->load_program(":- module(opt_r12_cli, []).\n:- op(200, xf, r12_u).\n:- use_module('" + mxy + "').\n").ok &&
                       succeeds(*mc, "\\+ opt_r12_cli:current_op(_, _, r12_u)."),
                   "client import of zero-only ExportOpSet hides client 200 xf cleanly");
  const auto m_act = temp_file("opt_r12_act.pl", ":- module(opt_r12_act, [op(450, yfx, r12_u)]).\n");
  auto m_bad_c = mosa::Machine::create();
  auto m_bad_u = mosa::Machine::create();
  mosa_test::check(!m_bad_c->load_program(":- module(opt_r12_bc, []).\n:- op(200, xf, r12_u).\n:- use_module('" + m_act + "').\n").ok &&
                       mentions(*m_bad_c, "permission_error(create,operator,r12_u)") &&
                       m_bad_u->load_program(":- use_module('" + m_mod + "', []).\n").ok &&
                       !m_bad_u->load_program(":- use_module('" + m_act + "').\n").ok &&
                       mentions(*m_bad_u, "permission_error(create,operator,r12_u)"),
                   "active positive export without op(0, xf) still rejects client and third-party module conflicts");
}

// 大規模 module/2 公開演算子列でも make_export_ops / merge_export_ops が O(N) で完了する。
void check_r9_export_ops_linear_scale() {
  std::vector<mosa::OpDef> rep(5000, mosa::OpDef{500, mosa::Specifier::Xfx, "rep_a"});
  mosa::ExportOpSet rep_ops;
  mosa::merge_export_ops(rep_ops, mosa::make_export_ops(rep));
  mosa_test::check(rep_ops.visible.size() == 1 && rep_ops.effects.empty(),
                   "5000 repeated entries normalize to 1 visible and empty effects");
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
  mosa::ExportOpSet mixed_ops;
  mosa::merge_export_ops(mixed_ops, mosa::make_export_ops(mixed));
  mosa_test::check(mixed_ops.visible.size() == 2001 && mixed_ops.effects.empty(),
                   "2000 distinct + 500 repeated entries normalize to 2001 visible and empty effects");
  auto m = mosa::Machine::create();
  mosa_test::check(m->load_program(":- module(moz_r9_scale, [" + exports_text + "]).\n").ok &&
                       succeeds(*m, "module_property(moz_r9_scale, exported_operators(L)), length(L, 2001)."),
                   "load_program handles 2000 distinct + 500 repeated exported operators");
}

// 多数の user 演算子＋公開演算子がある環境で define_local_ops / define_local_export_ops が O(N^3) に劣化しない。
void check_r10_admits_large_table_scale() {
  std::string user_ops;
  std::string mod_exports;
  for (int i = 0; i < 1000; ++i) {
    user_ops += ":- op(500, xfx, r10_u" + std::to_string(i) + ").\n";
    if (i > 0) mod_exports += ", ";
    mod_exports += "op(500, xfx, r10_m" + std::to_string(i) + ")";
  }
  const auto mod_file = temp_file("r10_admits_mod.pl", ":- module(r10_admits_mod, [" + mod_exports + "]).\n");
  auto m = mosa::Machine::create();
  mosa_test::check(m->load_program(user_ops).ok &&
                       m->load_program(":- use_module('" + mod_file + "', []).\n").ok &&
                       m->load_program(use_text("r10_admits_cli", "", mod_file, "")).ok &&
                       succeeds(*m, "r10_admits_cli:current_op(500, xfx, r10_m999), "
                                    "r10_admits_cli:current_op(500, xfx, r10_u999)."),
                   "1000 user ops + 1000 exported ops load and import cleanly via O(|G|+|L|) admits");
}

// 多数の user 演算子とモジュールがある環境でも共存検査が O(|L_m|) で動作する。
void check_r11_user_ops_many_modules_scale() {
  std::string user_ops;
  std::string mod_exports;
  std::string batch_names;
  for (int i = 0; i < 400; ++i) {
    user_ops += ":- op(500, xfx, r11_u" + std::to_string(i) + ").\n";
    if (i > 0) {
      mod_exports += ", ";
      batch_names += ", ";
    }
    mod_exports += "op(500, xfx, r11_e" + std::to_string(i) + ")";
    batch_names += "r11_b" + std::to_string(i);
  }
  mod_exports += ", op(400, xfx, r11_mask)";
  const auto exp_file = temp_file("r11_scale_exp.pl", ":- module(r11_scale_exp, [" + mod_exports + "]).\n");
  auto m = mosa::Machine::create();
  mosa_test::check(m->load_program(user_ops).ok, "load 400 user ops");
  for (int i = 0; i < 80; ++i) {
    const std::string tag = "r11_mod_" + std::to_string(i);
    const auto f = temp_file(tag + ".pl", ":- module(" + tag + ", []).\n:- op(300, xf, " + tag + "_p).\n");
    mosa_test::check(m->load_program(":- use_module('" + f + "', []).\n").ok, "load module " + tag);
  }
  const auto clash_f = temp_file("r11_clash_m.pl", ":- module(r11_clash_m, []).\n:- op(300, xf, r11_clash).\n");
  const auto mask_f = temp_file("r11_mask_m.pl",
                                ":- module(r11_mask_m, []).\n:- op(0, xfx, r11_mask).\n:- op(300, xf, r11_mask).\n");
  mosa_test::check(m->load_program(":- use_module('" + clash_f + "', []).\n").ok &&
                       m->load_program(":- use_module('" + mask_f + "', []).\n").ok &&
                       m->load_program(":- use_module('" + exp_file + "').\n").ok &&
                       m->load_program(":- op(500, xfx, [" + batch_names + "]).\n").ok &&
                       !m->load_program(":- op(400, xfx, r11_clash).\n").ok &&
                       succeeds(*m, "catch(op(400, xfx, r11_clash), error(permission_error(create, operator, r11_clash), _), true).") &&
                       succeeds(*m, "user:current_op(400, xfx, r11_mask), r11_mask_m:current_op(300, xf, r11_mask)."),
                   "O(|L_m|) check accepts masked coexistence and rejects unmasked clash");
}

}  // namespace

int main() {
  check_canonical_export_ops_algebra();
  check_make_export_ops_defensive_guards();
  check_canonical_mask_cancel_and_shadow();
  check_canonical_visible_and_culprit_order();
  check_grouped_reexport_equivalence();
  check_grouped_reexport_culprit();
  check_user_export_null_surviving_and_conflicts();
  check_r9_export_ops_linear_scale();
  check_r10_admits_large_table_scale();
  check_r11_user_ops_many_modules_scale();
  return mosa_test::failures();
}
