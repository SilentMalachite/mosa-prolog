// 失敗した読み込みでのスパイポイント巻き戻し（BUG-12B）。
// debugger_test.cpp が 800 行上限に近づいたため分離した。
#include "debugger_support.hpp"

#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {

using namespace debugger_support;

bool load_quiet(mosa::Machine& machine, std::string_view src) {
  std::ostringstream err;
  std::streambuf* saved = std::cerr.rdbuf(err.rdbuf());
  const bool ok = machine.load_program(src).ok;
  std::cerr.rdbuf(saved);
  return ok;
}

std::filesystem::path temp_mod_path() {
  return std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "spy_rollback_mod.pl";
}

struct TempModFile {
  std::filesystem::path path;
  explicit TempModFile(std::string_view text) : path(temp_mod_path()) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
  }
  ~TempModFile() {
    std::error_code ec;
    std::filesystem::remove(path, ec);
  }
};

// 失敗ロードで消滅した新規モジュールの孤児 spy を除去し、既存モジュール上の spy は保持する。
void check_orphan_spy_removed() {
  const std::string bad_mod = ":- module(temp_mod, [secret/0]).\n:- spy(secret/0).\nsecret.\nbroken(\n";
  auto fresh = make_machine();
  auto& fresh_impl = mosa::engine_impl(*fresh);
  mosa_test::check(!load_quiet(*fresh, bad_mod), "spy rollback: bad module load fails");
  mosa_test::check(fresh_impl.debug.spies.empty() && !fresh_impl.debug_on,
                   "spy rollback: orphan spy removed and debug stays off");
  std::ostringstream err;
  std::streambuf* saved_err = std::cerr.rdbuf(err.rdbuf());
  const bool dbg_ok = fresh->query("debugging.").kind == mosa::StopKind::Success;
  std::cerr.rdbuf(saved_err);
  mosa_test::check(dbg_ok && err.str().find("temp_mod") == std::string::npos,
                   "spy rollback: debugging omits vanished module, got [" + err.str() + "]");
  auto kept = make_machine();
  auto& kept_impl = mosa::engine_impl(*kept);
  mosa_test::check(kept->query("spy(keep_me/0).").kind == mosa::StopKind::Success, "spy rollback: spy keep_me");
  mosa_test::check(!load_quiet(*kept, bad_mod), "spy rollback: bad module load fails with existing spy");
  mosa_test::check(kept_impl.debug.spies.size() == 1 && kept_impl.debug.spies[0].module == kept_impl.user_module &&
                       kept_impl.debug.spies[0].name == kept_impl.atoms.intern("keep_me"),
                   "spy rollback: surviving module spy is kept");
}

// 一時モジュールへ書き換えられた事前 spy が、失敗ロードの巻き戻しで user へ戻る。
void check_retargeted_spy_restored() {
  const TempModFile mod(":- module(temp_mod2, [early_p/0]).\nearly_p.\n");
  auto retarget = make_machine();
  auto& rt_impl = mosa::engine_impl(*retarget);
  mosa_test::check(retarget->query("spy(early_p/0).").kind == mosa::StopKind::Success, "spy rollback: spy early_p");
  const std::string use_bad =
      ":- use_module('" + mosa::utf8_from_path(mod.path) + "').\n:- spy(early_p/0).\nbroken(\n";
  mosa_test::check(!load_quiet(*retarget, use_bad), "spy rollback: retargeted bad load fails");
  mosa_test::check(rt_impl.debug.spies.size() == 1 && rt_impl.debug.spies[0].module == rt_impl.user_module &&
                       rt_impl.debug.spies[0].name == rt_impl.atoms.intern("early_p"),
                   "spy rollback: retargeted spy restored to user:early_p/0");
  mosa_test::check(retarget->query("nospy(early_p/0).").kind == mosa::StopKind::Success &&
                       rt_impl.debug.spies.empty(),
                   "spy rollback: nospy removes restored early_p/0");
}

// リターゲット後に一時モジュール側の述語が abolish されても、取り込み表を辿って元の事前 spy を復元する。
void check_retargeted_spy_after_abolish() {
  const TempModFile mod(":- module(temp_mod2, [early_p/0]).\n:- dynamic(early_p/0).\nearly_p.\n");
  const std::string path_text = mosa::utf8_from_path(mod.path);
  {
    auto machine = make_machine();
    auto& impl = mosa::engine_impl(*machine);
    mosa_test::check(machine->query("spy(early_p/0).").kind == mosa::StopKind::Success, "abolish spy: spy early_p");
    const std::string src =
        ":- use_module('" + path_text + "').\n:- spy(early_p/0).\n:- abolish(temp_mod2:early_p/0).\nbroken(\n";
    mosa_test::check(!load_quiet(*machine, src), "abolish spy: bad load fails");
    mosa_test::check(impl.debug.spies.size() == 1 && impl.debug.spies[0].module == impl.user_module &&
                         impl.debug.spies[0].name == impl.atoms.intern("early_p"),
                     "abolish spy: restored user:early_p/0");
    mosa_test::check(machine->query("nospy(early_p/0).").kind == mosa::StopKind::Success &&
                         impl.debug.spies.empty(),
                     "abolish spy: nospy removes early_p/0");
  }
  {
    auto machine = make_machine();
    auto& impl = mosa::engine_impl(*machine);
    mosa_test::check(machine->query("spy(my_p/0).").kind == mosa::StopKind::Success, "abolish alias spy: spy my_p");
    const std::string src = ":- use_module('" + path_text +
                            "', [early_p/0 as my_p]).\n:- spy(my_p/0).\n:- abolish(temp_mod2:early_p/0).\nbroken(\n";
    mosa_test::check(!load_quiet(*machine, src), "abolish alias spy: bad load fails");
    mosa_test::check(impl.debug.spies.size() == 1 && impl.debug.spies[0].module == impl.user_module &&
                         impl.debug.spies[0].name == impl.atoms.intern("my_p"),
                     "abolish alias spy: restored user:my_p/0");
    mosa_test::check(machine->query("nospy(my_p/0).").kind == mosa::StopKind::Success &&
                         impl.debug.spies.empty(),
                     "abolish alias spy: nospy removes my_p/0");
  }
}

// 生存モジュールへの一時リターゲット（素・既存 spy 共存・別名上書き）でも失敗ロード後に元の spy を復元する。
void check_retargeted_spy_surviving_module() {
  const TempModFile mod(":- module(surv_mod, [early_p/0]).\nearly_p.\n");
  const std::string path_text = mosa::utf8_from_path(mod.path);
  {
    auto machine = make_machine();
    auto& impl = mosa::engine_impl(*machine);
    const auto early_p = impl.atoms.intern("early_p");
    const auto surv = impl.atoms.intern("surv_mod");
    mosa_test::check(machine->load_program(":- use_module('" + path_text + "', []).\n").ok, "surv: pre-load empty");
    mosa_test::check(machine->query("spy(early_p/0).").kind == mosa::StopKind::Success, "surv: spy user:early_p/0");
    const std::string bad = ":- use_module('" + path_text + "', [early_p/0]).\n:- spy(early_p/0).\nbroken(\n";
    mosa_test::check(!load_quiet(*machine, bad), "surv: retargeted bad load fails");
    mosa_test::check(mosa::spied(impl, impl.user_module, early_p, 0), "surv: restored user:early_p/0");
    // 生存モジュール surv_mod 上の spy は iso-notes どおり残るため、user:early_p/0 が外れたことだけを確認する。
    mosa_test::check(machine->query("nospy(early_p/0).").kind == mosa::StopKind::Success &&
                         !mosa::spied(impl, impl.user_module, early_p, 0) &&
                         mosa::spied(impl, surv, early_p, 0),
                     "surv: nospy removes restored user:early_p/0 while keeping surv_mod:early_p/0");
    // user を先頭に置いて place_key の present == true（erase）分岐を確実に踏む。
    mosa_test::check(machine->query("nospyall, spy(early_p/0), spy(surv_mod:early_p/0).").kind ==
                         mosa::StopKind::Success,
                     "surv: spy both user and surv_mod");
    mosa_test::check(!load_quiet(*machine, bad), "surv: erase-branch bad load fails");
    mosa_test::check(mosa::spied(impl, impl.user_module, early_p, 0) && mosa::spied(impl, surv, early_p, 0),
                     "surv: both user:early_p/0 and surv_mod:early_p/0 kept after rollback");
  }
  {
    auto machine = make_machine();
    Scripted script{"<never>", "", {}, {}, false};
    give_script(*machine, script);
    const std::string header = ":- module(m_spy, []).\n";
    mosa_test::check(machine->load_program(header).ok, "surv alias: create m_spy");
    mosa_test::check(machine->query("spy(m_spy:my_p/2), debug.").kind == mosa::StopKind::Success,
                     "surv alias: spy m_spy:my_p/2");
    const std::string use = header + ":- use_module(library(lists), [";
    mosa_test::check(machine->load_program(use + "sum_list/2 as my_p]).\nrun(X) :- lists:sum_list([2,3], X).\n").ok,
                     "surv alias: import sum_list");
    mosa_test::check(!load_quiet(*machine, use + "max_list/2 as my_p]).\n:- spy(m_spy:my_p/2).\n:- fail.\n"),
                     "surv alias: reject temp retarget");
    script.text.clear();
    const auto stop = machine->query("m_spy:run(5).");
    mosa_test::check(stop.kind == mosa::StopKind::Success &&
                         script.text.find(" Call: (1) sum_list(") != std::string::npos,
                     "surv alias: leap stops at sum_list after rollback, [" + script.text + "]");
  }
}

// リターゲットではない正規化（重複追加しない）と失敗ロード中の明示 nospy（維持する）を検証する。
void check_spy_rollback_non_retarget_cases() {
  {
    auto machine = mosa::Machine::create();
    auto& impl = mosa::engine_impl(*machine);
    impl.message_lang = mosa::MessageLanguage::En;
    mosa_test::check(machine->query("spy(append/3), use_module(library(lists)).").kind == mosa::StopKind::Success,
                     "norm: spy append/3 then load lists");
    mosa_test::check(!load_quiet(*machine, ":- spy(append/3).\nbroken(\n"), "norm: bad load fails");
    mosa_test::check(impl.debug.spies.size() == 1 && impl.debug.spies[0].module == impl.atoms.intern("lists") &&
                         impl.debug.spies[0].name == impl.atoms.intern("append"),
                     "norm: keeps single lists:append/3 key");
  }
  {
    auto machine = make_machine();
    auto& impl = mosa::engine_impl(*machine);
    mosa_test::check(machine->query("spy(early_p/0).").kind == mosa::StopKind::Success, "nospy: spy early_p/0");
    mosa_test::check(!load_quiet(*machine, ":- nospy(early_p/0).\nbroken(\n"), "nospy: bad load fails");
    mosa_test::check(impl.debug.spies.empty(), "nospy: explicit nospy stays removed");
  }
}

}  // namespace

int main() {
  check_orphan_spy_removed();
  check_retargeted_spy_restored();
  check_retargeted_spy_after_abolish();
  check_retargeted_spy_surviving_module();
  check_spy_rollback_non_retarget_cases();
  return mosa_test::failures() == 0 ? 0 : 1;
}
