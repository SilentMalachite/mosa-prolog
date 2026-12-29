// レビュー M5。書き込みで開いたファイルは、close も flush_output も無くても、halt とプロセスの終わりで中身が残る。
// mosa（run_session）、埋め込み（Machine）、halt の各経路で確かめる。閉じた流れと読み込みの流れは書き戻さない。

#include "harness.hpp"
#include "machine/internal.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"
#include "mosa/repl.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

std::string tmp_path(std::string_view name) {
  return std::string(MOSA_SOURCE_DIR) + "/tests/tmp/" + std::string(name);
}

// 無いファイルと空のファイルを見分ける。
std::optional<std::string> slurp(const std::string& path) {
  std::ifstream input(mosa::path_from_utf8(path), std::ios::binary);
  if (!input) return std::nullopt;
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

void put_file(const std::string& path, std::string_view bytes) {
  std::ofstream output(mosa::path_from_utf8(path), std::ios::binary | std::ios::trunc);
  output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

void fresh(const std::string& path) {
  std::error_code code;
  std::filesystem::remove(mosa::path_from_utf8(path), code);
}

bool holds(const std::string& path, std::string_view expected) {
  const auto got = slurp(path);
  return got && *got == expected;
}

std::string shown(const std::string& path) {
  const auto got = slurp(path);
  return got ? "[" + *got + "]" : "(missing)";
}

mosa::SessionResult batch(const std::vector<std::string>& words, std::size_t limit = mosa::kDefaultHeapMax) {
  std::vector<std::string_view> args;
  args.reserve(words.size() + 1);
  args.emplace_back("mosa");
  for (const auto& word : words) args.emplace_back(word);
  return mosa::run_session(args, "", false, limit);
}

void check_nul_path() {
  const auto path = tmp_path("r01_original.txt");
  put_file(path, "original");
  auto machine = mosa::Machine::create();
  for (const std::string mode : {"write", "append", "read"}) {
    const auto stop = machine->query("atom_codes(Z,[0]), atom_concat('" + path + "',Z,A), atom_concat(A,'.tmp',F), "
                                     "catch(open(F," + mode + ",_),error(E,_),true), E == domain_error(source_sink,F).");
    mosa_test::check(stop.kind == mosa::StopKind::Success && holds(path, "original"), "NUL path: " + mode);
  }
}

void check_external_append() {
  const auto path = tmp_path("r02_external.txt");
  for (const std::string initial : {"original", ""}) {
    put_file(path, initial);
    auto machine = mosa::Machine::create();
    const auto open = "open('" + path + "',append,_,[alias(out)]).";
    const auto external = [&] { std::ofstream(mosa::path_from_utf8(path), std::ios::binary | std::ios::app)
                                  << ",external"; };
    mosa_test::check(machine->query(open).kind == mosa::StopKind::Success, "idle append opens");
    external();
    const auto idle = machine->query("flush_output(out), close(out).");
    mosa_test::check(idle.kind == mosa::StopKind::Success && holds(path, initial + ",external"), "idle append");
    put_file(path, initial);
    mosa_test::check(machine->query(open).kind == mosa::StopKind::Success, "append opens");
    external();
    const auto flushed = machine->query("write(out,',mine'), flush_output(out).");
    mosa_test::check(flushed.kind == mosa::StopKind::Success && holds(path, initial + ",external,mine"), "append flush");
    external();
    const auto closed = machine->query("write(out,',more'), close(out).");
    mosa_test::check(closed.kind == mosa::StopKind::Success && holds(path, initial + ",external,mine,external,more"),
                     "append after flush");
  }
}

// レビューの再現そのもの。前の中身は write で消えてよいが、新しい中身は残る。
void check_review_repro() {
  const auto path = tmp_path("m5_repro.txt");
  fresh(path);
  const auto goal = "open('" + path + "', write, W), write(W, kept), close(W), open('" + path +
                    "', write, S), write(S, lost).";
  const auto with_t = batch({"-g", goal, "-t", "halt"});
  mosa_test::check(with_t.code == 0, "repro -t halt exit");
  mosa_test::check(holds(path, "lost"), "repro -t halt keeps the new text, got " + shown(path));
  fresh(path);
  const auto inside = batch({"-g", goal.substr(0, goal.size() - 1) + ", halt."});
  mosa_test::check(inside.code == 0, "repro halt in -g exit");
  mosa_test::check(holds(path, "lost"), "repro halt in -g keeps the new text, got " + shown(path));
}

void check_halt_code_and_modes() {
  const auto path = tmp_path("m5_halt3.txt");
  fresh(path);
  const auto halted = batch({"-g", "open('" + path + "', write, S), write(S, three), nl(S), halt(3)."});
  mosa_test::check(halted.code == 3, "halt(3) exit " + std::to_string(halted.code));
  mosa_test::check(holds(path, "three\n"), "halt(3) keeps text, got " + shown(path));
  const auto app = tmp_path("m5_append.txt");
  put_file(app, "old,");
  const auto appended = batch({"-g", "open('" + app + "', append, S), write(S, new), halt."});
  mosa_test::check(appended.code == 0, "append exit");
  mosa_test::check(holds(app, "old,new"), "append keeps old and new, got " + shown(app));
  const auto bin = tmp_path("m5_binary.bin");
  fresh(bin);
  const auto binary = batch({"-g", "open('" + bin + "', write, S, [type(binary)]), put_byte(S, 0), "
                                   "put_byte(S, 255), put_byte(S, 10), halt."});
  mosa_test::check(binary.code == 0, "binary exit");
  mosa_test::check(holds(bin, std::string_view("\x00\xff\n", 3)), "binary bytes kept, got " + shown(bin));
}

// halt を通らない終わり方。ゴールの成功、失敗、例外、ヒープの上限。
void check_ends_without_halt() {
  const auto ok = tmp_path("m5_success.txt");
  fresh(ok);
  const auto succeeded = batch({"-g", "open('" + ok + "', write, S), write(S, done)."});
  mosa_test::check(succeeded.code == 0, "success exit");
  mosa_test::check(holds(ok, "done"), "goal success keeps text, got " + shown(ok));
  const auto no = tmp_path("m5_failure.txt");
  fresh(no);
  const auto failed = batch({"-g", "open('" + no + "', write, S), write(S, before_fail), fail."});
  mosa_test::check(failed.code == 1, "failure exit " + std::to_string(failed.code));
  mosa_test::check(holds(no, "before_fail"), "goal failure keeps text, got " + shown(no));
  const auto ex = tmp_path("m5_throw.txt");
  fresh(ex);
  const auto thrown = batch({"-g", "open('" + ex + "', write, S), write(S, before_throw), throw(oops)."});
  mosa_test::check(thrown.code != 0, "throw exit");
  mosa_test::check(holds(ex, "before_throw"), "uncaught exception keeps text, got " + shown(ex));
}

void check_heap_limit_stop() {
  const auto program = tmp_path("m5_grow.pl");
  put_file(program, "grow(L) :- grow([x|L]).\n");
  const auto out = tmp_path("m5_heap.txt");
  fresh(out);
  const auto stopped = batch({program, "--heap-max", "1", "-g", "open('" + out + "', write, S), write(S, before_limit), "
                                                                "grow([])."});
  mosa_test::check(stopped.code == 2, "heap limit exit " + std::to_string(stopped.code));
  mosa_test::check(holds(out, "before_limit"), "heap limit stop keeps text, got " + shown(out));
}

// 読み込みの指示と initialization(main, main) の中の書き込み。
void check_directive_and_main() {
  const auto out = tmp_path("m5_directive.txt");
  fresh(out);
  const auto program = tmp_path("m5_directive.pl");
  put_file(program, ":- open('" + out + "', write, S), write(S, directive), halt(5).\n:- throw(after).\n");
  const auto directive = batch({program});
  mosa_test::check(directive.code == 5, "directive halt exit " + std::to_string(directive.code));
  mosa_test::check(holds(out, "directive"), "directive halt keeps text, got " + shown(out));
  const auto main_out = tmp_path("m5_main.txt");
  fresh(main_out);
  const auto main_program = tmp_path("m5_main.pl");
  put_file(main_program, ":- initialization(main, main).\nmain :- open('" + main_out +
                             "', write, S), set_output(S), write(via_current), nl.\n");
  const auto mained = batch({main_program});
  mosa_test::check(mained.code == 0, "main exit " + std::to_string(mained.code));
  mosa_test::check(holds(main_out, "via_current\n"), "main via set_output keeps text, got " + shown(main_out));
  mosa_test::check(mained.out.empty(), "main output went to the file, not stdout: " + mained.out);
}

// 対話の halt。端末の入力を与える。
void check_repl_halt() {
  const auto out = tmp_path("m5_repl.txt");
  fresh(out);
  std::vector<std::string_view> args{"mosa"};
  const std::string input = "open('" + out + "', write, S, [alias(m5_repl)]).\nwrite(m5_repl, typed).\nhalt.\n";
  const auto talked = mosa::run_session(args, input, true);
  mosa_test::check(talked.code == 0, "repl exit");
  mosa_test::check(holds(out, "typed"), "repl halt keeps text, got " + shown(out));
}

// 位置を戻して上書きした結果。末尾を切ったり、追記にしたりしない。
void check_reposition() {
  const auto out = tmp_path("m5_reposition.txt");
  fresh(out);
  const auto moved = batch({"-g", "open('" + out + "', write, S, [reposition(true)]), stream_property(S, position(P)), "
                                  "write(S, abc), set_stream_position(S, P), write(S, 'X'), halt."});
  mosa_test::check(moved.code == 0, "reposition exit " + moved.err);
  mosa_test::check(holds(out, "Xbc"), "reposition overwrite kept, got " + shown(out));
}

void check_japanese_path() {
  const auto out = tmp_path("m5_日本語.txt");
  fresh(out);
  const auto wrote = batch({"-g", "open('" + out + "', write, S), write(S, '書き込み'), halt."});
  mosa_test::check(wrote.code == 0, "japanese exit");
  mosa_test::check(holds(out, "書き込み"), "japanese path and text kept, got " + shown(out));
}

// 入れ子の中の halt。with_output_to・findall・\+・catch・print の portray は、どれも中で halt すると外まで止まる。
void check_nested_halt() {
  const std::vector<std::pair<std::string, std::string>> wraps{
      {"with_output_to", "with_output_to(atom(_), (write(S, x), halt))"},
      {"findall", "findall(_, (write(S, x), halt), _)"},
      {"not", "\\+ (write(S, x), halt)"},
      {"catch", "catch((write(S, x), halt), _, true)"},
      {"catch_recovery", "catch((write(S, x), throw(b)), b, halt)"},
  };
  for (const auto& [label, body] : wraps) {
    const auto out = tmp_path("m5_nested_" + label + ".txt");
    fresh(out);
    const auto run = batch({"-g", "open('" + out + "', write, S), " + body + ", write(S, after)."});
    mosa_test::check(run.code == 0, "nested " + label + " exit " + std::to_string(run.code));
    mosa_test::check(holds(out, "x"), "nested " + label + " keeps text, got " + shown(out));
  }
  const auto out = tmp_path("m5_nested_portray.txt");
  fresh(out);
  const auto program = tmp_path("m5_portray.pl");
  // portray の中の現在出力は print の字面へ挟む捕獲用のメモリなので、ここでは別名で直にファイルへ書いた分を見る。
  // 現在出力へ書いた分が halt でも行き先に届くことは portray_halt_test が見る（レビュー L14）。
  put_file(program, ":- dynamic(portray/1).\nportray(boom) :- write(m5_portray, p), halt(6).\n");
  const auto run = batch({program, "-g", "open('" + out + "', write, _, [alias(m5_portray)]), print(boom), "
                                         "write(m5_portray, after)."});
  mosa_test::check(run.code == 6, "nested portray exit " + std::to_string(run.code));
  mosa_test::check(holds(out, "p"), "nested portray keeps text, got " + shown(out));
}

// 埋め込みの halt は Machine が生きている間に書き出す。流れは開いたままで、後の書き込みも残る。
void check_embedded_halt() {
  const auto out = tmp_path("m5_embed_halt.txt");
  fresh(out);
  {
    auto machine = mosa::Machine::create();
    const auto stop = machine->query("open('" + out + "', write, S, [alias(m5_embed)]), write(m5_embed, a), halt.");
    mosa_test::check(stop.kind == mosa::StopKind::Halt, "embed halt stops");
    mosa_test::check(holds(out, "a"), "embed halt flushes before the machine ends, got " + shown(out));
    const auto again = machine->query("write(m5_embed, b), stream_property(S, alias(m5_embed)).");
    mosa_test::check(again.kind == mosa::StopKind::Success, "embed stream stays open after halt");
  }
  mosa_test::check(holds(out, "ab"), "embed writes after halt reach the file at the end, got " + shown(out));
  const auto api = tmp_path("m5_embed_api.txt");
  fresh(api);
  auto machine = mosa::Machine::create();
  const auto opened = machine->query("open('" + api + "', write, S), write(S, api).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "embed api open");
  machine->halt(0);
  mosa_test::check(holds(api, "api"), "Machine::halt flushes, got " + shown(api));
}

// 終わりに書き戻すのは、開いている書き込みの流れだけ。閉じた流れや読み込みの流れが、外で変わった中身を
// 古い写しで上書きしてはならない。
void check_embedded_leaves_others() {
  const auto closed = tmp_path("m5_closed.txt");
  const auto read = tmp_path("m5_read.txt");
  const auto open_one = tmp_path("m5_open.txt");
  put_file(read, "source");
  fresh(open_one);
  {
    auto machine = mosa::Machine::create();
    const auto stop = machine->query("open('" + closed + "', write, C), write(C, inside), close(C), open('" + read +
                                     "', read, R), get_char(R, _), open('" + open_one + "', write, W), write(W, w).");
    mosa_test::check(stop.kind == mosa::StopKind::Success, "embed leaves: query");
    put_file(closed, "outside");
    put_file(read, "changed");
    const auto halted = machine->query("halt.");
    mosa_test::check(halted.kind == mosa::StopKind::Halt, "embed leaves: halt");
    mosa_test::check(holds(closed, "outside") && holds(read, "changed"), "halt leaves closed and read streams");
  }
  mosa_test::check(holds(closed, "outside"), "a closed stream is not written back, got " + shown(closed));
  mosa_test::check(holds(read, "changed"), "a read stream is not written back, got " + shown(read));
  mosa_test::check(holds(open_one, "w"), "the open write stream is written, got " + shown(open_one));
}

// 書いてから保存していない流れだけを書き出す（敵対的レビューの A1〜A3）。開いただけの流れ、flush の後に書いていない
// 流れ、halt で書き出した後に書いていない流れが、後で正しく書かれたファイルや外で変わった中身を潰してはならない。
void check_only_unsaved_streams() {
  const auto idle = tmp_path("m5_idle.txt");
  fresh(idle);
  const auto retried = batch({"-g", "(catch(open('" + idle + "', write, _), _, fail) -> true ; true), open('" + idle +
                                        "', write, S), write(S, result), close(S).", "-t", "halt"});
  mosa_test::check(retried.code == 0, "idle exit");
  mosa_test::check(holds(idle, "result"), "an idle write stream does not empty a file closed later, got " + shown(idle));
  const auto flushed = tmp_path("m5_flushed.txt");
  fresh(flushed);
  {
    auto machine = mosa::Machine::create();
    const auto stop = machine->query("open('" + flushed + "', write, S), write(S, stale), flush_output(S).");
    mosa_test::check(stop.kind == mosa::StopKind::Success && holds(flushed, "stale"), "flush writes");
    put_file(flushed, "fresh");
    const auto halted = machine->query("halt.");
    mosa_test::check(halted.kind == mosa::StopKind::Halt, "flushed: halt");
    mosa_test::check(holds(flushed, "fresh"), "halt does not rewrite a flushed stream, got " + shown(flushed));
  }
  mosa_test::check(holds(flushed, "fresh"), "the end does not rewrite a flushed stream, got " + shown(flushed));
  const auto once = tmp_path("m5_once.txt");
  fresh(once);
  {
    auto machine = mosa::Machine::create();
    const auto stop = machine->query("open('" + once + "', write, S), write(S, halted), halt.");
    mosa_test::check(stop.kind == mosa::StopKind::Halt && holds(once, "halted"), "once: halt writes");
    put_file(once, "host");
  }
  mosa_test::check(holds(once, "host"), "the end does not write again what halt wrote, got " + shown(once));
}

// Grok のレビューの High。close と flush_output で保存したパスは、それより前に書いて放置した別の流れに戻されない。
// 保存の後にその流れがまた書けば、その書き込みが残る。
void check_save_beats_older_edits() {
  const auto closed = tmp_path("m5_close_wins.txt");
  fresh(closed);
  const auto first = batch({"-g", "open('" + closed + "', write, A), write(A, draft), open('" + closed +
                                      "', write, B), write(B, final), close(B).", "-t", "halt"});
  mosa_test::check(first.code == 0 && holds(closed, "final"), "close beats an older edit, got " + shown(closed));
  const auto flushed = tmp_path("m5_flush_wins.txt");
  fresh(flushed);
  const auto second = batch({"-g", "open('" + flushed + "', write, A), write(A, draft), open('" + flushed +
                                       "', write, B), write(B, final), flush_output(B), halt."});
  mosa_test::check(second.code == 0 && holds(flushed, "final"), "flush beats an older edit, got " + shown(flushed));
  const auto later = tmp_path("m5_later_edit.txt");
  fresh(later);
  const auto third = batch({"-g", "open('" + later + "', write, A), write(A, draft), open('" + later +
                                      "', write, B), write(B, final), close(B), write(A, '+late'), halt."});
  mosa_test::check(third.code == 0 && holds(later, "draft+late"), "an edit after the save wins, got " + shown(later));
}

// レビュー 2026-11-20 の H-22。flush で一度保存した流れも、同じファイルを別の流れが保存した後に書けば、続きだけで
// なく全体を書き直す。続きだけを書くと相手の文の上に自分の続きを足し、flush しない場合（aaaacc）と結果が変わる。
void check_flushed_stream_rewrites_whole() {
  const auto closed = tmp_path("h22_close.txt");
  fresh(closed);
  const auto first = batch({"-g", "open('" + closed + "', write, A), write(A, aaaa), flush_output(A), open('" + closed +
                                      "', write, B), write(B, 'BBBBBB'), close(B), write(A, cc), close(A).", "-t",
                            "halt"});
  mosa_test::check(first.code == 0 && holds(closed, "aaaacc"), "h22: close rewrites whole, got " + shown(closed));
  const auto halted = tmp_path("h22_halt.txt");
  fresh(halted);
  const auto second = batch({"-g", "open('" + halted + "', write, A), write(A, aaaa), flush_output(A), open('" +
                                       halted + "', write, B), write(B, 'BBBBBB'), close(B), write(A, cc), halt."});
  mosa_test::check(second.code == 0 && holds(halted, "aaaacc"), "h22: halt rewrites whole, got " + shown(halted));
  // 追記の流れも同じ。開いたときの中身から全体を書く。
  const auto appended = tmp_path("h22_append.txt");
  put_file(appended, "x,");
  const auto third = batch({"-g", "open('" + appended + "', append, A), write(A, aaaa), flush_output(A), open('" +
                                      appended + "', write, B), write(B, 'BBBBBB'), close(B), write(A, cc), close(A).",
                            "-t", "halt"});
  mosa_test::check(third.code == 0 && holds(appended, "x,aaaacc"),
                   "h22: append rewrites whole, got " + shown(appended));
  // 追記の流れは開いたときから元の中身の長さを on_disk に持つので、flush しなくても同じ。前は BBcc を残した。
  const auto opened = tmp_path("h22_append_open.txt");
  put_file(opened, "x,");
  const auto fifth = batch({"-g", "open('" + opened + "', append, A), open('" + opened +
                                      "', write, B), write(B, 'BBBBBB'), close(B), write(A, cc), close(A).", "-t",
                            "halt"});
  mosa_test::check(fifth.code == 0 && holds(opened, "x,cc"), "h22: an opened append stream, got " + shown(opened));
  // 守り。保存の後に書かない流れは、終わりで相手の保存を戻さない。
  const auto idle = tmp_path("h22_idle.txt");
  fresh(idle);
  const auto fourth = batch({"-g", "open('" + idle + "', write, A), write(A, aaaa), flush_output(A), open('" + idle +
                                       "', write, B), write(B, 'BBBBBB'), close(B), halt."});
  mosa_test::check(fourth.code == 0 && holds(idle, "BBBBBB"), "h22: an idle flushed stream stays out, got " +
                                                                  shown(idle));
}

// Muse のレビューの High。同じファイルを読む流れを閉じても、何も保存していないので、書いて放置した流れは halt で残る。
void check_reader_close_keeps_edits() {
  const auto path = tmp_path("m5_reader_close.txt");
  fresh(path);
  const auto result = batch({"-g", "open('" + path + "', write, W), write(W, hello), open('" + path +
                                       "', read, R), close(R).", "-t", "halt"});
  mosa_test::check(result.code == 0 && holds(path, "hello"), "closing a reader keeps the edit, got " + shown(path));
}

// Grok のレビューの Medium。保存はファイルと同じ先頭を書き直さず、続きだけを書く。append の元の中身は切り詰めない。
void check_save_writes_only_the_rest() {
  const auto app = tmp_path("m5_tail.txt");
  put_file(app, "old,");
  {
    auto machine = mosa::Machine::create();
    const auto stop = machine->query("open('" + app + "', append, S, [alias(m5_tail)]), write(m5_tail, new), "
                                     "flush_output(m5_tail).");
    mosa_test::check(stop.kind == mosa::StopKind::Success && holds(app, "old,new"), "tail: first flush");
    // 外で先頭を変える。続きだけを書くなら、この先頭は残る。
    put_file(app, "OLD,NEW");
    const auto halted = machine->query("write(m5_tail, '!'), halt.");
    mosa_test::check(halted.kind == mosa::StopKind::Halt, "tail: halt");
  }
  mosa_test::check(holds(app, "OLD,NEW!"), "the saved prefix is not rewritten, got " + shown(app));
  const auto gone = tmp_path("m5_tail_gone.txt");
  put_file(gone, "old,");
  {
    auto machine = mosa::Machine::create();
    const auto stop = machine->query("open('" + gone + "', append, S, [alias(m5_gone)]), write(m5_gone, new), "
                                     "flush_output(m5_gone).");
    mosa_test::check(stop.kind == mosa::StopKind::Success, "gone: first flush");
    fresh(gone);
    const auto halted = machine->query("write(m5_gone, '!'), halt.");
    mosa_test::check(halted.kind == mosa::StopKind::Halt, "gone: halt");
  }
  mosa_test::check(holds(gone, "old,new!"), "a removed file is written whole again, got " + shown(gone));
  // 位置を戻して 3 バイトの文字を 1 バイトで上書きすると、中身が縮む。ファイルの余りを残さない。
  const auto shrink = tmp_path("m5_shrink.txt");
  fresh(shrink);
  const auto shrunk = batch({"-g", "open('" + shrink + "', write, S, [reposition(true)]), stream_property(S, "
                                    "position(P)), write(S, '日本'), flush_output(S), set_stream_position(S, P), "
                                    "write(S, a), halt."});
  mosa_test::check(shrunk.code == 0 && holds(shrink, "a本"), "a shrunk stream leaves no tail, got " + shown(shrink));
}

}  // namespace

// レビュー R-M08。halt で保存する流れも close と同じく、同じファイルを保存したら他の流れに全体を書き直させる。前は
// 先に開いた B の BBBBBB の上に、flush 済みの A が続きの cc だけを足して BBBBcc にした。
void check_halt_settles_same_file() {
  const auto file = tmp_path("rm08_halt.txt");
  fresh(file);
  const auto run = batch({"-g", "open('" + file + "', write, B), open('" + file + "', write, A), write(A, aaaa), "
                                "flush_output(A), write(B, 'BBBBBB'), write(A, cc), halt."});
  mosa_test::check(run.code == 0 && holds(file, "aaaacc"), "rm08: halt rewrites whole, got " + shown(file));
}

// BUG-13A。複数の append ストリームが同じファイルへ追記保存しても、他の append ストリームを trunc 化させず全追記を残す。
void check_multi_append_no_trunc() {
  const auto path = tmp_path("bug13_multi_append.txt");
  put_file(path, "INIT\n");
  {
    auto machine = mosa::Machine::create();
    const auto first = machine->query("open('" + path + "', append, _, [alias(b13_s1)]), open('" + path +
                                      "', append, _, [alias(b13_s2)]), write(b13_s1, 'TX1\\nTX2\\n'), close(b13_s1), "
                                      "open('" + path + "', append, S3), write(S3, 'TX3\\n'), close(S3).");
    mosa_test::check(first.kind == mosa::StopKind::Success, "bug13a: first appends");
    std::ofstream(mosa::path_from_utf8(path), std::ios::binary | std::ios::app) << "EXT\n";
    const auto tail = machine->query("write(b13_s2, 'tail\\n'), close(b13_s2).");
    mosa_test::check(tail.kind == mosa::StopKind::Success, "bug13a: second append close");
    mosa_test::check(holds(path, "INIT\nTX1\nTX2\nTX3\nEXT\ntail\n"),
                     "bug13a: multi append close keeps all writes, got " + shown(path));
  }
  const auto halt_path = tmp_path("bug13_multi_append_halt.txt");
  put_file(halt_path, "HEAD\n");
  const auto halted = batch({"-g", "open('" + halt_path + "', append, S1), open('" + halt_path +
                                       "', append, S2), write(S1, 'SAVED\\n'), close(S1), write(S2, 'z\\n'), halt."});
  mosa_test::check(halted.code == 0 && holds(halt_path, "HEAD\nSAVED\nz\n"),
                   "bug13a: halt append keeps closed append, got " + shown(halt_path));
  put_file(halt_path, "HEAD\n");
  const auto both = batch({"-g", "open('" + halt_path + "', append, S1), open('" + halt_path +
                                     "', append, S2), write(S1, 'a\\n'), write(S2, 'b\\n'), halt."});
  mosa_test::check(both.code == 0 && holds(halt_path, "HEAD\na\nb\n"),
                   "bug13a: halt keeps both open appends, got " + shown(halt_path));
}

// BUG-13B（1）。open(F, write, S) がヒープ上限で失敗しても、既存ファイルを 0 バイトへ切り詰めて破壊しない。
void check_failed_write_open_keeps_file() {
  const auto path = tmp_path("bug13_oom_keep.txt");
  for (const std::string pred : {"try_open", "try_open_bom"}) {
    bool saw_limit = false;
    for (std::size_t leave = 0; leave <= 48; ++leave) {
      auto machine = mosa::Machine::create(16384);
      mosa_test::check(machine->load_program("try_open(F) :- open(F, write, S), close(S).\n"
                                             "try_open_bom(F) :- open(F, write, S, [bom(true)]), close(S).\n").ok,
                       "bug13b: load " + pred);
      put_file(path, "important");
      const std::size_t room = machine->heap().limit() - machine->heap().size();
      const std::size_t hold = room > leave ? room - leave : 0;
      machine->heap().hold(hold);
      bool threw = false;
      try {
        (void)machine->query(pred + "('" + path + "').");
      } catch (const mosa::ResourceLimit&) {
        threw = true;
        saw_limit = true;
      }
      machine->heap().release(hold);
      if (threw) {
        mosa_test::check(holds(path, "important"),
                         "bug13b: " + pred + " keeps file on heap_limit (leave=" + std::to_string(leave) + "), got " +
                             shown(path));
      }
    }
    mosa_test::check(saw_limit, "bug13b: hit heap_limit in " + pred);
  }
}

// BUG-13B（2）。同一ファイルを遅延読込中の read ストリームがある状態で write を開いても、未読バイトが消えない。
void check_write_open_preserves_open_reader() {
  const auto path = tmp_path("bug13_reader_keep.txt");
  std::string expected;
  expected.reserve(1000);
  for (int i = 0; i < 100; ++i) expected += "0123456789";
  const std::string helpers =
      "read_codes(S, Cs) :- get_code(S, C), ( C =:= -1 -> Cs = [] ; Cs = [C|R], read_codes(S, R) ).\n"
      "read_bytes(S, Bs) :- get_byte(S, B), ( B =:= -1 -> Bs = [] ; Bs = [B|R], read_bytes(S, R) ).\n";
  put_file(path, expected);
  {
    auto machine = mosa::Machine::create();
    mosa_test::check(machine->load_program(helpers).ok, "bug13b: load reader helpers");
    const auto text = machine->query("open('" + path + "', read, _, [alias(r_in)]), "
                                     "open('" + path + "', write, W), write(W, replaced), close(W), "
                                     "get_char(r_in, C0), C0 == '0', read_codes(r_in, Rest), close(r_in), "
                                     "atom_codes(Got, [48|Rest]), Got == '" + expected + "'.");
    mosa_test::check(text.kind == mosa::StopKind::Success && holds(path, "replaced"),
                     "bug13b: text reader keeps unread bytes after write open");
  }
  put_file(path, expected);
  {
    auto machine = mosa::Machine::create();
    mosa_test::check(machine->load_program(helpers).ok, "bug13b: load binary reader helpers");
    const auto bin = machine->query("open('" + path + "', read, _, [type(binary), alias(rb_in)]), open('" + path +
                                    "', write, WB), close(WB), read_bytes(rb_in, Bs), get_byte(rb_in, Eof), "
                                    "close(rb_in), Eof =:= -1, atom_codes(Got, Bs), Got == '" + expected + "'.");
    mosa_test::check(bin.kind == mosa::StopKind::Success,
                     "bug13b: binary reader keeps unread bytes after write open");
  }
}

// BUG-13C。append ストリームで set_stream_position 後に書き込んでも、POSIX O_APPEND と同じく末尾追記となり外部追記を切らない。
void check_append_seek_writes_at_end() {
  const auto path = tmp_path("bug13_append_seek.txt");
  const std::string ext = std::string(67, 'e') + "\n";
  put_file(path, "0123456789\n");
  {
    auto machine = mosa::Machine::create();
    const auto opened = machine->query("open('" + path + "', append, _, [alias(app_s)]), "
                                       "stream_property(app_s, reposition(true)), "
                                       "stream_property(app_s, position(stream_position(11, 2, 1))).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "bug13c: text append reposition property");
    std::ofstream(mosa::path_from_utf8(path), std::ios::binary | std::ios::app) << ext;
    const auto wrote = machine->query("set_stream_position(app_s, stream_position(0, 1, 1)), put_char(app_s, 'X'), "
                                      "write(app_s, 'Y\\n'), close(app_s).");
    mosa_test::check(wrote.kind == mosa::StopKind::Success, "bug13c: text append write after seek");
    mosa_test::check(holds(path, "0123456789\n" + ext + "XY\n"),
                     "bug13c: text append keeps external tail, got " + shown(path));
  }
  put_file(path, "0123456789\n");
  {
    auto machine = mosa::Machine::create();
    const auto opened = machine->query("open('" + path + "', append, _, [type(binary), reposition(true), alias(app_b)]).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "bug13c: binary append open");
    std::ofstream(mosa::path_from_utf8(path), std::ios::binary | std::ios::app) << ext;
    const auto wrote = machine->query("set_stream_position(app_b, stream_position(0, 1, 1)), put_byte(app_b, 90), "
                                      "close(app_b).");
    mosa_test::check(wrote.kind == mosa::StopKind::Success, "bug13c: binary append write after seek");
    mosa_test::check(holds(path, "0123456789\n" + ext + "Z"),
                     "bug13c: binary append keeps external tail, got " + shown(path));
  }
}

// BUG-13B（P1-02）。ファイル名変更・シンボリックリンク付け替え・ハードリンク越しに write で開いても、
// 元の read ストリームが開いた時点の実体と同一なら切り詰め前に未読バイトが保護される。
void check_write_open_tracks_file_identity() {
  const std::string data(30000, 'x');
  const auto orig = tmp_path("bug13_p102_orig.bin");
  const auto renamed = tmp_path("bug13_p102_renamed.bin");
  put_file(orig, data);
  fresh(renamed);
  {
    auto machine = mosa::Machine::create();
    const auto opened = machine->query("open('" + orig + "', read, _, [type(binary), alias(r_ren)]).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "p102: open before rename");
    std::error_code ec;
    std::filesystem::rename(mosa::path_from_utf8(orig), mosa::path_from_utf8(renamed), ec);
    if (!ec) {
      const auto wrote = machine->query("open('" + renamed + "', write, W, [type(binary)]), close(W), "
                                        "get_byte(r_ren, B), B =:= 120, "
                                        "set_stream_position(r_ren, stream_position(29999, 1, 1)), "
                                        "get_byte(r_ren, B2), B2 =:= 120, get_byte(r_ren, Eof), Eof =:= -1, close(r_ren).");
      mosa_test::check(wrote.kind == mosa::StopKind::Success, "p102: renamed reader keeps unread bytes");
    }
  }
  const auto real_path = tmp_path("bug13_p102_real.bin");
  const auto other_path = tmp_path("bug13_p102_other.bin");
  const auto link_path = tmp_path("bug13_p102_link.bin");
  put_file(real_path, data);
  put_file(other_path, "other");
  fresh(link_path);
  std::error_code sym_ec;
  std::filesystem::create_symlink(mosa::path_from_utf8(real_path), mosa::path_from_utf8(link_path), sym_ec);
  if (!sym_ec) {
    auto machine = mosa::Machine::create();
    const auto opened = machine->query("open('" + link_path + "', read, _, [type(binary), alias(r_sym)]).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "p102: open via symlink");
    fresh(link_path);
    std::filesystem::create_symlink(mosa::path_from_utf8(other_path), mosa::path_from_utf8(link_path), sym_ec);
    const auto wrote = machine->query("open('" + real_path + "', write, W, [type(binary)]), close(W), "
                                      "get_byte(r_sym, B), close(r_sym), B =:= 120.");
    mosa_test::check(wrote.kind == mosa::StopKind::Success, "p102: retargeted symlink reader keeps unread bytes");
    fresh(link_path);
  }
  const auto hard_path = tmp_path("bug13_p102_hard.bin");
  put_file(real_path, data);
  fresh(hard_path);
  std::error_code hard_ec;
  std::filesystem::create_hard_link(mosa::path_from_utf8(real_path), mosa::path_from_utf8(hard_path), hard_ec);
  if (!hard_ec) {
    auto machine = mosa::Machine::create();
    const auto run = machine->query("open('" + hard_path + "', read, _, [type(binary), alias(r_hard)]), "
                                    "open('" + real_path + "', write, W, [type(binary)]), close(W), "
                                    "get_byte(r_hard, B), close(r_hard), B =:= 120.");
    mosa_test::check(run.kind == mosa::StopKind::Success, "p102: hard link reader keeps unread bytes");
    fresh(hard_path);
  }
}

// BUG-13B（P2-01）。複数の read ストリームがある状態で write の open が heap_limit で失敗しても、
// 既存 read ストリームの読み取り口が閉じられず、失敗後の外部追記もそのまま読み続けられる。
void check_failed_write_open_keeps_readers() {
  const auto path = tmp_path("bug13_p201_readers.bin");
  const std::string initial(80000, 'a');
  put_file(path, initial);
  auto machine = mosa::Machine::create(16384);
  const auto opened = machine->query("open('" + path + "', read, _, [type(binary), alias(p201_r1)]), "
                                     "open('" + path + "', read, _, [type(binary), alias(p201_r2)]).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "p201: open two readers");
  bool threw = false;
  try {
    (void)machine->query("open('" + path + "', write, W, [type(binary)]), close(W).");
  } catch (const mosa::ResourceLimit&) {
    threw = true;
  }
  mosa_test::check(threw, "p201: write open hits heap_limit");
  mosa_test::check(holds(path, initial), "p201: failed write open keeps original file");
  std::ofstream(mosa::path_from_utf8(path), std::ios::binary | std::ios::app) << 'z';
  const auto after = machine->query("set_stream_position(p201_r1, stream_position(80000, 1, 1)), "
                                    "get_byte(p201_r1, B1), B1 =:= 122, close(p201_r1), "
                                    "set_stream_position(p201_r2, stream_position(80000, 1, 1)), "
                                    "get_byte(p201_r2, B2), B2 =:= 122, close(p201_r2).");
  mosa_test::check(after.kind == mosa::StopKind::Success,
                   "p201: readers keep open source and read external append after failed write open");
}

// BUG-13B（P1-03）。A の先読み中に外部が A を改名し B を A へ差し替えても、同一ハンドルで切り詰めるため
// B の開いている read ストリームの未読データが 0 バイトへ消失しない。
void check_write_open_no_toctou_swap() {
  const auto path_a = tmp_path("bug13_p103_a.bin");
  const auto path_b = tmp_path("bug13_p103_b.bin");
  const auto path_old = tmp_path("bug13_p103_old.bin");
  const std::string big_a(32 * 1024 * 1024, 'A');
  const std::string data_b(30000, 'Z');
  for (int round = 0; round < 3; ++round) {
    put_file(path_a, big_a);
    put_file(path_b, data_b);
    fresh(path_old);
    auto machine = mosa::Machine::create();
    const auto opened = machine->query("open('" + path_a + "', read, _, [type(binary), alias(p103_ra)]), "
                                       "open('" + path_b + "', read, _, [type(binary), alias(p103_rb)]).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "p103: open A and B");
    std::atomic<bool> start{false};
    std::thread swapper([&] {
      while (!start.load(std::memory_order_acquire)) {}
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      std::error_code ec;
      std::filesystem::rename(mosa::path_from_utf8(path_a), mosa::path_from_utf8(path_old), ec);
      if (!ec) std::filesystem::rename(mosa::path_from_utf8(path_b), mosa::path_from_utf8(path_a), ec);
    });
    start.store(true, std::memory_order_release);
    const auto wrote = machine->query("open('" + path_a + "', write, W, [type(binary)]), close(W).");
    swapper.join();
    mosa_test::check(wrote.kind == mosa::StopKind::Success, "p103: write open A succeeds");
    const auto read_b = machine->query("get_byte(p103_rb, B), B =:= 90, close(p103_ra), close(p103_rb).");
    mosa_test::check(read_b.kind == mosa::StopKind::Success,
                     "p103: B reader keeps unread bytes despite concurrent swap (round " + std::to_string(round) + ")");
  }
  fresh(path_a);
  fresh(path_b);
  fresh(path_old);
}

// BUG-13B（P2-02）。テキスト read（BOM 判定で先頭 3 バイト保持）に対し write の open が heap_limit で失敗しても、
// 既存ストリームの bytes に一時先読みメモリ容量（1 MiB 超）が残存しない。
void check_failed_write_open_no_capacity_leak() {
  const auto path = tmp_path("bug13_p202_cap.txt");
  put_file(path, "abc" + std::string(2 * 1024 * 1024, 'x'));
  auto machine = mosa::Machine::create(131072);
  const auto opened = machine->query("open('" + path + "', read, _, [alias(p202_r)]).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "p202: open text reader");
  bool threw = false;
  try {
    (void)machine->query("open('" + path + "', write, W), close(W).");
  } catch (const mosa::ResourceLimit&) {
    threw = true;
  }
  mosa_test::check(threw, "p202: write open hits heap_limit");
  const auto& stream = mosa::engine_impl(*machine).streams.at(3);
  mosa_test::check(stream.bytes == "abc", "p202: bom prefix preserved");
  mosa_test::check(stream.bytes.capacity() <= 4096,
                   "p202: reader buffer capacity must not leak, got " + std::to_string(stream.bytes.capacity()));
  const auto read_next = machine->query("get_char(p202_r, A), get_char(p202_r, B), get_char(p202_r, C), "
                                        "get_char(p202_r, D), [A,B,C,D] == [a,b,c,x], close(p202_r).");
  mosa_test::check(read_next.kind == mosa::StopKind::Success, "p202: reader continues normally after failed open");
  fresh(path);
}

// BUG-13B（P1-03 決定的検査）。WriteTargetHandle で A を開いた直後に A を改名し B を A へ差し替えても、
// truncate_to_zero() は開いたハンドル（元 A）だけを切り詰め、差し替えた B を傷つけない。
void check_handle_truncates_same_entity() {
  const auto path_a = tmp_path("bug13_p103_det_a.bin");
  const auto path_b = tmp_path("bug13_p103_det_b.bin");
  const auto path_old = tmp_path("bug13_p103_det_old.bin");
  put_file(path_a, std::string(4096, 'A'));
  put_file(path_b, std::string(4096, 'Z'));
  fresh(path_old);
  auto read_b = mosa::ReadFileHandle::open(mosa::path_from_utf8(path_b));
  auto opened = mosa::WriteTargetHandle::open(mosa::path_from_utf8(path_a));
  mosa_test::check(read_b.status == mosa::OpenReadStatus::Ok && opened.status == mosa::OpenWriteStatus::Ok &&
                       opened.handle.has_value(),
                   "p103 det: open handles");
  std::error_code ec;
  std::filesystem::rename(mosa::path_from_utf8(path_a), mosa::path_from_utf8(path_old), ec);
  if (!ec) std::filesystem::rename(mosa::path_from_utf8(path_b), mosa::path_from_utf8(path_a), ec);
  if (!ec && opened.handle) {
    mosa_test::check(opened.handle->truncate_to_zero(), "p103 det: truncate original handle");
    opened.handle->close();
    mosa_test::check(holds(path_old, ""), "p103 det: original A is truncated to 0 bytes");
    mosa_test::check(holds(path_a, std::string(4096, 'Z')), "p103 det: swapped B stays intact");
    char byte = 0;
    const auto read = read_b.handle->read_at(0, std::span<char>{&byte, 1});
    mosa_test::check(read.status == mosa::ReadStatus::Ok && read.bytes == 1 && byte == 'Z',
                     "p103 det: B handle still reads Z");
  }
  fresh(path_a);
  fresh(path_b);
  fresh(path_old);
}

int main() {
  check_nul_path();
  check_external_append();
  check_review_repro();
  check_halt_code_and_modes();
  check_ends_without_halt();
  check_heap_limit_stop();
  check_directive_and_main();
  check_repl_halt();
  check_reposition();
  check_japanese_path();
  check_nested_halt();
  check_embedded_halt();
  check_embedded_leaves_others();
  check_only_unsaved_streams();
  check_save_beats_older_edits();
  check_flushed_stream_rewrites_whole();
  check_reader_close_keeps_edits();
  check_save_writes_only_the_rest();
  check_halt_settles_same_file();
  check_multi_append_no_trunc();
  check_failed_write_open_keeps_file();
  check_write_open_preserves_open_reader();
  check_append_seek_writes_at_end();
  check_write_open_tracks_file_identity();
  check_failed_write_open_keeps_readers();
  check_write_open_no_toctou_swap();
  check_failed_write_open_no_capacity_leak();
  check_handle_truncates_same_entity();
  return mosa_test::failures();
}
