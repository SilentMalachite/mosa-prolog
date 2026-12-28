// 公開演算子列（ExportOp）の圧縮・統合・グループ化 reexport・大規模性能テスト（module_ops_test から分割）。
#include "harness.hpp"
#include "../../src/machine/internal.hpp"
#include "../../src/module/module.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"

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

// BUG-08 R10 Medium 1 (1A/1B/1B'/1C): 複数回閉鎖・先頭スパン＋反対 op(0)・先頭可換 op(0) 対のグループ化 reexport。
void check_r10_grouped_reexport_single_name() {
  // 1A: batch 内で閉鎖→再オープン→再閉鎖した後に反対分類が続く。
  const auto a1 = temp_file("r10_1a_1.pl", ":- module(r10_1a_1, [op(400, xfx, r10_ta)]).\n");
  const auto a2a = temp_file("r10_1a_2a.pl", ":- module(r10_1a_2a, [op(0, xfx, r10_ta)]).\n");
  const auto a2b = temp_file("r10_1a_2b.pl",
                             ":- module(r10_1a_2b, [op(410, yfx, r10_ta), op(0, yfx, r10_ta), op(300, xf, r10_ta)]).\n");
  const auto a4 = temp_file("r10_1a_4.pl", ":- module(r10_1a_4, [op(0, xf, r10_ta), op(450, yfx, r10_ta)]).\n");
  const auto a2b4 = temp_file("r10_1a_2b4.pl",
                              ":- module(r10_1a_2b4, []).\n:- reexport('" + a2b + "').\n:- reexport('" + a4 + "').\n");
  const auto a234 = temp_file("r10_1a_234.pl",
                              ":- module(r10_1a_234, []).\n:- reexport('" + a2a + "').\n:- reexport('" + a2b4 + "').\n");
  const auto aq = temp_file("r10_1a_q.pl",
                            ":- module(r10_1a_q, []).\n:- reexport('" + a1 + "').\n:- reexport('" + a234 + "').\n");
  auto ma = mosa::Machine::create();
  mosa_test::check(ma->load_program(":- module(r10_1a_c, []).\n:- op(200, xf, r10_ta).\n:- use_module('" + aq + "').\n").ok &&
                       ma->load_program(use_text("r10_1a_dc", "", a2b, "") + ":- use_module('" + aq + "').\n").ok &&
                       succeeds(*ma, "r10_1a_c:current_op(450, yfx, r10_ta), r10_1a_dc:current_op(450, yfx, r10_ta)."),
                   "R10 M1-1A: grouped multi-close reexport matches flat reexport");
  // 1B & 1B' & 1C: 3段 reexport のグループ化がフラットと一致する。
  const auto check_3 = [](std::string_view tag, std::string_view b1, std::string_view b2, std::string_view b3,
                          std::string_view cli_op, std::string_view verify_goal) {
    const std::string p = "r10_" + std::string{tag};
    const auto f1 = temp_file(p + "_1.pl", ":- module(" + p + "_1, [" + std::string{b1} + "]).\n");
    const auto f2 = temp_file(p + "_2.pl", ":- module(" + p + "_2, [" + std::string{b2} + "]).\n");
    const auto f3 = temp_file(p + "_3.pl", ":- module(" + p + "_3, [" + std::string{b3} + "]).\n");
    const auto f23 = temp_file(p + "_23.pl", ":- module(" + p + "_23, []).\n:- reexport('" + f2 + "').\n:- reexport('" + f3 + "').\n");
    const auto fq = temp_file(p + "_q.pl", ":- module(" + p + "_q, []).\n:- reexport('" + f1 + "').\n:- reexport('" + f23 + "').\n");
    auto m = mosa::Machine::create();
    mosa_test::check(m->load_program(":- module(" + p + "_c, []).\n:- " + std::string{cli_op} + ".\n:- use_module('" + fq + "').\n").ok &&
                         succeeds(*m, verify_goal),
                     "R10 M1 grouped reexport " + std::string{tag});
  };
  check_3("1b", "op(400, xfx, r10_tb)", "op(420, yfx, r10_tb), op(0, yfx, r10_tb)",
          "op(0, xf, r10_tb), op(450, yfx, r10_tb)", "op(200, xf, r10_tb)",
          "r10_1b_c:current_op(450, yfx, r10_tb).");
  check_3("1bp", "op(400, xfx, r10_tbp)", "op(0, xf, r10_tbp), op(420, yfx, r10_tbp), op(0, yfx, r10_tbp)",
          "op(450, yfx, r10_tbp)", "op(200, xf, r10_tbp)",
          "r10_1bp_c:current_op(450, yfx, r10_tbp).");
  check_3("1c", "op(300, xf, r10_tc)", "op(0, yfx, r10_tc), op(0, xf, r10_tc)",
          "op(350, xf, r10_tc)", "op(400, yfx, r10_tc)",
          "r10_1c_c:current_op(350, xf, r10_tc).");
}

// BUG-08 R10 Medium 1 (1D と Pass 4 合同性): 複数名の最左 culprit 順と先頭正定義の誤閉鎖防止。
void check_r10_grouped_reexport_culprit() {
  const auto check_culprit = [](std::string_view tag, std::string_view b1, std::string_view b2, std::string_view b3,
                                std::string_view cli_ops, std::string_view expected_err) {
    const std::string p = "r10_" + std::string{tag};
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
                     "R10 M1 culprit " + std::string{tag});
  };
  const std::string cli_ab = ":- op(200, xf, r10_gb).\n:- op(200, xfx, r10_ga).\n";
  check_culprit("1d", "op(400, xfx, r10_gb)", "op(0, xfx, r10_gb), op(300, xf, r10_ga)",
                "op(450, xfx, r10_gb)", cli_ab, "permission_error(create,operator,r10_ga)");
  check_culprit("1db", "op(400, xfx, r10_gb)", "op(300, xf, r10_ga), op(0, xfx, r10_gb)",
                "op(450, xfx, r10_gb)", cli_ab, "permission_error(create,operator,r10_ga)");
  check_culprit("1da", "op(400, xfx, r10_gb)",
                "op(420, yfx, r10_gb), op(0, yfx, r10_gb), op(300, xf, r10_ga)",
                "op(450, xfx, r10_gb)", cli_ab, "permission_error(create,operator,r10_ga)");
  // Pass 4 合同性: M_mid の先頭 300 yfx が後続 0 xfy の誤閉鎖を防ぐ（左の 450 xfy が閉じない）。
  const auto p4_l = temp_file("r10_p4_l.pl", ":- module(r10_p4_l, [op(450, xfy, r10_pa), op(300, xfx, r10_pc)]).\n");
  const auto p4_m = temp_file("r10_p4_m.pl",
                              ":- module(r10_p4_m, [op(300, yfx, r10_pa), op(0, xfy, r10_pa), op(300, yfx, r10_pa)]).\n");
  const auto p4_re = temp_file("r10_p4_re.pl",
                               ":- module(r10_p4_re, []).\n:- reexport('" + p4_l + "').\n:- reexport('" + p4_m + "').\n");
  auto mp4 = mosa::Machine::create();
  mosa_test::check(!mp4->load_program(":- module(r10_p4_c, []).\n:- op(500, yf, r10_pa).\n:- op(200, xf, r10_pc).\n"
                                      ":- use_module('" + p4_re + "').\n")
                        .ok &&
                       mentions(*mp4, "permission_error(create,operator,r10_pa)"),
                   "R10 M1 Pass 4 congruence: leading positive before same-class op(0) prevents false closure");
}

// BUG-08 R10 Medium 2: 多数の user 演算子＋公開演算子がある環境で define_local_ops / define_local_export_ops が O(N^3) に劣化しない。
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
                   "R10 M2: 1000 user ops + 1000 exported ops load and import cleanly via O(|G|+|L|) admits");
}

// BUG-08 R11 Medium 1: 既閉鎖の !cleared 履歴は右列の末尾閉鎖で昇格せず、結合法則も保つ。
void check_r11_closed_history_reexport() {
  const auto ma = temp_file("r11_ma.pl", ":- module(r11_ma, [op(450, xfx, r11_w), op(0, yf, r11_w)]).\n");
  const auto mb = temp_file("r11_mb.pl", ":- module(r11_mb, [op(0, xfx, r11_w), op(450, xfx, r11_w)]).\n");
  const auto mx = temp_file("r11_mx.pl", ":- module(r11_mx, []).\n:- reexport('" + ma + "').\n:- reexport('" + mb + "').\n");
  const auto my = temp_file("r11_my.pl", ":- module(r11_my, [op(0, xfx, r11_w)]).\n");
  const auto mz = temp_file("r11_mz.pl", ":- module(r11_mz, [op(450, xfx, r11_w)]).\n");
  const auto mxy = temp_file("r11_mxy.pl", ":- module(r11_mxy, []).\n:- reexport('" + mx + "').\n:- reexport('" + my + "').\n");
  const auto mxy_z = temp_file("r11_mxy_z.pl", ":- module(r11_mxy_z, []).\n:- reexport('" + mxy + "').\n:- reexport('" + mz + "').\n");
  const auto myz = temp_file("r11_myz.pl", ":- module(r11_myz, []).\n:- reexport('" + my + "').\n:- reexport('" + mz + "').\n");
  const auto mx_yz = temp_file("r11_mx_yz.pl", ":- module(r11_mx_yz, []).\n:- reexport('" + mx + "').\n:- reexport('" + myz + "').\n");
  const auto check_reject = [](std::string_view tag, const std::string& path) {
    auto m = mosa::Machine::create();
    mosa_test::check(!m->load_program(":- module(r11_c_" + std::string{tag} + ", []).\n"
                                      ":- op(200, yf, r11_w).\n:- use_module('" + path + "').\n")
                          .ok &&
                         mentions(*m, "permission_error(create,operator,r11_w)"),
                     "R11 M1 closed history rejected for " + std::string{tag});
  };
  check_reject("mx", mx);
  check_reject("mxy", mxy);
  check_reject("mxy_z", mxy_z);
  check_reject("mx_yz", mx_yz);
}

// BUG-08 R11 Medium 1: 右列の先頭に未消去正定義があって末尾閉鎖する場合も最左 culprit 順を保つ。
void check_r11_end_closed_culprit_order() {
  const auto ml = temp_file("r11_ml.pl", ":- module(r11_ml, [op(400, xfx, r11_k), op(300, xfx, r11_o)]).\n");
  const auto mk1 = temp_file("r11_mk1.pl", ":- module(r11_mk1, [op(420, yfx, r11_k), op(0, xf, r11_k)]).\n");
  const auto mk2 = temp_file("r11_mk2.pl", ":- module(r11_mk2, [op(0, yfx, r11_k), op(450, yfx, r11_k)]).\n");
  const auto mk3 = temp_file("r11_mk3.pl", ":- module(r11_mk3, [op(0, yfx, r11_k)]).\n");
  const auto mf = temp_file("r11_mf.pl",
                            ":- module(r11_mf, []).\n:- reexport('" + ml + "').\n:- reexport('" + mk1 +
                                "').\n:- reexport('" + mk2 + "').\n:- reexport('" + mk3 + "').\n");
  const auto mk12 = temp_file("r11_mk12.pl", ":- module(r11_mk12, []).\n:- reexport('" + mk1 + "').\n:- reexport('" + mk2 + "').\n");
  const auto mk123 = temp_file("r11_mk123.pl", ":- module(r11_mk123, []).\n:- reexport('" + mk12 + "').\n:- reexport('" + mk3 + "').\n");
  const auto mg = temp_file("r11_mg.pl", ":- module(r11_mg, []).\n:- reexport('" + ml + "').\n:- reexport('" + mk123 + "').\n");
  auto mf_m = mosa::Machine::create();
  auto mg_m = mosa::Machine::create();
  const std::string cli = ":- op(200, yf, r11_k).\n:- op(200, xf, r11_o).\n";
  mosa_test::check(!mf_m->load_program(":- module(r11_cf, []).\n" + cli + ":- use_module('" + mf + "').\n").ok &&
                       mentions(*mf_m, "permission_error(create,operator,r11_k)") &&
                       !mg_m->load_program(":- module(r11_cg, []).\n" + cli + ":- use_module('" + mg + "').\n").ok &&
                       mentions(*mg_m, "permission_error(create,operator,r11_k)"),
                   "R11 M1 end-closed right batch preserves leftmost culprit r11_k");
}

// BUG-08 R11 Low 1: 多数の user 演算子とモジュールがある環境でも共存検査が O(|L_m|) で動作する。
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
  mosa_test::check(m->load_program(user_ops).ok, "R11 L1 load 400 user ops");
  for (int i = 0; i < 80; ++i) {
    const std::string tag = "r11_mod_" + std::to_string(i);
    const auto f = temp_file(tag + ".pl", ":- module(" + tag + ", []).\n:- op(300, xf, " + tag + "_p).\n");
    mosa_test::check(m->load_program(":- use_module('" + f + "', []).\n").ok, "R11 L1 load module " + tag);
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
                   "R11 L1 O(|L_m|) check accepts masked coexistence and rejects unmasked clash");
}

}  // namespace

int main() {
  check_export_order_warp_and_mask_cancel();
  check_r8_export_span_and_reexport_conflicts();
  check_r8_export_visible_and_culprit_order();
  check_r9_grouped_reexport_and_self_alias();
  check_r9_export_ops_linear_scale();
  check_r10_grouped_reexport_single_name();
  check_r10_grouped_reexport_culprit();
  check_r10_admits_large_table_scale();
  check_r11_closed_history_reexport();
  check_r11_end_closed_culprit_order();
  check_r11_user_ops_many_modules_scale();
  return mosa_test::failures();
}
