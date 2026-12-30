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
#include <memory>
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

// M-7: 小ヒープ上限下で大量ヒープ・束縛・portray 内 halt を残した後の consult/load_program が
// drop_run でヒープと実行状態を解放して成功することを検証する。
void check_m7_heap_limit_and_portray_halt() {
  auto machine = mosa::Machine::create(512U * 1024U);
  auto& impl = mosa::engine_impl(*machine);
  const std::string builder =
      "build(0, []) :- !.\nbuild(N, [N|T]) :- N > 0, N1 is N - 1, build(N1, T).\n"
      "p(1).\np(2).\n";
  mosa_test::check(machine->load_program(builder).ok, "m7 heap setup");
  const auto stopped = machine->query("p(X), build(18000, L), halt(3).");
  mosa_test::check(stopped.kind == mosa::StopKind::Halt && stopped.halt_code == 3, "m7 heap halt");
  mosa_test::check(impl.heap.size() > 35000U && !impl.bindings.empty(), "m7 heap used before load");
  // drop_run でヒープを解放していなければ 512 KiB 上限で再度 build(18000, _) を実行すると heap_limit に達する。
  mosa_test::check(machine->load_program("q(after_heap).\n:- build(18000, _).\n").ok,
                   "m7 load_program frees halted heap before directive");
  mosa_test::check(impl.heap.size() == 0 && impl.bindings.empty() && impl.ip == mosa::kNoFrame &&
                       impl.pending_cleanups.empty(),
                   "m7 runtime state cleared after load_program");
  const auto next = machine->next();
  mosa_test::check(next.kind == mosa::StopKind::Halt && next.halt_code == 3, "m7 heap next keeps halt(3)");
  // portray/1 内からの halt(9) で継続枠 ip が残る経路も後続 load_program で安全に片付くことを確認する。
  mosa_test::check(machine->load_program("portray(boom) :- halt(9).\n").ok, "m7 portray setup");
  const auto p_halt = machine->query("print(boom).");
  mosa_test::check(p_halt.kind == mosa::StopKind::Halt && p_halt.halt_code == 9, "m7 portray halted");
  mosa_test::check(machine->load_program("portray_ok(yes).\n").ok && impl.ip == mosa::kNoFrame,
                   "m7 load after portray halt");
  const auto p_next = machine->next();
  mosa_test::check(p_next.kind == mosa::StopKind::Halt && p_next.halt_code == 9, "m7 portray next keeps halt(9)");
  mosa_test::check(machine->query("portray_ok(yes).").kind == mosa::StopKind::Success, "m7 query after portray halt");
}

// M-7: 埋め込み API の Machine::halt()（halt_pending）直後に next() を挟まず consult/load_program しても
// 選択点・後始末・ヒープを破棄して成功し、元の halt_code（または新ディレクティブの halt）を保つ。
void check_m7_after_embedding_halt() {
  const auto file = tmp_file("w4_m7_embed_halt.pl");
  write_file(file, "p(1).\np(2).\nq(1).\n");
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  impl.message_lang = mosa::MessageLanguage::En;
  mosa_test::check(machine->load_program(":- dynamic(ran_cleanup/0).\n").ok, "m7 embed load ran_cleanup");
  mosa_test::check(machine->consult(mosa::utf8_from_path(file)), "m7 embed load");
  const auto first = machine->query("setup_call_cleanup(true, p(X), assertz(ran_cleanup)).");
  mosa_test::check(first.kind == mosa::StopKind::Success && first.more, "m7 embed open choice");
  machine->halt(17);
  write_file(file, "p(after_embed).\n");
  mosa_test::check(machine->consult(mosa::utf8_from_path(file)), "m7 embed consult succeeds without next()");
  mosa_test::check(machine->load_program("p(after_embed_load).\n").ok, "m7 embed load_program succeeds");
  const auto next = machine->next();
  mosa_test::check(next.kind == mosa::StopKind::Halt && next.halt_code == 17, "m7 embed next keeps halt(17)");
  mosa_test::check(machine->query("p(after_embed_load), \\+ current_predicate(q/1), \\+ ran_cleanup.").kind ==
                       mosa::StopKind::Success,
                   "m7 embed query sees new definition and cleanup did not run");
  // halt_pending 中の load_program 内で新たな halt(5) が発生した場合は新しい halt_code が優先される。
  const auto open2 = machine->query("(X = 1 ; X = 2).");
  mosa_test::check(open2.kind == mosa::StopKind::Success && open2.more, "m7 embed open2");
  machine->halt(17);
  mosa_test::check(!machine->load_program(":- halt(5).\n").ok, "m7 embed directive halt(5) stops load");
  const auto next2 = machine->next();
  mosa_test::check(next2.kind == mosa::StopKind::Halt && next2.halt_code == 5 && !impl.halt_pending,
                   "m7 embed directive halt(5) overrides old halt_pending(17)");
  mosa_test::check(machine->query("p(after_embed_load).").kind == mosa::StopKind::Success,
                   "m7 embed query runs after directive halt(5)");
  std::error_code ec;
  std::filesystem::remove(file, ec);
}

// M-7: halt/halt_pending 後の読み込み中ディレクティブで abort が起きた場合と、abort 後に halt が起きた場合、
// いずれも新しい停止状態だけが残り、旧停止フラグが混在・復活しないことを検証する。
void check_m7_new_stop_overrides_saved() {
  for (const bool via_pending : {false, true}) {
    auto machine = mosa::Machine::create();
    auto& impl = mosa::engine_impl(*machine);
    impl.message_lang = mosa::MessageLanguage::En;
    mosa_test::check(machine->load_program("t.\n").ok, "m7 override setup");
    if (via_pending) {
      const auto open = machine->query("(X = 1 ; X = 2).");
      mosa_test::check(open.kind == mosa::StopKind::Success && open.more, "m7 override pending open");
      machine->halt(17);
    } else {
      const auto stopped = machine->query("halt(7).");
      mosa_test::check(stopped.kind == mosa::StopKind::Halt && stopped.halt_code == 7, "m7 override halt(7)");
    }
    Scripted script{" Call: (1) t ? ", "a", {}, {}, false};
    give_script(*machine, script);
    mosa_test::check(!machine->load_program(":- trace, t.\n").ok && script.used, "m7 override directive abort");
    mosa_test::check(impl.abort_now && !impl.halt_now && !impl.halt_pending,
                     "m7 override abort clears old halt flags");
    mosa_test::check(machine->next().kind == mosa::StopKind::Abort, "m7 override next returns Abort");
    mosa_test::check(machine->query("nodebug, t.").kind == mosa::StopKind::Success, "m7 override query resumes");
  }
  {
    auto machine = mosa::Machine::create();
    auto& impl = mosa::engine_impl(*machine);
    impl.message_lang = mosa::MessageLanguage::En;
    mosa_test::check(machine->load_program("t.\n").ok, "m7 abort->halt setup");
    Scripted script{" Call: (1) t ? ", "a", {}, {}, false};
    give_script(*machine, script);
    mosa_test::check(machine->query("trace, t.").kind == mosa::StopKind::Abort && script.used, "m7 abort->halt abort");
    mosa_test::check(!machine->load_program(":- nodebug, halt(5).\n").ok, "m7 abort->halt directive halt(5)");
    mosa_test::check(impl.halt_now && impl.halt_code == 5 && !impl.abort_now && !impl.halt_pending,
                     "m7 abort->halt clears old abort_now");
    const auto next = machine->next();
    mosa_test::check(next.kind == mosa::StopKind::Halt && next.halt_code == 5 && !impl.abort_now,
                     "m7 abort->halt next returns Halt(5) with no stale abort_now");
  }
}

// M-8: 未定義の別名取り込み述語への spy が取り込み元へ解決され leap で止まり、両名で nospy できる。
void check_m8_alias_spy_undefined() {
  const auto mod_file = tmp_file("w4_m8_mod.pl");
  write_file(mod_file, ":- module(m8, [p/1]).\n:- dynamic(p/1).\n");
  const std::string mod_q = prolog_path(mod_file);
  auto machine = make_machine();
  std::string ports;
  attach_creep(*machine, ports);
  bool ok = false;
  {
    CerrCapture cap;
    ok = machine->load_program(":- use_module(" + mod_q + ", [p/1 as q]).\n").ok &&
         machine->query("spy(q/1), assertz(m8:p(ok)), debug, m8:p(ok), q(ok).").kind == mosa::StopKind::Success;
  }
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
    bool ok = false;
    {
      CerrCapture cap;
      ok = machine->query("spy(q/1).").kind == mosa::StopKind::Success &&
           machine->load_program(":- use_module(" + mod_q + ", [p/1 as q]).\n").ok &&
           machine->query("assertz(m8:p(ok)), debug, m8:p(ok).").kind == mosa::StopKind::Success;
    }
    mosa_test::check(ok && occurrences(ports, " Call: (1) p(ok) ? ") == 1,
                     "m8 early spy retargets via respell_spies, ports=[" + ports + "]");
  }
  {
    auto machine = make_machine();
    std::string ports;
    attach_creep(*machine, ports);
    bool ok = false;
    {
      CerrCapture cap;
      const bool setup_ok =
          machine->load_program(":- use_module(" + mod_q + ", [p/1 as q]).\n:- assertz(m8:p(a)).\n:- assertz(m8:p(b)).\n")
              .ok;
      ok = setup_ok &&
           machine->query(
                      "once((m8:p(X), X == a, abolish(m8:p/1), spy(q/1), assertz(m8:p(new)), debug, m8:p(new))).")
                   .kind == mosa::StopKind::Success;
    }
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
  std::string notice;
  bool spy_ok = false;
  {
    CerrCapture cap;
    spy_ok = machine->query("spy(m8_c:q/1).").kind == mosa::StopKind::Success;
    notice = cap.buf.str();
  }
  const auto m8_mod = impl.atoms.intern("m8_col");
  const auto p_atom = impl.atoms.intern("p");
  mosa_test::check(spy_ok && impl.debug.spies.size() == 1 && impl.debug.spies[0].module == m8_mod &&
                       impl.debug.spies[0].name == p_atom && impl.debug.spies[0].arity == 1,
                   "m8 collision spy targets m8_col:p/1");
  mosa_test::check(notice.find("m8_col:p/1") != std::string::npos,
                   "m8 collision notice names m8_col:p/1, got [" + notice + "]");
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

// M-8: default_import 先（user）の未定義・abolished 別名取り込みに別モジュールの spy(m2:p/1) が誤吸着しない。
void check_m8_default_import_undef() {
  const auto m1_file = tmp_file("w4_m8_di_m1.pl");
  const auto m2_file = tmp_file("w4_m8_di_m2.pl");
  write_file(m1_file, ":- module(m8_di1, [other/1]).\n");
  write_file(m2_file, ":- module(m8_di2, []).\n");
  for (const bool via_tombstone : {false, true}) {
    auto machine = make_machine();
    auto& impl = mosa::engine_impl(*machine);
    std::string ports;
    attach_creep(*machine, ports);
    mosa_test::check(machine->load_program(":- use_module(" + prolog_path(m1_file) + ", [other/1 as p]).\n").ok &&
                         machine->load_program(":- use_module(" + prolog_path(m2_file) + ", []).\n").ok,
                     "m8 di undef setup");
    if (via_tombstone) {
      mosa_test::check(machine->query("m8_di1:assertz(other(a)), m8_di1:assertz(other(b)).").kind ==
                           mosa::StopKind::Success,
                       "m8 di tombstone setup");
      const auto open = machine->query("m8_di1:other(X).");
      mosa_test::check(open.kind == mosa::StopKind::Success && open.more, "m8 di tombstone open");
      mosa_test::check(machine->load_program(":- abolish(m8_di1:other/1).\n").ok, "m8 di tombstone abolish");
    }
    bool spy_ok = false;
    {
      CerrCapture cap;
      spy_ok = machine->query("spy(m8_di2:p/1).").kind == mosa::StopKind::Success;
    }
    const auto m2_atom = impl.atoms.intern("m8_di2");
    const auto p_atom = impl.atoms.intern("p");
    mosa_test::check(spy_ok && impl.debug.spies.size() == 1 && impl.debug.spies[0].module == m2_atom &&
                         impl.debug.spies[0].name == p_atom,
                     "m8 di undef spy stays on m8_di2:p/1");
    mosa_test::check(machine->query("m8_di2:assertz(p(ok)), debug, m8_di2:p(ok).").kind == mosa::StopKind::Success &&
                         ports.find(" Call: (1) p(ok) ? ") != std::string::npos,
                     "m8 di undef leap stops on m8_di2:p(ok), ports=[" + ports + "]");
  }
  std::error_code ec;
  std::filesystem::remove(m1_file, ec);
  std::filesystem::remove(m2_file, ec);
}

// M-8: 公開未定義述語が default_import の定義を実行するとき、spied_call が実呼び出し先（user:p/1）と一致する。
void check_m8_export_undef_call() {
  const auto exp_file = tmp_file("w4_m8_exp_m.pl");
  const auto exp_cli = tmp_file("w4_m8_exp_c.pl");
  write_file(exp_file, ":- module(m8_expm, [p/1, run/1]).\nrun(X) :- p(X).\n");
  write_file(exp_cli, ":- module(m8_expc, []).\n:- use_module(" + prolog_path(exp_file) + ", [p/1 as q]).\n");
  auto machine = make_machine();
  std::string ports;
  attach_creep(*machine, ports);
  mosa_test::check(machine->load_program("p(from_user).\n").ok &&
                       machine->load_program(":- use_module(" + prolog_path(exp_cli) + ", []).\n").ok,
                   "m8 exp call setup");
  bool hit = false;
  {
    CerrCapture cap;
    hit = machine->query("spy(user:p/1), debug, m8_expm:run(X), X == from_user.").kind == mosa::StopKind::Success;
  }
  mosa_test::check(hit && ports.find(" Call: (1) p(") != std::string::npos &&
                       ports.find(" Exit: (1) p(from_user) ? ") != std::string::npos,
                   "m8 exp call hits spy(user:p/1), ports=[" + ports + "]");
  ports.clear();
  bool miss = false;
  {
    CerrCapture cap;
    miss = machine->query("nospyall, spy(m8_expc:q/1), debug, m8_expm:run(X), X == from_user.").kind ==
           mosa::StopKind::Success;
  }
  mosa_test::check(miss && ports.empty(), "m8 exp call does not misfire spy(m8_expc:q/1), ports=[" + ports + "]");
  std::error_code ec;
  std::filesystem::remove(exp_file, ec);
  std::filesystem::remove(exp_cli, ec);
}

// M-8: abolish/1 と再ロード（abolish_stale）で局所述語が消え default_import の別名が露出した際、
// respell_spies が via を更新して別名先呼び出しでも leap が止まることを検証する。
void check_m8_abolish_updates_spy_via() {
  const auto m1_file = tmp_file("w4_m8_ab_m1.pl");
  const auto m2_file = tmp_file("w4_m8_ab_m2.pl");
  write_file(m1_file, ":- module(m8_ab1, [other/1]).\nother(ok).\n");
  write_file(m2_file, ":- module(m8_ab2, []).\n:- dynamic(p/1).\np(local).\n");
  auto machine = make_machine();
  std::string ports;
  attach_creep(*machine, ports);
  mosa_test::check(machine->load_program(":- use_module(" + prolog_path(m1_file) + ", [other/1 as p]).\n").ok &&
                       machine->consult(mosa::utf8_from_path(m2_file)),
                   "m8 ab setup");
  bool ab_ok = false;
  {
    CerrCapture cap;
    ab_ok = machine->query("spy(m8_ab2:p/1), abolish(m8_ab2:p/1), debug, m8_ab1:other(ok).").kind ==
            mosa::StopKind::Success;
  }
  mosa_test::check(ab_ok && ports.find(" Call: (1) other(ok) ? ") != std::string::npos,
                   "m8 abolish updates spy via for default_import alias, ports=[" + ports + "]");
  // 再ロードによる abolish_stale でも via が更新されることを確認する。
  write_file(m2_file, ":- module(m8_ab2, []).\np(local).\n");
  mosa_test::check(machine->consult(mosa::utf8_from_path(m2_file)), "m8 stale reload with p/1");
  ports.clear();
  bool re_spy = false;
  {
    CerrCapture cap;
    re_spy = machine->query("nospyall, spy(m8_ab2:p/1).").kind == mosa::StopKind::Success;
  }
  write_file(m2_file, ":- module(m8_ab2, []).\nkeep(1).\n");
  mosa_test::check(re_spy && machine->consult(mosa::utf8_from_path(m2_file)), "m8 stale reload drops p/1");
  mosa_test::check(machine->query("debug, m8_ab1:other(ok).").kind == mosa::StopKind::Success &&
                       ports.find(" Call: (1) other(ok) ? ") != std::string::npos,
                   "m8 abolish_stale updates spy via for default_import alias, ports=[" + ports + "]");
  std::error_code ec;
  std::filesystem::remove(m1_file, ec);
  std::filesystem::remove(m2_file, ec);
}

// M-8: 読み込み途中（finish_load 前）の add_clause・mark_dynamic（新規作成・墓標復活の計 4 経路）でも
// respell_spies が走り、同一読み込み内の後続ディレクティブで default_import 越しの別名 spy が止まる。
void check_m8_mid_load_directive_updates_spy_via() {
  const auto m1_file = tmp_file("w4_m8_mid_m1.pl");
  const auto m2_file = tmp_file("w4_m8_mid_m2.pl");
  write_file(m1_file, ":- module(m8_mid1, [other/1]).\n");
  write_file(m2_file, ":- module(m8_mid2, []).\n");
  const std::string setup = ":- use_module(" + prolog_path(m1_file) + ", [other/1 as p]).\n"
                            ":- use_module(" + prolog_path(m2_file) + ", []).\n";
  for (const bool is_dynamic : {false, true}) {
    for (const bool via_tombstone : {false, true}) {
      auto machine = make_machine();
      auto& impl = mosa::engine_impl(*machine);
      std::string ports;
      attach_creep(*machine, ports);
      bool ok = false;
      {
        CerrCapture cap;
        ok = machine->load_program(setup).ok;
        if (via_tombstone) {
          ok = ok && machine->query("m8_mid1:assertz(other(a)), m8_mid1:assertz(other(b)).").kind ==
                         mosa::StopKind::Success;
          const auto open = machine->query("m8_mid1:other(X).");
          ok = ok && open.kind == mosa::StopKind::Success && open.more &&
               machine->load_program(":- abolish(m8_mid1:other/1).\n").ok;
        }
        ok = ok && machine->query("spy(m8_mid2:p/1).").kind == mosa::StopKind::Success;
      }
      const auto* before =
          mosa::find_pred(impl, mosa::PredKey{impl.atoms.intern("m8_mid1"), impl.atoms.intern("other"), 1});
      mosa_test::check(via_tombstone ? (before != nullptr && before->abolished) : (before == nullptr),
                       "m8 mid-load precondition state");
      const std::string prog =
          is_dynamic ? ":- dynamic(m8_mid1:other/1).\n:- debug, (m8_mid1:other(ok) -> true ; true).\n"
                     : "m8_mid1:other(ok).\n:- debug, m8_mid1:other(ok).\n";
      {
        CerrCapture cap;
        ok = ok && machine->load_program(prog).ok;
      }
      const std::string_view end_port = is_dynamic ? " Fail: (1) other(ok) ? " : " Exit: (1) other(ok) ? ";
      mosa_test::check(ok && ports.find(" Call: (1) other(ok) ? ") != std::string::npos &&
                           ports.find(end_port) != std::string::npos,
                       "m8 mid-load updates spy via before directive, ports=[" + ports + "]");
    }
  }
  std::error_code ec;
  std::filesystem::remove(m1_file, ec);
  std::filesystem::remove(m2_file, ec);
}

// M-8: declare_module で既存モジュールの exports/imports がクリアされた際も respell_spies が走り、
// 同一読み込み内の後続ディレクティブで default_import 越しの別名 spy が止まる。
void check_m8_redeclare_module_updates_spy_via() {
  const auto m1_file = tmp_file("w4_m8_redecl_m1.pl");
  const auto m2_file = tmp_file("w4_m8_redecl_m2.pl");
  write_file(m1_file, ":- module(m8_rd1, [other/1]).\nother(ok).\n");
  write_file(m2_file, ":- module(m8_rd2, [p/1]).\n");
  auto machine = make_machine();
  std::string ports;
  attach_creep(*machine, ports);
  mosa_test::check(machine->load_program(":- use_module(" + prolog_path(m1_file) + ", [other/1 as p]).\n").ok &&
                       machine->load_program(":- use_module(" + prolog_path(m2_file) + ", []).\n").ok,
                   "m8 redeclare setup");
  bool spy_ok = false;
  {
    CerrCapture cap;
    spy_ok = machine->query("spy(m8_rd2:p/1).").kind == mosa::StopKind::Success;
  }
  mosa_test::check(spy_ok, "m8 redeclare spy(m8_rd2:p/1)");
  write_file(m2_file, ":- module(m8_rd2, []).\n:- debug, m8_rd1:other(ok).\n");
  mosa_test::check(machine->consult(mosa::utf8_from_path(m2_file)) &&
                       ports.find(" Call: (1) other(ok) ? ") != std::string::npos &&
                       ports.find(" Exit: (1) other(ok) ? ") != std::string::npos,
                   "m8 declare_module updates spy via before directive, ports=[" + ports + "]");
  std::error_code ec;
  std::filesystem::remove(m1_file, ec);
  std::filesystem::remove(m2_file, ec);
}
void make_dbg_native_pair(std::unique_ptr<mosa::Machine>& native, std::unique_ptr<mosa::Machine>& interp) {
  const std::string src =
      read_file_text(std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "cpp" / "data" / "dbg_native.pl");
  native = mosa::Machine::create();
  interp = mosa::Machine::create();
  mosa_test::check(native->load_program(":- use_module(library(lists)).\n").ok, "m10 native load lists");
  mosa_test::check(mosa::rt::install_unit(*native, mosa_gen::mdbg_5fnative::unit(src)), "m10 install dbg_native");
  mosa_test::check(interp->load_program(src).ok, "m10 interp load dbg_native");
  auto& n_impl = mosa::engine_impl(*native);
  const auto mod = n_impl.atoms.intern("dbg_native");
  for (const auto& [name, arity] : std::array<std::pair<std::string_view, std::uint16_t>, 5>{
           {{"calc", 2}, {"cmp_all", 2}, {"types_all", 1}, {"lib_call", 2}, {"two_step", 2}}}) {
    const auto* pred = mosa::find_pred(n_impl, mosa::PredKey{mod, n_impl.atoms.intern(name), arity});
    mosa_test::check(pred != nullptr && pred->native != nullptr, "m10 attached " + std::string{name});
  }
}

// M-10: mosac 生成単位で全 5 述語が native 接続された状態でも、trace/leap で IR 実行へ切り替わり全 4 ポートが出る。
void check_m10_inline_and_lib_ports() {
  std::unique_ptr<mosa::Machine> native, interp;
  make_dbg_native_pair(native, interp);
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
  bool leap_ok = false;
  const std::string leap_goal =
      "(nodebug, spy((is)/2), spy((=)/2), spy(integer/1), spy(lists:append/3), debug,"
      " dbg_native:calc(3, 4), dbg_native:types_all(ok), dbg_native:lib_call([a], [a, z])).";
  {
    CerrCapture cap;
    leap_ok = native->query(leap_goal).kind == mosa::StopKind::Success &&
              interp->query(leap_goal).kind == mosa::StopKind::Success;
  }
  mosa_test::check(leap_ok && n_out == i_out && n_out.find(" is ") != std::string::npos &&
                       n_out.find("4=4") != std::string::npos && n_out.find("integer(1)") != std::string::npos &&
                       n_out.find("append([a],[z],") != std::string::npos,
                   "m10 leap matches interpreter and stops at inline and lib spy targets, got [" + n_out + "]");
  mosa_test::check(native->query("(nodebug, dbg_native:calc(4, 5), dbg_native:lib_call([b], [b, z])).").kind ==
                       mosa::StopKind::Success,
                   "m10 succeeds after nodebug");
}

// M-10: debug_on == false で第 1 節がネイティブ選択点を積んだ後に trace/debug を有効化してバックトラックしても、
// redo_native が第 2 節を IR 実行へ切り替えてインライン組込と Lib:G の 4 ポートを出す。
void check_m10_mid_query_redo_native() {
  std::unique_ptr<mosa::Machine> native, interp;
  make_dbg_native_pair(native, interp);
  std::string n_out, i_out;
  attach_creep(*native, n_out);
  attach_creep(*interp, i_out);
  const std::string mid_trace =
      "(nodebug, dbg_native:two_step(X, R), (X == 1 -> (trace, fail) ; R == [3, z])).";
  mosa_test::check(native->query(mid_trace).kind == mosa::StopKind::Success &&
                       interp->query(mid_trace).kind == mosa::StopKind::Success,
                   "m10 mid-query trace succeeds on both");
  mosa_test::check(n_out == i_out && n_out.find(" is ") != std::string::npos &&
                       n_out.find("append([3],[z],") != std::string::npos,
                   "m10 mid-query trace falls back to IR on redo_native, got [" + n_out + "]");
  n_out.clear();
  i_out.clear();
  bool mid_leap_ok = false;
  const std::string mid_leap =
      "(nodebug, nospyall, spy((is)/2), spy(lists:append/3), nodebug,"
      " dbg_native:two_step(X, R), (X == 1 -> (debug, fail) ; R == [3, z])).";
  {
    CerrCapture cap;
    mid_leap_ok = native->query(mid_leap).kind == mosa::StopKind::Success &&
                  interp->query(mid_leap).kind == mosa::StopKind::Success;
  }
  mosa_test::check(mid_leap_ok && n_out == i_out && n_out.find(" is ") != std::string::npos &&
                       n_out.find("append([3],[z],") != std::string::npos,
                   "m10 mid-query leap falls back to IR on redo_native, got [" + n_out + "]");
}

constinit mosa::rt::UnitTag kRedoFallbackTag{};
constexpr std::array<std::uint32_t, 1> kRedoAlt2{mosa::rt::state_of(2, 0)};
constexpr std::array<std::string_view, 3> kRedoAtoms{":", "user", "ok"};
constexpr std::array<mosa::rt::NativeCallee, 1> kRedoCalls{mosa::rt::NativeCallee{"user", "w4_mp_step", 0}};
std::size_t g_w4_mp_native_hits = 0;

mosa::rt::NativeEntry make_entry(std::string_view source, std::string_view name, std::uint16_t arity,
                                 mosa::rt::NativeProc proc) {
  auto tmp = mosa::Machine::create();
  mosa_test::check(tmp->load_program(source).ok, "m10 fallback fingerprint load");
  auto& impl = mosa::engine_impl(*tmp);
  const auto* pred = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern(name), arity});
  mosa_test::check(pred != nullptr, "m10 fallback fingerprint pred");
  return mosa::rt::NativeEntry{"user", name, arity, mosa::clause_fingerprint(impl.atoms, *pred), proc};
}

void w4_mp_proc(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == mosa::rt::kCall) {
    frame = mosa::rt::push_alternative(m, r, frame, &w4_mp_proc, kRedoAlt2);
    return mosa::rt::call_goal(m, r, 0, {}, mosa::rt::frame_cont(r, frame), r.cut);
  }
  if (state == mosa::rt::state_of(2, 0)) {
    ++g_w4_mp_native_hits;
    const mosa::Cell arg0 = mosa::rt::qualify(m, mosa::rt::arg(r, frame, 0), mosa::rt::frame_module(r, frame));
    const std::array<mosa::Cell, 2> parts{mosa::rt::atom_cell(r.atoms[1]), mosa::rt::atom_cell(r.atoms[2])};
    const mosa::Cell expected = mosa::rt::put_struct(mosa::rt::alloc(m, 3), r.atoms[0], parts);
    if (!mosa::rt::unify(m, arg0, expected)) return mosa::rt::fail(m);
    return mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
  }
  mosa::rt::fail(m);
}

void w4_unmapped_proc(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state) {
  if (state == mosa::rt::kCall) {
    frame = mosa::rt::push_alternative(m, r, frame, &w4_unmapped_proc, kRedoAlt2);
    if (!mosa::rt::unify(m, mosa::rt::arg(r, frame, 0), mosa::rt::small_int(1))) return mosa::rt::fail(m);
    return mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
  }
  if (state == mosa::rt::state_of(2, 0)) {
    if (!mosa::rt::unify(m, mosa::rt::arg(r, frame, 0), mosa::rt::small_int(2))) return mosa::rt::fail(m);
    return mosa::rt::proceed(m, mosa::rt::frame_cont(r, frame));
  }
  mosa::rt::fail(m);
}

// M-10: redo_native はデタッチ後の旧世代選択点（meta_predicate 変更後）および節位置非対応の手書き NativeProc で
// enter_clause へ誤遷移せず元の proc へ安全にフォールバックする。
void check_m10_redo_native_detached_and_unmapped() {
  const auto step_file = tmp_file("w4_m10_step.pl");
  const auto repl_file = tmp_file("w4_m10_repl.pl");
  write_file(repl_file, "w4_mp(replaced_without_meta).\n");
  // (consult(F), true) を一般ディレクティブとして run_parked で実行し、外の選択点を parked に退避して置換する。
  write_file(step_file, ":- consult(" + prolog_path(repl_file) + "), true.\n");
  constexpr std::string_view kSrc = ":- meta_predicate(w4_mp(0)).\nw4_mp(_) :- w4_mp_step.\nw4_mp(user:ok).\n"
                                    "w4_unmapped(1).\n";
  const std::array<mosa::rt::NativeEntry, 2> entries{make_entry(kSrc, "w4_mp", 1, &w4_mp_proc),
                                                     make_entry(kSrc, "w4_unmapped", 1, &w4_unmapped_proc)};
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  std::string ports;
  attach_creep(*machine, ports);
  mosa_test::check(mosa::rt::install_unit(
                       *machine, mosa::rt::NativeUnit{"w4_fb", kSrc, &kRedoFallbackTag, entries, kRedoAtoms, kRedoCalls}),
                   "m10 fallback install_unit");
  mosa_test::check(
      machine->load_program("w4_mp_step :- consult(" + prolog_path(step_file) + "), trace, fail.\n").ok,
      "m10 fallback load step");
  g_w4_mp_native_hits = 0;
  // 第 1 節で w4_mp/1 を meta なし定義へ置換（detach_native）した後のバックトラックが旧 meta を保つ。
  mosa_test::check(machine->query("nodebug, w4_mp(ok).").kind == mosa::StopKind::Success && g_w4_mp_native_hits == 1,
                   "m10 detached choice falls back to proc preserving old meta_predicate");
  const auto* after_mp = mosa::find_pred(impl, mosa::PredKey{impl.user_module, impl.atoms.intern("w4_mp"), 1});
  mosa_test::check(after_mp != nullptr && after_mp->native == nullptr && after_mp->meta.empty() &&
                       machine->query("nodebug, w4_mp(replaced_without_meta).").kind == mosa::StopKind::Success,
                   "m10 w4_mp was genuinely detached and replaced without meta_predicate");
  // 1 節しかない w4_unmapped/1 に状態 2<<16 を積む手書き proc でも !position で失敗せず proc へ戻る。
  mosa_test::check(
      machine->query("(nodebug, w4_unmapped(X), (X == 1 -> (trace, fail) ; X == 2)).").kind == mosa::StopKind::Success,
      "m10 unmapped native state falls back to proc instead of failing");
  std::error_code ec;
  std::filesystem::remove(step_file, ec);
  std::filesystem::remove(repl_file, ec);
}

}  // namespace

int main() {
  check_m7_after_halt();
  check_m7_after_abort();
  check_m7_heap_limit_and_portray_halt();
  check_m7_after_embedding_halt();
  check_m7_new_stop_overrides_saved();
  check_m8_alias_spy_undefined();
  check_m8_alias_spy_early_and_tombstone();
  check_m8_alias_spy_no_user_collision();
  check_m8_default_import_undef();
  check_m8_export_undef_call();
  check_m8_abolish_updates_spy_via();
  check_m8_mid_load_directive_updates_spy_via();
  check_m8_redeclare_module_updates_spy_via();
  check_m10_inline_and_lib_ports();
  check_m10_mid_query_redo_native();
  check_m10_redo_native_detached_and_unmapped();
  return mosa_test::failures() == 0 ? 0 : 1;
}
