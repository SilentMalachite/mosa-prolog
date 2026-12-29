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

}  // namespace

int main() {
  check_orphan_spy_removed();
  check_retargeted_spy_restored();
  check_retargeted_spy_after_abolish();
  return mosa_test::failures() == 0 ? 0 : 1;
}
