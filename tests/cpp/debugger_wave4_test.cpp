// Review 0.5.9 Wave 4 (M-7, M-8, M-10):
// M-7: halt/abort 後の consult/load_program で終了済み選択点を破棄して predicate_running 誤失敗を防ぐ。
// M-8: 未定義／abolished の別名取り込み述語への spy が取り込み元の定義鍵を指す。
// M-10: debug_on 時は翻訳済みネイティブ関数をバイパスしてインライン述語・Lib:G を含め 4 ポートを通す。
#include "debugger_support.hpp"

#include "machine/internal.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"
#include "mosa/runtime.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace mosa_gen::mdbg_5fnative {
mosa::rt::NativeUnit unit(std::string_view source);
}

namespace {

using namespace debugger_support;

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

std::string read_file_text(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream buf;
  buf << in.rdbuf();
  return buf.str();
}

void attach_creep(mosa::Machine& machine, std::string& out) {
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

// M-7: halt 後に選択点と setup_call_cleanup が残っていても置換・削除ロードが成功し、後始末は動かず Halt を保つ。
void check_m7_after_halt() {
  const auto file = tmp_file("w4_m7_halt.pl");
  write_file(file, "p(1).\np(2).\nq(1).\n");
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  impl.message_lang = mosa::MessageLanguage::En;
  mosa_test::check(machine->load_program(":- dynamic(ran_cleanup/0).\n").ok, "m7 halt load ran_cleanup");
  mosa_test::check(machine->consult(mosa::utf8_from_path(file)), "m7 halt load");
  const auto stopped =
      machine->query("setup_call_cleanup(true, (p(X), halt(7)), assertz(ran_cleanup)).");
  mosa_test::check(stopped.kind == mosa::StopKind::Halt && stopped.halt_code == 7, "m7 halt stopped");
  // Skip 状態での halt 後にトレース対象指令がポートを出すことも併せて確認する。
  std::string ports;
  attach_creep(*machine, ports);
  impl.debug_on = true;
  impl.debug.mode = mosa::DebugMode::Skip;
  impl.debug.skip_box = 99;
  write_file(file, "p(new_file).\n:- p(new_file).\n");
  mosa_test::check(machine->consult(mosa::utf8_from_path(file)), "m7 halt consult replaces/deletes");
  mosa_test::check(ports.find(" Call: (1) p(new_file) ? ") != std::string::npos,
                   "m7 halt clears stale skip mode before directive, got [" + ports + "]");
  mosa_test::check(machine->load_program("p(new_load).\n").ok, "m7 halt load_program replaces");
  mosa_test::check(machine->next().kind == mosa::StopKind::Halt, "m7 halt next still Halt");
  mosa_test::check(machine->query("nodebug, p(new_load), \\+ current_predicate(q/1), \\+ ran_cleanup.").kind ==
                       mosa::StopKind::Success,
                   "m7 halt query sees new definition and cleanup did not run");
  std::error_code ec;
  std::filesystem::remove(file, ec);
}

// M-7: デバッガ abort 後に選択点が残っていても consult / load_program の置換・削除が成功し、Abort を保つ。
void check_m7_after_abort() {
  const auto file = tmp_file("w4_m7_abort.pl");
  write_file(file, "t.\np(1).\np(2).\nq(1).\n");
  auto machine = mosa::Machine::create();
  mosa::engine_impl(*machine).message_lang = mosa::MessageLanguage::En;
  mosa_test::check(machine->consult(mosa::utf8_from_path(file)), "m7 abort load");
  Scripted script{" Call: (1) t ? ", "a", {}, {}, false};
  give_script(*machine, script);
  const auto stopped = machine->query("p(X), trace, t.");
  mosa_test::check(stopped.kind == mosa::StopKind::Abort && script.used, "m7 abort stopped");
  write_file(file, "p(after_abort).\n");
  mosa_test::check(machine->consult(mosa::utf8_from_path(file)), "m7 abort consult succeeds");
  mosa_test::check(machine->load_program("p(after_load).\n").ok, "m7 abort load_program succeeds");
  mosa_test::check(machine->next().kind == mosa::StopKind::Abort, "m7 abort next still Abort");
  mosa_test::check(machine->query("nodebug, p(after_load).").kind == mosa::StopKind::Success,
                   "m7 abort query sees new definition");
  std::error_code ec;
  std::filesystem::remove(file, ec);
}

// M-8: 未定義の別名取り込み述語への spy が取り込み元へ解決され leap で止まり、両名で nospy できる。
void check_m8_alias_spy_undefined() {
  const auto mod_file = tmp_file("w4_m8_mod.pl");
  write_file(mod_file, ":- module(m8, [p/1]).\n:- dynamic(p/1).\n");
  const std::string mod_q = prolog_path(mod_file);
  auto machine = make_machine();
  std::string ports;
  attach_creep(*machine, ports);
  std::ostringstream err;
  std::streambuf* saved = std::cerr.rdbuf(err.rdbuf());
  const bool ok = machine->load_program(":- use_module(" + mod_q + ", [p/1 as q]).\n").ok &&
                  machine->query("spy(q/1), assertz(m8:p(ok)), debug, m8:p(ok), q(ok).").kind ==
                      mosa::StopKind::Success;
  std::cerr.rdbuf(saved);
  mosa_test::check(ok && occurrences(ports, " Call: (1) p(ok) ? ") == 1 &&
                       occurrences(ports, " Exit: (1) p(ok) ? ") == 1 &&
                       occurrences(ports, " Call: (1) q(ok) ? ") == 1 &&
                       occurrences(ports, " Exit: (1) q(ok) ? ") == 1,
                   "m8 undefined alias spy stops on both m8:p and q, ports=[" + ports + "]");
  mosa_test::check(machine->query("nospy(q/1).").kind == mosa::StopKind::Success &&
                       mosa::engine_impl(*machine).debug.spies.empty(),
                   "m8 nospy(q/1) removes spy");
  mosa_test::check(machine->query("spy(q/1), nospy(m8:p/1).").kind == mosa::StopKind::Success &&
                       mosa::engine_impl(*machine).debug.spies.empty(),
                   "m8 nospy(m8:p/1) removes spy");
  std::error_code ec;
  std::filesystem::remove(mod_file, ec);
}

// M-8: 事前 spy の respell_spies 付け替え、および abolished 墓標上の別名 spy が assertz 後に止まる。
void check_m8_alias_spy_early_and_tombstone() {
  const auto mod_file = tmp_file("w4_m8_early.pl");
  write_file(mod_file, ":- module(m8, [p/1]).\n:- dynamic(p/1).\n");
  const std::string mod_q = prolog_path(mod_file);
  {
    auto machine = make_machine();
    std::string ports;
    attach_creep(*machine, ports);
    std::ostringstream err;
    std::streambuf* saved = std::cerr.rdbuf(err.rdbuf());
    const bool ok = machine->query("spy(q/1).").kind == mosa::StopKind::Success &&
                    machine->load_program(":- use_module(" + mod_q + ", [p/1 as q]).\n").ok &&
                    machine->query("assertz(m8:p(ok)), debug, m8:p(ok).").kind == mosa::StopKind::Success;
    std::cerr.rdbuf(saved);
    mosa_test::check(ok && occurrences(ports, " Call: (1) p(ok) ? ") == 1,
                     "m8 early spy retargets via respell_spies, ports=[" + ports + "]");
  }
  {
    auto machine = make_machine();
    std::string ports;
    attach_creep(*machine, ports);
    std::ostringstream err;
    std::streambuf* saved = std::cerr.rdbuf(err.rdbuf());
    const bool setup_ok =
        machine->load_program(":- use_module(" + mod_q + ", [p/1 as q]).\n:- assertz(m8:p(a)).\n:- assertz(m8:p(b)).\n")
            .ok;
    const bool ok =
        setup_ok &&
        machine->query(
                   "once((m8:p(X), X == a, abolish(m8:p/1), spy(q/1), assertz(m8:p(new)), debug, m8:p(new))).")
                .kind == mosa::StopKind::Success;
    std::cerr.rdbuf(saved);
    mosa_test::check(ok && ports.find(" Call: (") != std::string::npos && ports.find("p(new) ? ") != std::string::npos,
                     "m8 alias spy over tombstone stops after assertz, ports=[" + ports + "]");
  }
  std::error_code ec;
  std::filesystem::remove(mod_file, ec);
}

// M-8: 自モジュール定義として公開中の未定義別名 spy が user 側の同名別名述語と衝突しないことを検証する。
void check_m8_alias_spy_no_user_collision() {
  const auto src_file = tmp_file("w4_m8_col_src.pl");
  const auto mod_file = tmp_file("w4_m8_col_m.pl");
  const auto cli_file = tmp_file("w4_m8_col_c.pl");
  write_file(src_file, ":- module(m8_src, [other/1]).\nother(2).\n");
  write_file(mod_file, ":- module(m8_col, [p/1]).\n");
  write_file(cli_file, ":- module(m8_c, []).\n:- use_module(" + prolog_path(mod_file) + ", [p/1 as q]).\n");
  auto machine = make_machine();
  auto& impl = mosa::engine_impl(*machine);
  std::string ports;
  attach_creep(*machine, ports);
  mosa_test::check(machine->load_program(":- use_module(" + prolog_path(src_file) + ", [other/1 as p]).\n").ok &&
                       machine->load_program(":- use_module(" + prolog_path(cli_file) + ", []).\n").ok,
                   "m8 collision setup");
  std::ostringstream err;
  std::streambuf* saved = std::cerr.rdbuf(err.rdbuf());
  const bool spy_ok = machine->query("spy(m8_c:q/1).").kind == mosa::StopKind::Success;
  std::cerr.rdbuf(saved);
  const auto m8_mod = impl.atoms.intern("m8_col");
  const auto p_atom = impl.atoms.intern("p");
  mosa_test::check(spy_ok && impl.debug.spies.size() == 1 && impl.debug.spies[0].module == m8_mod &&
                       impl.debug.spies[0].name == p_atom && impl.debug.spies[0].arity == 1,
                   "m8 collision spy targets m8_col:p/1");
  mosa_test::check(err.str().find("m8_col:p/1") != std::string::npos,
                   "m8 collision notice names m8_col:p/1, got [" + err.str() + "]");
  ports.clear();
  mosa_test::check(machine->query("debug, p(2).").kind == mosa::StopKind::Success && ports.empty(),
                   "m8 collision user:p/1 does not fire spy, ports=[" + ports + "]");
  mosa_test::check(machine->query("nospy(p/1).").kind == mosa::StopKind::Success &&
                       impl.debug.spies.size() == 1 && impl.debug.spies[0].module == m8_mod,
                   "m8 collision nospy(p/1) leaves m8_col:p/1 spy");
  ports.clear();
  mosa_test::check(machine->query("m8_col:assertz(p(ok)), debug, m8_col:p(ok).").kind == mosa::StopKind::Success &&
                       ports.find(" Call: (1) p(ok) ? ") != std::string::npos &&
                       ports.find(" Exit: (1) p(ok) ? ") != std::string::npos,
                   "m8 collision leap stops on m8_col:p(ok), ports=[" + ports + "]");
  std::error_code ec;
  std::filesystem::remove(src_file, ec);
  std::filesystem::remove(mod_file, ec);
  std::filesystem::remove(cli_file, ec);
}

// M-10: mosac 生成単位で全 4 述語が native 接続された状態でも、trace/leap で IR 実行へ切り替わり全 4 ポートが出る。
void check_m10_inline_and_lib_ports() {
  const std::string src = read_file_text(std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "cpp" / "data" / "dbg_native.pl");
  auto native = mosa::Machine::create();
  auto interp = mosa::Machine::create();
  mosa_test::check(native->load_program(":- use_module(library(lists)).\n").ok, "m10 native load lists");
  mosa_test::check(mosa::rt::install_unit(*native, mosa_gen::mdbg_5fnative::unit(src)), "m10 install dbg_native");
  mosa_test::check(interp->load_program(src).ok, "m10 interp load dbg_native");
  auto& n_impl = mosa::engine_impl(*native);
  const auto mod = n_impl.atoms.intern("dbg_native");
  for (const auto& [name, arity] : std::array<std::pair<std::string_view, std::uint16_t>, 4>{
           {{"calc", 2}, {"cmp_all", 2}, {"types_all", 1}, {"lib_call", 2}}}) {
    const auto* pred = mosa::find_pred(n_impl, mosa::PredKey{mod, n_impl.atoms.intern(name), arity});
    mosa_test::check(pred != nullptr && pred->native != nullptr, "m10 attached " + std::string{name});
  }
  std::string n_out, i_out;
  attach_creep(*native, n_out);
  attach_creep(*interp, i_out);
  const std::string trace_goal =
      "(trace, dbg_native:calc(3, R), R == 4, dbg_native:cmp_all(2, 3), dbg_native:types_all(ok),"
      " dbg_native:lib_call([a], L), L == [a, z]).";
  mosa_test::check(native->query(trace_goal).kind == mosa::StopKind::Success &&
                       interp->query(trace_goal).kind == mosa::StopKind::Success,
                   "m10 trace goal succeeds on both");
  mosa_test::check(n_out == i_out, "m10 trace output identical between native and interp");
  for (const std::string_view needle :
       {" is ", "4=4", "2=:=2", "2=\\=3", "2<3", "3>2", "2=<3", "3>=2", "var(", "nonvar(", "atom(", "integer(",
        "float(", "number(", "atomic(", "compound(", "append([a],[z],"}) {
    mosa_test::check(n_out.find(needle) != std::string::npos,
                     "m10 trace includes port for [" + std::string{needle} + "], got [" + n_out + "]");
  }
  n_out.clear();
  i_out.clear();
  std::ostringstream err;
  std::streambuf* saved = std::cerr.rdbuf(err.rdbuf());
  const std::string leap_goal =
      "(nodebug, spy((is)/2), spy((=)/2), spy(integer/1), spy(lists:append/3), debug,"
      " dbg_native:calc(3, 4), dbg_native:types_all(ok), dbg_native:lib_call([a], [a, z])).";
  const bool leap_ok = native->query(leap_goal).kind == mosa::StopKind::Success &&
                       interp->query(leap_goal).kind == mosa::StopKind::Success;
  std::cerr.rdbuf(saved);
  mosa_test::check(leap_ok && n_out == i_out && n_out.find(" is ") != std::string::npos &&
                       n_out.find("4=4") != std::string::npos && n_out.find("integer(1)") != std::string::npos &&
                       n_out.find("append([a],[z],") != std::string::npos,
                   "m10 leap matches interpreter and stops at inline and lib spy targets, got [" + n_out + "]");
  mosa_test::check(native->query("(nodebug, dbg_native:calc(4, 5), dbg_native:lib_call([b], [b, z])).").kind ==
                       mosa::StopKind::Success,
                   "m10 succeeds after nodebug");
}

}  // namespace

int main() {
  check_m7_after_halt();
  check_m7_after_abort();
  check_m8_alias_spy_undefined();
  check_m8_alias_spy_early_and_tombstone();
  check_m8_alias_spy_no_user_collision();
  check_m10_inline_and_lib_ports();
  return mosa_test::failures() == 0 ? 0 : 1;
}
