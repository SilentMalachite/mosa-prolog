// Review 0.5.9 H-5: 選択点残存中の abolish によって表に残る abolished 墓標を、
// resolve_user / add_import / owned_pred / declare_meta / mark_dynamic / add_clause / lgt_libs /
// codegen::export_warnings の各経路で未存在と同様に扱うことを検証する。
#include "harness.hpp"

#include "codegen/project.hpp"
#include "machine/internal.hpp"
#include "machine/lgt_io.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::filesystem::path tmp_file(std::string_view name) {
  const auto path = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / name;
  std::filesystem::create_directories(path.parent_path());
  return path;
}

std::string prolog_path(const std::filesystem::path& path) {
  std::string out = "'";
  for (const char ch : mosa::utf8_from_path(path)) {
    if (ch == '\'') out += "''";
    else if (ch == '\\') out += "\\\\";
    else out.push_back(ch);
  }
  out.push_back('\'');
  return out;
}

void write_file(const std::filesystem::path& path, std::string_view text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
}

bool holds(mosa::Machine& machine, const std::string& goal) {
  return machine.query(goal).kind == mosa::StopKind::Success;
}

struct CerrCapture {
  std::ostringstream buf;
  std::streambuf* saved = std::cerr.rdbuf(buf.rdbuf());
  CerrCapture() = default;
  ~CerrCapture() { restore(); }
  CerrCapture(const CerrCapture&) = delete;
  CerrCapture& operator=(const CerrCapture&) = delete;
  void restore() {
    if (saved == nullptr) return;
    std::cerr.rdbuf(saved);
    saved = nullptr;
  }
};

// 墓標残存中の resolve_user が default_import (user) と新規 import を解決し、開いた選択点も完走する。
void check_tombstone_resolve_and_import() {
  const auto src_file = tmp_file("tombstone_src_m.pl");
  write_file(src_file, ":- module(src_m, [p/1]).\np(from_src).\n");
  const std::string src_q = prolog_path(src_file);
  auto machine = mosa::Machine::create();
  const std::string setup_user = "p(from_user).\n";
  const std::string setup_tm = ":- module(tm, []).\n:- dynamic(p/1).\np(old1).\np(old2).\n";
  mosa_test::check(machine->load_program(setup_user).ok && machine->load_program(setup_tm).ok, "tombstone setup");
  mosa_test::check(
      holds(*machine,
            "findall(X, (tm:p(X), (X == old1 -> ("
            "abolish(tm:p/1), "
            "tm:p(U), U == from_user, "
            "tm:use_module(" + src_q + ", [p/1]), "
            "tm:p(S), S == from_src"
            ") ; true)), L), L == [old1, old2]."),
      "resolve_user falls through tombstone to user and then to new import while open scan finishes");
  mosa_test::check(holds(*machine, "tm:p(from_src), \\+ tm:p(old1)."),
                   "new query sees import, not old tm:p/1");
  std::error_code ec;
  std::filesystem::remove(src_file, ec);
}

// 開いた選択点が残ったまま abolish した後でも、next() が残りの旧解を返し、新定義も独立して動く。
void check_tombstone_open_scan_and_revive() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const std::string setup = ":- dynamic(q/1).\nq(old1).\nq(old2).\n";
  mosa_test::check(machine->load_program(setup).ok, "revive setup");
  mosa_test::check(
      holds(*machine,
            "findall(X, (q(X), (X == old1 -> (abolish(q/1), assertz(q(new1))) ; true)), L), L == [old1, old2]."),
      "open scan finishes old clauses while assertz revives tombstone");
  const auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("q"), 1});
  mosa_test::check(pred != nullptr && !pred->abolished && holds(*machine, "findall(X, q(X), L), L == [new1]."),
                   "new query sees only revived clause");
}

// owned_pred は非廃止局所枠 → 明示 import → 廃止済み局所枠の優先順位で対象を選ぶ。
void check_owned_pred_prefers_import_over_tombstone() {
  const auto src_file = tmp_file("tombstone_imp_src.pl");
  write_file(src_file, ":- module(imp_src, [r/1]).\n:- dynamic(r/1).\nr(s1).\n");
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const std::string src_q = prolog_path(src_file);
  const std::string setup = ":- module(own_m, []).\n:- dynamic(r/1).\nr(o1).\nr(o2).\n";
  mosa_test::check(machine->load_program(setup).ok, "owned setup");
  mosa_test::check(machine->load_program(":- use_module(" + src_q + ", []).\n").ok, "owned load src");
  mosa_test::check(
      holds(*machine,
            "findall(X, (own_m:r(X), (X == o1 -> ("
            "abolish(own_m:r/1), "
            "own_m:use_module(" + src_q + ", [r/1]), "
            "assertz(own_m:r(s2)), "
            "clause(own_m:r(s2), true), "
            "retract(own_m:r(s1)), "
            "retractall(own_m:r(s2)), "
            "assertz(own_m:r(s3))"
            ") ; true)), L), L == [o1, o2]."),
      "database ops target explicit import instead of local tombstone");
  mosa_test::check(holds(*machine, "findall(X, imp_src:r(X), L), L == [s3]."),
                   "import target received assertz/retract/retractall");
  mosa_test::check(holds(*machine, "abolish(own_m:r/1), \\+ current_predicate(imp_src:r/1)."),
                   "abolish through own_m targets imp_src:r/1");
  mosa_test::check(holds(*machine, "assertz(own_m:r(from_revive)), imp_src:r(from_revive).") &&
                       impl.atoms.intern("own_m") != 0,
                   "assertz through own_m recreates imp_src:r/1");
  std::error_code ec;
  std::filesystem::remove(src_file, ec);
}

// 旧 meta_predicate を持つ動的述語を墓標化した後、assertz / dynamic / clause ロードの各経路で
// 旧 meta_predicate が復活しないことを検証する。
void check_tombstone_clears_old_meta_on_all_revive_paths() {
  const std::string base = ":- dynamic(mp/1).\n:- meta_predicate(mp(0)).\nmp(user:a).\nmp(user:b).\n";
  const auto action_file = tmp_file("tombstone_meta_action.pl");
  for (const std::string_view revive_kind : {"assertz", "dynamic", "clause"}) {
    auto machine = mosa::Machine::create();
    auto& impl = mosa::engine_impl(*machine);
    mosa_test::check(machine->load_program(base).ok, "meta clear load " + std::string{revive_kind});
    const std::string action_text = revive_kind == "dynamic"
                                        ? ":- dynamic(mp/1).\n"
                                        : revive_kind == "clause"
                                              ? "mp(new).\n"
                                              : ":- assertz(mp(new)).\n";
    write_file(action_file, action_text);
    const std::string file_q = prolog_path(action_file);
    mosa_test::check(
        holds(*machine,
              "findall(X, (mp(X), (X == a -> (abolish(mp/1), consult(" + file_q + ")) ; true)), L), L == [a, user:b]."),
        "meta clear abolish and revive: " + std::string{revive_kind});
    const auto* revived = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("mp"), 1});
    mosa_test::check(revived != nullptr && !revived->abolished && revived->meta.empty() && !revived->meta_declared,
                     "revived predicate has no stale meta: " + std::string{revive_kind});
  }
  std::error_code ec;
  std::filesystem::remove(action_file, ec);
}

// 墓標に対する meta_predicate 宣言は pending_meta に入り、3 復活経路すべてで引き取られ、失敗ロードで巻き戻る。
void check_tombstone_pending_meta_and_rollback() {
  const auto bad_file = tmp_file("tombstone_pm_bad.pl");
  const auto good_file = tmp_file("tombstone_pm_good.pl");
  write_file(bad_file, ":- meta_predicate(pm(0)).\nbroken(\n");
  const std::string bad_q = prolog_path(bad_file);
  for (const std::string_view revive_kind : {"assertz", "dynamic", "clause"}) {
    auto machine = mosa::Machine::create();
    auto& impl = mosa::engine_impl(*machine);
    const std::string base = ":- dynamic(pm/1).\npm(a).\npm(b).\n";
    mosa_test::check(machine->load_program(base).ok, "pending meta load");
    const std::string body = revive_kind == "assertz"
                                 ? ":- meta_predicate(pm(0)).\n:- initialization(assertz(pm(x))).\n"
                                 : revive_kind == "dynamic"
                                       ? ":- meta_predicate(pm(0)).\n:- dynamic(pm/1).\n"
                                       : ":- meta_predicate(pm(0)).\npm(x).\n";
    write_file(good_file, body);
    const std::string good_q = prolog_path(good_file);
    CerrCapture err;
    const bool ok = holds(
        *machine,
        "once((pm(X), X == a, abolish(pm/1), \\+ consult(" + bad_q + "), consult(" + good_q + "))).");
    err.restore();
    mosa_test::check(ok, "pending meta bad then good load under open scan: " + std::string{revive_kind} +
                             ", err=[" + err.buf.str() + "]");
    const auto* adopted = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("pm"), 1});
    mosa_test::check(adopted != nullptr && !adopted->abolished && adopted->meta.size() == 1 &&
                         adopted->meta[0].kind == mosa::MetaArg::Kind::Goal && adopted->meta[0].extra == 0 &&
                         holds(*machine, "once(predicate_property(pm(_), meta_predicate(pm(0))))."),
                     "pending meta adopted on " + std::string{revive_kind});
  }
  // 失敗ロード単体で pending_meta が残らないことも確認する。
  auto rb = mosa::Machine::create();
  auto& rb_impl = mosa::engine_impl(*rb);
  mosa_test::check(rb->load_program(":- dynamic(pm/1).\npm(a).\npm(b).\n").ok, "pending rb load");
  bool rb_ok = false;
  {
    CerrCapture err;
    rb_ok = holds(
        *rb, "findall(X, (pm(X), (X == a -> (abolish(pm/1), \\+ consult(" + bad_q +
                 "), assertz(pm(z))) ; true)), L), L == [a, b].");
  }
  const auto* rb_pred = mosa::find_pred(rb_impl, mosa::PredKey{rb_impl.user_module, rb_impl.atoms.intern("pm"), 1});
  mosa_test::check(rb_ok && rb_pred != nullptr && rb_pred->meta.empty(),
                   "failed load rolled back pending_meta before assertz");
  std::error_code ec;
  std::filesystem::remove(bad_file, ec);
  std::filesystem::remove(good_file, ec);
}

// 墓標＋取り込み済みの名前への meta_predicate / dynamic / 節定義は import_into 衝突になり、
// 同一ファイル内 abolish 後の別述語を挟んだ再定義は clauses_apart にならない。
void check_tombstone_conflicts_and_redefine_gap() {
  const auto mod_file = tmp_file("tombstone_conflict_mod.pl");
  const auto decl_file = tmp_file("tombstone_conflict_decl.pl");
  write_file(mod_file, ":- module(cm_src, [cp/1]).\ncp(1).\n");
  const std::string mod_q = prolog_path(mod_file);
  const std::string decl_q = prolog_path(decl_file);
  for (const std::string_view decl : {":- meta_predicate(cp(0)).\n", ":- dynamic(cp/1).\n", "cp(2).\n"}) {
    auto machine = mosa::Machine::create();
    const std::string setup = ":- dynamic(cp/1).\ncp(a).\ncp(b).\n";
    mosa_test::check(machine->load_program(setup).ok, "conflict setup");
    write_file(decl_file, decl);
    CerrCapture err;
    const bool ok = holds(
        *machine,
        "findall(X, (cp(X), (X == a -> (abolish(cp/1), use_module(" + mod_q + ", [cp/1]), \\+ consult(" + decl_q +
            ")) ; true)), L), L == [a, b].");
    err.restore();
    mosa_test::check(ok && err.buf.str().find("import_into") != std::string::npos,
                     "expected import_into conflict for " + std::string{decl} + ", got [" + err.buf.str() + "]");
  }
  const auto gap_file = tmp_file("tombstone_gap.pl");
  const auto gap_wrap = tmp_file("tombstone_gap_wrap.pl");
  write_file(gap_file, ":- dynamic(gp/1).\ngp(a).\nother_pred(1).\n:- abolish(gp/1).\ngp(b).\n");
  write_file(gap_wrap, ":- consult(" + prolog_path(gap_file) + "), true.\n");
  auto gap_machine = mosa::Machine::create();
  mosa_test::check(gap_machine->load_program(":- dynamic(gp/1).\ngp(1).\ngp(2).\n").ok, "gap setup");
  mosa_test::check(
      holds(*gap_machine,
            "findall(X, (gp(X), (X == 1 -> consult(" + prolog_path(gap_wrap) + ") ; true)), L), L == [1, 2]."),
      "gap redefine after abolish avoids clauses_apart");
  mosa_test::check(holds(*gap_machine, "findall(X, gp(X), L), L == [b]."), "gap redefined clause active");
  std::error_code ec;
  std::filesystem::remove(mod_file, ec);
  std::filesystem::remove(decl_file, ec);
  std::filesystem::remove(gap_file, ec);
  std::filesystem::remove(gap_wrap, ec);
}

// 選択点残存中の abolish 後に表へ残った墓標を lgt_import_libraries と export_warnings が未存在扱いする。
void check_tombstone_lgt_libs_and_export_warnings() {
  auto lgt = mosa::Machine::create();
  auto& lgt_impl = mosa::engine_impl(*lgt);
  mosa_test::check(lgt->load_program(":- dynamic(append/3).\nappend(1, 2, 3).\nappend(4, 5, 6).\n").ok, "lgt setup");
  // 開いた選択点の下で load_program の指令として abolish し、実際の abolish_open 墓標を作る。
  const auto lgt_open = lgt->query("append(A, B, C).");
  mosa_test::check(lgt_open.kind == mosa::StopKind::Success && lgt_open.more, "lgt open append");
  mosa_test::check(lgt->load_program(":- abolish(append/3).\n").ok, "lgt abolish via directive");
  const auto* app_pred =
      mosa::find_pred(lgt_impl, mosa::PredKey{lgt_impl.user_module, lgt_impl.atoms.intern("append"), 3});
  mosa_test::check(app_pred != nullptr && app_pred->abolished, "lgt append tombstone created");
  mosa::lgt_import_libraries(*lgt);
  mosa_test::check(holds(*lgt, "append([a], [b], [a, b])."), "lgt imports lists:append/3 over tombstone");

  auto exp = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*exp);
  mosa_test::check(exp->load_program(":- module(em, [ep/1]).\n:- dynamic(ep/1).\nep(1).\nep(2).\n").ok, "exp setup");
  const auto exp_open = exp->query("em:ep(X).");
  mosa_test::check(exp_open.kind == mosa::StopKind::Success && exp_open.more, "exp open ep");
  mosa_test::check(exp->load_program(":- abolish(em:ep/1).\n").ok, "exp abolish via directive");
  const auto* ep_pred = mosa::find_pred(impl, mosa::PredKey{impl.atoms.intern("em"), impl.atoms.intern("ep"), 1});
  mosa_test::check(ep_pred != nullptr && ep_pred->abolished, "exp ep tombstone created");
  mosa::Module* mod = mosa::find_module(impl, impl.atoms.intern("em"));
  mosa_test::check(mod != nullptr, "exp module exists");
  mod->file = "em.pl";
  mosa::TranslationLog log;
  log.files.push_back(mosa::TranslationLog::File{"em.pl", "", 1, 1, false});
  const mosa::codegen::DisplayNames names{"em.pl"};
  const auto errors = mosa::codegen::export_warnings(impl, log, names, false);
  mosa_test::check(errors.size() == 1 && errors[0].find("em:ep/1") != std::string::npos,
                   "export_warnings reports tombstoned export em:ep/1");
}

// 入れ子 consult における mark_seen/restore_seen が abolished 墓標を未存在扱いすることを検証する。
void check_tombstone_nested_consult_marks() {
  const auto child_meta = tmp_file("tombstone_nest_child_meta.pl");
  const auto parent_meta = tmp_file("tombstone_nest_parent_meta.pl");
  const auto wrap_meta = tmp_file("tombstone_nest_wrap_meta.pl");
  write_file(child_meta, "pm(user:1).\n");
  write_file(parent_meta, ":- meta_predicate(pm(0)).\n:- consult(" + prolog_path(child_meta) + ").\npm(user:2).\n");
  write_file(wrap_meta, ":- consult(" + prolog_path(parent_meta) + "), true.\n");
  {
    auto machine = mosa::Machine::create();
    auto& impl = mosa::engine_impl(*machine);
    mosa_test::check(machine->load_program(":- dynamic(pm/1).\npm(user:a).\npm(user:b).\n").ok, "nest meta setup");
    mosa_test::check(
        holds(*machine,
              "findall(X, (pm(X), (X == user:a -> (abolish(pm/1), consult(" + prolog_path(wrap_meta) + ")) ; true)),"
              " L), L == [user:a, b]."),
        "nest meta consult over tombstone");
    const auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("pm"), 1});
    mosa_test::check(pred != nullptr && !pred->abolished && pred->meta.size() == 1 &&
                         holds(*machine, "once(predicate_property(pm(_), meta_predicate(pm(0)))).") &&
                         holds(*machine, "findall(X, pm(X), L), L == [2]."),
                     "parent meta_predicate preserved when child consult revives tombstone");
  }
  const auto child_ab = tmp_file("tombstone_nest_child_ab.pl");
  const auto parent_ab = tmp_file("tombstone_nest_parent_ab.pl");
  const auto wrap_ab = tmp_file("tombstone_nest_wrap_ab.pl");
  write_file(child_ab, ":- abolish(dm/1).\n");
  write_file(parent_ab, ":- dynamic(dm/1).\ndm(1).\n:- consult(" + prolog_path(child_ab) + ").\nother_sep(ok).\ndm(2).\n");
  write_file(wrap_ab, ":- consult(" + prolog_path(parent_ab) + "), true.\n");
  {
    auto machine = mosa::Machine::create();
    auto& impl = mosa::engine_impl(*machine);
    mosa_test::check(machine->load_program(":- dynamic(dm/1).\ndm(a).\ndm(b).\n").ok, "nest abolish setup");
    mosa_test::check(
        holds(*machine,
              "findall(X, (dm(X), (X == a -> consult(" + prolog_path(wrap_ab) + ") ; true)), L), L == [a, b]."),
        "nest abolish consult under open scan");
    const auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("dm"), 1});
    mosa_test::check(pred != nullptr && !pred->abolished && !pred->dynamic &&
                         holds(*machine, "once(predicate_property(dm(_), static)).") &&
                         holds(*machine, "findall(X, dm(X), L), L == [2]."),
                     "redefinition after child consult tombstone abolish becomes static");
  }
  std::error_code ec;
  std::filesystem::remove(child_meta, ec);
  std::filesystem::remove(parent_meta, ec);
  std::filesystem::remove(wrap_meta, ec);
  std::filesystem::remove(child_ab, ec);
  std::filesystem::remove(parent_ab, ec);
  std::filesystem::remove(wrap_ab, ec);
}

}  // namespace

int main() {
  check_tombstone_resolve_and_import();
  check_tombstone_open_scan_and_revive();
  check_owned_pred_prefers_import_over_tombstone();
  check_tombstone_clears_old_meta_on_all_revive_paths();
  check_tombstone_pending_meta_and_rollback();
  check_tombstone_conflicts_and_redefine_gap();
  check_tombstone_lgt_libs_and_export_warnings();
  check_tombstone_nested_consult_marks();
  return mosa_test::failures() == 0 ? 0 : 1;
}
