// 流れの読みのバイト予算（Claude のレビューの M1、L2、L3、L10）。予算は開いた時点の写しではなく
// 読むたびに全体から数え、止まった塊は抜けず、終わりを見た後で足された分も peek の後なら読める。
// stream_test.cpp が 800 行に近づいたので分けた。
#include "harness.hpp"
#include "machine/internal.hpp"
#include "mosa/machine.hpp"
#include "mosa/writer.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <streambuf>
#include <string>
#include <string_view>

namespace {

std::string binding_named(mosa::Machine& machine, const mosa::Stop& stop, std::string_view name) {
  for (const mosa::Binding& binding : stop.bindings) {
    if (binding.name != name) continue;
    return mosa::write_term(machine.heap(), machine.operators(), machine.heap().deref(binding.variable),
                            mosa::WriteOptions{}, {});
  }
  return {};
}

std::string prolog_atom(std::string_view text) {
  std::string out = "'";
  for (char unit : text) {
    if (unit == '\'') out += "''";
    else out.push_back(unit);
  }
  out.push_back('\'');
  return out;
}

// string() は Windows で \ を含む。引用原子の \a はエスケープなので、UTF-8 の / にする。
std::string path_atom(const std::filesystem::path& path) {
  const std::u8string text = path.generic_u8string();
  std::string bytes;
  bytes.reserve(text.size());
  for (char8_t unit : text) bytes.push_back(static_cast<char>(unit));
  return prolog_atom(bytes);
}

void write_bytes(const std::filesystem::path& path, std::string_view bytes) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << bytes;
}

void check_flow_budget(const std::filesystem::path& path, const std::filesystem::path& eof_path) {
  std::string data;
  for (int index = 0; index < 512 * 1024; ++index) data.push_back(static_cast<char>('a' + index % 4));
  write_bytes(path, data);
  const std::string atom = path_atom(path);
  auto machine = mosa::Machine::create(16384);
  mosa_test::check(
      machine->load_program("seq(S, I) :- get_byte(S, B), (B == -1 -> true ; B =:= 97 + I mod 4, I1 is I + 1, "
                            "seq(S, I1)).\n")
          .ok,
      "flow budget helper loads");
  bool limited = false;
  try {
    (void)machine->query("open(" + atom + ", read, S, [type(binary)]), seq(S, 0).");
  } catch (const mosa::ResourceLimit&) {
    limited = true;
  }
  mosa_test::check(limited, "flow read stops at the byte budget");
  auto pos = machine->query("stream_property('$stream'(3), position(stream_position(C, _, _))).");
  mosa_test::check(pos.kind == mosa::StopKind::Success, "flow position after the stop");
  const std::string at = binding_named(*machine, pos, "C");
  bool limited_again = false;
  try {
    auto again = machine->query("seq('$stream'(3), " + at + ").");
    mosa_test::check(again.kind != mosa::StopKind::Failure, "flow bytes continue without a gap");
  } catch (const mosa::ResourceLimit&) {
    limited_again = true;
  }
  mosa_test::check(limited_again, "flow read stops again at the budget, keeping the chunk");

  write_bytes(eof_path, "ab");
  const std::string eof_atom = path_atom(eof_path);
  auto eof_machine = mosa::Machine::create();
  auto peeked = eof_machine->query("open(" + eof_atom + ", read, S, [type(binary)]), get_byte(S, 97), "
                                   "get_byte(S, 98), peek_byte(S, E).");
  mosa_test::check(peeked.kind == mosa::StopKind::Success, "eof peek");
  mosa_test::check(binding_named(*eof_machine, peeked, "E") == "-1", "eof peek sees the end");
  {
    std::ofstream out(eof_path, std::ios::binary | std::ios::app);
    out << "c";
  }
  auto appended = eof_machine->query("get_byte('$stream'(3), C).");
  mosa_test::check(appended.kind == mosa::StopKind::Success, "read after eof peek");
  mosa_test::check(binding_named(*eof_machine, appended, "C") == "99", "bytes appended after eof are read");
}

// 予算は流れごとでなく全体で数える。空のうちに 2 本開いても、片方が予算まで読めば
// もう片方は最初から止まる（前は開いた時点の写しで、合わせて予算の 2 倍まで保持できた）。
void check_two_streams_share(const std::filesystem::path& path) {
  write_bytes(path, std::string(512 * 1024, 'a'));
  const std::string atom = path_atom(path);
  auto machine = mosa::Machine::create(16384);
  mosa_test::check(
      machine->load_program("drain(S) :- get_byte(S, B), (B == -1 -> true ; drain(S)).\n").ok, "drain loads");
  auto opened = machine->query("open(" + atom + ", read, A, [type(binary)]), open(" + atom + ", read, B, [type(binary)]).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "two streams open");
  bool first_limited = false;
  try {
    (void)machine->query("drain('$stream'(3)).");
  } catch (const mosa::ResourceLimit&) {
    first_limited = true;
  }
  mosa_test::check(first_limited, "first stream stops at the budget");
  bool second_limited = false;
  try {
    (void)machine->query("get_byte('$stream'(4), _).");
  } catch (const mosa::ResourceLimit&) {
    second_limited = true;
  }
  mosa_test::check(second_limited, "second stream shares the same budget");
}

// レビュー 2026-11-20 の H-23。ファイルの流れへの最初の read は、最初の項の終止符を含む塊までしか読まない。前は足した
// 分の最後の 2 字だけで終止符を探したので、塊の切れ目がたまたま終止符の後ろに来るかファイルが終わるまで足し続け、
// 予算の小さい Machine では最初の項 a も読めずに止まった。
void check_first_read_stays_small(const std::filesystem::path& path) {
  std::string data = "a.\n";
  while (data.size() < 1024 * 1024) data += "b(xxxxxxxxxxxxxxxxxxxx).\n";
  write_bytes(path, data);
  auto machine = mosa::Machine::create(16384);
  bool limited = false;
  std::string term;
  try {
    const auto stop = machine->query("open(" + path_atom(path) + ", read, S), read(S, T).");
    if (stop.kind == mosa::StopKind::Success) term = binding_named(*machine, stop, "T");
  } catch (const mosa::ResourceLimit&) {
    limited = true;
  }
  mosa_test::check(!limited && term == "a", "h23: the first read stays within the first chunk, got " + term);
}

// 守り。塊ごとに読み直しても、塊の切れ目にまたがる項は 1 つに読む。切れ目は読みの塊の大きさ（64 KiB から、持って
// いる分に合わせて倍）に合わせ、浮動小数点数、終止符らしい並びを含む引用と注釈、切れ目の直後の空白で決まる終止符、
// UTF-8 の字の途中を置く。
class ChunkText {
 public:
  // end の手前まで空白で埋める。埋め草を節にすると読んだ項のリストが大きくなり、CI の MOSA_GC_STRESS=1 では
  // GC のたびにそれをなめて遅すぎた。塊の切れ目にまたがる項は add で置く。
  void fill_to(std::size_t end) {
    while (data_.size() < end) data_ += data_.size() % 80 == 79 ? '\n' : ' ';
  }
  void add(std::string_view text, int terms) {
    data_ += text;
    count_ += terms;
  }
  [[nodiscard]] const std::string& data() const { return data_; }
  [[nodiscard]] int count() const { return count_; }

 private:
  std::string data_;
  int count_ = 0;
};

void check_reads_across_chunks(const std::filesystem::path& path) {
  ChunkText text;
  text.add("a.\n", 1);
  text.fill_to(65536 - 4);
  text.add("c(1.5).\n", 1);
  text.fill_to(131072 - 7);
  text.add("q('ab. cd').\n", 1);
  text.fill_to(262144 - 6);
  text.add("/* x. y */ g.\n", 1);
  text.fill_to(524288 - 2);
  text.add("e.\n", 1);
  text.fill_to(1048576 - 4);
  text.add("j('日本').\n", 1);
  text.add("z.", 1);
  write_bytes(path, text.data());
  auto machine = mosa::Machine::create();
  // library(lists) を読まずに済むよう、照合の補助もここで定義する。
  const auto loaded = machine->load_program(
      "all(S, L) :- read(S, T), (T == end_of_file -> L = [] ; L = [T|R], all(S, R)).\n"
      "in(X, [Y|T]) :- (X == Y -> true ; in(X, T)).\n"
      "final([X], X) :- !.\nfinal([_|T], X) :- final(T, X).\n");
  mosa_test::check(loaded.ok, "h23: reader helpers load");
  const auto stop = machine->query("open(" + path_atom(path) + ", read, S), all(S, L), close(S), length(L, N), "
                                   "in(c(1.5), L), in(q('ab. cd'), L), in(g, L), in(e, L), in(j('日本'), L), "
                                   "final(L, z).");
  mosa_test::check(stop.kind == mosa::StopKind::Success, "h23: terms across chunk edges read whole");
  if (stop.kind == mosa::StopKind::Success) {
    mosa_test::check(binding_named(*machine, stop, "N") == std::to_string(text.count()), "h23: every term read once");
  }
}

// テキスト読みの BOM 判定は先頭 3 バイトだけを読み 64 KiB チャンクを先読みしないこと、および Write + bom(true) の
// 予算不足で既存ファイルを切り詰めずに止まることを確認する。
void check_text_open_bom_budget(const std::filesystem::path& plain_path, const std::filesystem::path& bom_path,
                                const std::filesystem::path& fill_path, const std::filesystem::path& keep_path) {
  write_bytes(plain_path, std::string(256 * 1024, 'a'));
  write_bytes(bom_path, std::string{"\xEF\xBB\xBF"} + "z" + std::string(256 * 1024, 'b'));
  write_bytes(fill_path, std::string(120000, 'x'));
  write_bytes(keep_path, "keep");
  auto machine = mosa::Machine::create(16384);
  const auto opened = machine->query("open(" + path_atom(plain_path) + ", read, A), open(" + path_atom(bom_path) +
                                     ", read, B), open(" + path_atom(plain_path) +
                                     ", read, C), stream_property(A, bom(false)), stream_property(B, bom(true)), "
                                     "stream_property(C, bom(false)), get_char(A, a), get_char(B, z), "
                                     "close(A), close(B), close(C).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "three large text opens stay within budget");
  // 未フラッシュ write ストリームへ 2 の冪刻み（65536..1）で tab し、正規に予算残 < 3 B を作った状態で
  // Write + bom(true) を開き、既存ファイルが切り詰められないことを確認する。
  const auto opened_fill = machine->query("open(" + path_atom(fill_path) + ", write, _, [alias(bom_fill)]).");
  mosa_test::check(opened_fill.kind == mosa::StopKind::Success, "fill stream opens");
  for (int step = 65536; step >= 1; step /= 2) {
    try {
      const auto wrote = machine->query("tab(bom_fill, " + std::to_string(step) + ").");
      mosa_test::check(wrote.kind == mosa::StopKind::Success, "fill step succeeds");
    } catch (const mosa::ResourceLimit&) {
    }
  }
  bool blocked = false;
  try {
    (void)machine->query("open(" + path_atom(keep_path) + ", write, W, [bom(true)]).");
  } catch (const mosa::ResourceLimit&) {
    blocked = true;
  }
  mosa_test::check(blocked, "write bom(true) stops when byte budget < 3");
  std::ifstream check_in(keep_path, std::ios::binary);
  const std::string intact{std::istreambuf_iterator<char>{check_in}, std::istreambuf_iterator<char>{}};
  mosa_test::check(intact == "keep", "write bom(true) budget failure does not truncate existing file");
}

// 標準出力の破棄用バッファ。無限出力テストでホスト RAM を消費しない。
class NullBuf final : public std::streambuf {
 protected:
  int_type overflow(int_type ch) override { return ch == traits_type::eof() ? traits_type::not_eof(ch) : ch; }
  std::streamsize xsputn(const char*, std::streamsize count) override { return count; }
};

std::string slurp_file(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

bool hits_limit(mosa::Machine& machine, std::string_view goal) {
  try {
    (void)machine.query(goal);
  } catch (const mosa::ResourceLimit&) {
    return true;
  }
  return false;
}

void check_output_stream_budget(const std::filesystem::path& out_path, const std::filesystem::path& bin_path) {
  const std::string helpers =
      "rep(0, _, _) :- !.\n"
      "rep(N, S, A) :- write(S, A), M is N - 1, rep(M, S, A).\n"
      "rep_b(0, _) :- !.\n"
      "rep_b(N, S) :- put_byte(S, 65), M is N - 1, rep_b(M, S).\n"
      "rep_open(0, _, _) :- !.\n"
      "rep_open(N, A, Acc) :- open_string(A, S), M is N - 1, rep_open(M, A, [S|Acc]).\n";
  const std::string chunk_1k(1024, 'a');
  const std::string chunk_32k(32768, 'k');
  auto machine = mosa::Machine::create(16384);
  mosa_test::check(machine->load_program(helpers).ok, "out budget helpers load");
  mosa_test::check(hits_limit(*machine, "with_output_to(atom(_), tab(524288))."), "with_output_to tab hits budget");
  mosa_test::check(hits_limit(*machine, "with_output_to(atom(_), (current_output(S), rep(512, S, '" + chunk_1k + "')))."),
                   "with_output_to write loop hits budget");
  const auto restored = machine->query(
      "current_output(S), stream_property(S, alias(user_output)), findall(X, stream_property(X, mode(_)), L), length(L, 3).");
  mosa_test::check(restored.kind == mosa::StopKind::Success, "output restored and 3 streams open after limit");
  mosa_test::check(hits_limit(*machine, "open(" + path_atom(out_path) + ", write, W), rep(512, W, '" + chunk_1k + "')."),
                   "unflushed write loop hits budget");
  mosa_test::check(hits_limit(*machine, "open(" + path_atom(out_path) + ", write, W), tab(W, 524288)."),
                   "unflushed write tab hits budget");
  mosa_test::check(
      hits_limit(*machine, "open(" + path_atom(bin_path) + ", write, B, [type(binary)]), rep_b(262144, B)."),
      "unflushed binary put_byte loop hits budget");
  mosa_test::check(hits_limit(*machine, "rep_open(16, '" + chunk_32k + "', [])."),
                   "open_string repeated allocation hits budget");
}

void check_one_reclaim_mode(const std::filesystem::path& target, const std::filesystem::path& in_path,
                            std::string_view label, std::string_view mode_opts, std::string_view initial,
                            bool binary) {
  if (initial.empty()) {
    std::error_code ec;
    std::filesystem::remove(target, ec);
  } else {
    write_bytes(target, initial);
  }
  std::string expected{initial};
  auto machine = mosa::Machine::create(16384);
  if (binary) {
    mosa_test::check(machine->load_program("pb(0, _) :- !.\npb(N, B) :- put_byte(rec_w, B), M is N - 1, pb(M, B).\n").ok,
                     std::string{label} + ": load pb");
  }
  const auto opened = machine->query("open(" + path_atom(target) + ", " + std::string{mode_opts} + ").");
  mosa_test::check(opened.kind == mosa::StopKind::Success, std::string{label} + ": open");
  for (int round = 0; round < 5; ++round) {
    const char ch = static_cast<char>('a' + round);
    const std::string block(40960, ch);
    const std::string goal = binary ? "pb(40960, " + std::to_string(97 + round) + "), flush_output(rec_w)."
                                    : "write(rec_w, '" + block + "'), flush_output(rec_w).";
    mosa_test::check(machine->query(goal).kind == mosa::StopKind::Success, std::string{label} + ": flush round");
    expected += block;
  }
  bool read_ok = false;
  try {
    read_ok =
        machine->query("open(" + path_atom(in_path) + ", read, R), read(R, X), close(R), X == ok_token.").kind ==
        mosa::StopKind::Success;
  } catch (const mosa::ResourceLimit&) {
    read_ok = false;
  }
  mosa_test::check(read_ok, std::string{label} + ": read unrelated file succeeds");
  if (!binary) {
    const std::string expect_pos = std::to_string(expected.size());
    const std::string expect_line = initial.find('\n') == std::string_view::npos ? "1" : "2";
    const std::string expect_col = std::to_string(40960 * 5 + 1);
    const auto pos = machine->query("stream_property(rec_w, position(stream_position(" + expect_pos + ", " +
                                    expect_line + ", " + expect_col + "))).");
    mosa_test::check(pos.kind == mosa::StopKind::Success, std::string{label} + ": cumulative text position");
  }
  const std::string tail = "END";
  const auto closed = machine->query(
      binary ? "put_byte(rec_w, 69), put_byte(rec_w, 78), put_byte(rec_w, 68), close(rec_w)."
             : "write(rec_w, '" + tail + "'), close(rec_w).");
  mosa_test::check(closed.kind == mosa::StopKind::Success, std::string{label} + ": close");
  expected += tail;
  mosa_test::check(slurp_file(target) == expected, std::string{label} + ": exact file contents preserved");
}

void check_flushed_stream_reclaim(const std::filesystem::path& write_path, const std::filesystem::path& append_path,
                                  const std::filesystem::path& append_init_path, const std::filesystem::path& bin_path,
                                  const std::filesystem::path& in_path) {
  write_bytes(in_path, "ok_token.\n");
  check_one_reclaim_mode(write_path, in_path, "reclaim write", "write, _, [alias(rec_w)]", "", false);
  check_one_reclaim_mode(append_path, in_path, "reclaim append empty", "append, _, [alias(rec_w)]", "", false);
  check_one_reclaim_mode(append_init_path, in_path, "reclaim append head", "append, _, [alias(rec_w)]", "HEAD\n", false);
  check_one_reclaim_mode(bin_path, in_path, "reclaim binary", "write, _, [type(binary), alias(rec_w)]", "", true);
}

void check_tab_big_standard() {
  NullBuf sink;
  std::streambuf* saved = std::cout.rdbuf(&sink);
  bool limited = false;
  auto machine = mosa::Machine::create(16384);
  const auto started = std::chrono::steady_clock::now();
  try {
    (void)machine->query("tab(user_output, 1 << 100).");
  } catch (const mosa::ResourceLimit&) {
    limited = true;
  }
  const std::chrono::duration<double> took = std::chrono::steady_clock::now() - started;
  std::cout.rdbuf(saved);
  mosa_test::check(limited, "tab(user_output, 1 << 100) stops at heap limit");
  mosa_test::check(took.count() < 1.0, "tab(user_output, 1 << 100) stops within 1 s");
}

// High 1: 回収済み write（通常 / BOM 付き）に対する set_stream_position の読戻しと、予算超過時の ResourceLimit・不正位置 domain_error。
void check_reclaim_reposition_readback(const std::filesystem::path& target, const std::filesystem::path& bom_target,
                                       const std::filesystem::path& peer_path, const std::filesystem::path& oom_target) {
  std::error_code ec;
  std::filesystem::remove(target, ec);
  std::filesystem::remove(bom_target, ec);
  std::filesystem::remove(peer_path, ec);
  std::filesystem::remove(oom_target, ec);
  {
    auto machine = mosa::Machine::create(16384);  // 128 KiB
    const std::string block(40960, 'a');
    const auto prep = machine->query("open(" + path_atom(target) + ", write, _, [alias(rp_w), reposition(true)]), "
                                     "write(rp_w, '" + block + "'), flush_output(rp_w), "
                                     "open(" + path_atom(peer_path) + ", write, P), tab(P, 100000), close(P).");
    mosa_test::check(prep.kind == mosa::StopKind::Success, "h1: reclaim triggered for text write");
    mosa_test::check(mosa::engine_impl(*machine).streams.at(3).disk_base == 40960, "h1: disk_base advanced to 40960");
    const auto moved = machine->query("set_stream_position(rp_w, stream_position(0, 1, 1)), write(rp_w, 'Z'), close(rp_w).");
    mosa_test::check(moved.kind == mosa::StopKind::Success, "h1: reposition readback succeeds");
    std::string expect = block;
    expect[0] = 'Z';
    mosa_test::check(slurp_file(target) == expect, "h1: overwrite after readback preserves full file");
  }
  {
    auto machine = mosa::Machine::create(16384);
    const std::string block(40960, 'b');
    const auto prep = machine->query("open(" + path_atom(bom_target) +
                                     ", write, _, [alias(rp_b), reposition(true), bom(true)]), "
                                     "write(rp_b, '" + block + "'), flush_output(rp_b), "
                                     "open(" + path_atom(peer_path) + ", write, P), tab(P, 100000), close(P).");
    mosa_test::check(prep.kind == mosa::StopKind::Success, "h1 bom: reclaim triggered");
    mosa_test::check(mosa::engine_impl(*machine).streams.at(3).disk_base == 40963, "h1 bom: disk_base includes BOM");
    const auto moved = machine->query("set_stream_position(rp_b, stream_position(0, 1, 1)), write(rp_b, 'Q'), close(rp_b).");
    mosa_test::check(moved.kind == mosa::StopKind::Success, "h1 bom: reposition readback succeeds");
    std::string expect = std::string{"\xEF\xBB\xBF"} + block;
    expect[3] = 'Q';
    mosa_test::check(slurp_file(bom_target) == expect, "h1 bom: BOM kept after readback and overwrite");
  }
  {
    auto machine = mosa::Machine::create(16384);  // 128 KiB
    const auto prep = machine->query("open(" + path_atom(oom_target) + ", write, _, [alias(rp_o), reposition(true)]), "
                                     "tab(rp_o, 100000), flush_output(rp_o), tab(rp_o, 60000).");
    mosa_test::check(prep.kind == mosa::StopKind::Success, "h1 oom: prepare 100KB flushed + 60KB tail");
    mosa_test::check(mosa::engine_impl(*machine).streams.at(3).disk_base > 0, "h1 oom: prefix reclaimed");
    mosa_test::check(hits_limit(*machine, "set_stream_position(rp_o, stream_position(0, 1, 1))."),
                     "h1 oom: readback past budget throws ResourceLimit");
    const auto bad = machine->query(
        "catch(set_stream_position(rp_o, stream_position(0, 1, 2)), error(E, _), true), "
        "E == domain_error(stream_position, stream_position(0, 1, 2)).");
    mosa_test::check(bad.kind == mosa::StopKind::Success, "h1 oom: invalid triple still raises domain_error");
    mosa_test::check(machine->query("close(rp_o).").kind == mosa::StopKind::Success, "h1 oom: close succeeds");
  }
}

// High 2（ケース 1 & 2）: 回収済み W1 がある同一ファイルを W2 が open(write) で切り詰めるとき、
// 予算内なら W1 の回収済み先頭を復元して位置・全量を保ち、予算超過なら ResourceLimit で元ファイルを保護する。
void check_reclaim_peer_truncate(const std::filesystem::path& fit_path, const std::filesystem::path& oom_path,
                                 const std::filesystem::path& peer_path) {
  std::error_code ec;
  std::filesystem::remove(fit_path, ec);
  std::filesystem::remove(oom_path, ec);
  std::filesystem::remove(peer_path, ec);
  {
    auto machine = mosa::Machine::create(16384);
    const std::string block(40960, 'a');
    const auto prep = machine->query("open(" + path_atom(fit_path) + ", write, _, [alias(p_w1)]), "
                                     "write(p_w1, '" + block + "'), flush_output(p_w1), "
                                     "open(" + path_atom(peer_path) + ", write, P), tab(P, 100000), close(P).");
    mosa_test::check(prep.kind == mosa::StopKind::Success && mosa::engine_impl(*machine).streams.at(3).disk_base == 40960,
                     "h2 open fit: W1 reclaimed");
    const auto run = machine->query("open(" + path_atom(fit_path) + ", write, W2), write(W2, x), close(W2), "
                                    "stream_property(p_w1, position(stream_position(40960, 1, 40961))), "
                                    "write(p_w1, e), close(p_w1).");
    mosa_test::check(run.kind == mosa::StopKind::Success, "h2 open fit: truncate restores W1 and preserves position");
    mosa_test::check(slurp_file(fit_path) == block + "e", "h2 open fit: full prefix + tail kept");
  }
  {
    auto machine = mosa::Machine::create(16384);
    const auto prep = machine->query("open(" + path_atom(oom_path) + ", write, _, [alias(p_o1)]), "
                                     "tab(p_o1, 100000), flush_output(p_o1), tab(p_o1, 60000).");
    mosa_test::check(prep.kind == mosa::StopKind::Success && mosa::engine_impl(*machine).streams.at(3).disk_base > 0,
                     "h2 open oom: W1 reclaimed");
    mosa_test::check(hits_limit(*machine, "open(" + path_atom(oom_path) + ", write, W2), write(W2, x), close(W2)."),
                     "h2 open oom: open(write) throws ResourceLimit instead of losing prefix");
    mosa_test::check(slurp_file(oom_path).size() == 100000, "h2 open oom: file not truncated on limit");
    mosa_test::check(machine->query("close(p_o1).").kind == mosa::StopKind::Success, "h2 open oom: W1 closes cleanly");
    mosa_test::check(slurp_file(oom_path) == std::string(160000, ' '), "h2 open oom: full 160KB preserved");
  }
}

// High 2（ケース 3 & 4）: 既に開いている W2 の save_output / settle_same_file でも W1 の回収済み先頭を保護する。
void check_reclaim_peer_save(const std::filesystem::path& fit_path, const std::filesystem::path& oom_path,
                             const std::filesystem::path& peer_path) {
  std::error_code ec;
  std::filesystem::remove(fit_path, ec);
  std::filesystem::remove(oom_path, ec);
  std::filesystem::remove(peer_path, ec);
  {
    auto machine = mosa::Machine::create(16384);
    const std::string block(40960, 'c');
    const auto prep = machine->query("open(" + path_atom(fit_path) + ", write, _, [alias(s_w1)]), "
                                     "open(" + path_atom(fit_path) + ", write, _, [alias(s_w2)]), "
                                     "write(s_w1, '" + block + "'), flush_output(s_w1), "
                                     "open(" + path_atom(peer_path) + ", write, P), tab(P, 100000), close(P).");
    mosa_test::check(prep.kind == mosa::StopKind::Success && mosa::engine_impl(*machine).streams.at(3).disk_base == 40960,
                     "h2 save fit: W1 reclaimed");
    const auto run = machine->query("write(s_w2, 'BBBB'), close(s_w2), write(s_w1, e), close(s_w1).");
    mosa_test::check(run.kind == mosa::StopKind::Success, "h2 save fit: W2 save restores W1");
    mosa_test::check(slurp_file(fit_path) == block + "e", "h2 save fit: full prefix + tail kept");
  }
  {
    auto machine = mosa::Machine::create(16384);
    const auto prep = machine->query("open(" + path_atom(oom_path) + ", write, _, [alias(s_o1)]), "
                                     "open(" + path_atom(oom_path) + ", write, _, [alias(s_o2)]), "
                                     "tab(s_o1, 100000), flush_output(s_o1), tab(s_o1, 60000).");
    mosa_test::check(prep.kind == mosa::StopKind::Success && mosa::engine_impl(*machine).streams.at(3).disk_base > 0,
                     "h2 save oom: W1 reclaimed");
    mosa_test::check(hits_limit(*machine, "write(s_o2, 'BBBB'), close(s_o2)."),
                     "h2 save oom: W2 save throws ResourceLimit");
    mosa_test::check(slurp_file(oom_path).size() == 100000, "h2 save oom: file not overwritten by W2");
    mosa_test::check(machine->query("close(s_o1).").kind == mosa::StopKind::Success, "h2 save oom: W1 closes cleanly");
    mosa_test::check(slurp_file(oom_path) == std::string(160000, ' '), "h2 save oom: full 160KB preserved");
  }
}

// Medium 1: disk_base > 0 の状態で外部切詰（Write）または外部削除（Append）が起きたら、
// NUL ホールや先頭欠落ファイルを作らず system_error で失敗する。
void check_reclaim_external_truncate_and_unlink(const std::filesystem::path& write_path,
                                                const std::filesystem::path& append_path) {
  std::error_code ec;
  std::filesystem::remove(write_path, ec);
  std::filesystem::remove(append_path, ec);
  {
    auto machine = mosa::Machine::create(16384);
    const auto prep = machine->query("open(" + path_atom(write_path) + ", write, _, [alias(ex_w)]), "
                                     "tab(ex_w, 100000), flush_output(ex_w), tab(ex_w, 60000).");
    mosa_test::check(prep.kind == mosa::StopKind::Success && mosa::engine_impl(*machine).streams.at(3).disk_base > 0,
                     "m1 write: prefix reclaimed");
    write_bytes(write_path, "0123456789");
    const auto failed = machine->query("catch(flush_output(ex_w), error(E, _), true), E == system_error.");
    mosa_test::check(failed.kind == mosa::StopKind::Success, "m1 write: external truncate raises system_error");
    mosa_test::check(slurp_file(write_path) == "0123456789", "m1 write: no NUL hole written");
    mosa_test::check(machine->query("close(ex_w, [force(true)]).").kind == mosa::StopKind::Success,
                     "m1 write: force close");
  }
  {
    auto machine = mosa::Machine::create(16384);
    const auto prep = machine->query("open(" + path_atom(append_path) + ", append, _, [alias(ex_a)]), "
                                     "tab(ex_a, 100000), flush_output(ex_a), tab(ex_a, 60000).");
    mosa_test::check(prep.kind == mosa::StopKind::Success && mosa::engine_impl(*machine).streams.at(3).disk_base > 0,
                     "m1 append: prefix reclaimed");
    std::filesystem::remove(append_path, ec);
    const auto failed = machine->query("catch(flush_output(ex_a), error(E, _), true), E == system_error.");
    mosa_test::check(failed.kind == mosa::StopKind::Success, "m1 append: external unlink raises system_error");
    mosa_test::check(!std::filesystem::exists(append_path, ec), "m1 append: partial file is not recreated");
    mosa_test::check(machine->query("close(ex_a, [force(true)]).").kind == mosa::StopKind::Success,
                     "m1 append: force close");
  }
}

// Medium 2: 予算残 < 3 B かつ別ファイルにフラッシュ済みストリームがある状態で開けないパス（ディレクトリ）へ
// open(Dir, write, _, [bom(true)]) を呼んでも、ResourceLimit や回収副作用を起こさず permission_error を返す。
void check_bom_open_error_order(const std::filesystem::path& flushed_path, const std::filesystem::path& fill_path,
                                const std::filesystem::path& dir_path) {
  std::error_code ec;
  std::filesystem::remove(flushed_path, ec);
  std::filesystem::remove(fill_path, ec);
  std::filesystem::create_directories(dir_path, ec);
  auto machine = mosa::Machine::create(16384);
  const auto setup = machine->query("open(" + path_atom(flushed_path) + ", write, _, [alias(bm_ok)]), "
                                    "write(bm_ok, 'f'), flush_output(bm_ok), "
                                    "open(" + path_atom(fill_path) + ", write, _, [alias(bm_fill)]).");
  mosa_test::check(setup.kind == mosa::StopKind::Success, "m2: setup streams");
  // bm_fill のバイト数だけで予算残を < 3 B に詰める（未保存のまま置くので close 時に全量書き出せる）。
  auto& impl = mosa::engine_impl(*machine);
  auto& bm_ok = impl.streams.at(3);
  const std::size_t total = mosa::heap_byte_budget(impl.heap.limit());
  const std::size_t target_fill = total > 3 ? total - 3 : 0;  // bm_ok の 1 B + 残り 2 B
  impl.streams.at(4).bytes.assign(target_fill, ' ');
  impl.streams.at(4).cursor = target_fill;
  impl.streams.at(4).char_no = target_fill;
  impl.streams.at(4).line_pos = target_fill + 1;
  impl.streams.at(4).unsaved = true;
  mosa_test::check(bm_ok.disk_base == 0 && bm_ok.on_disk == 1, "m2: bm_ok starts flushed and unreclaimed");
  mosa_test::check(mosa::stream_byte_budget(impl) < 3, "m2: remaining budget < 3 B");
  const auto opened = machine->query("catch(open(" + path_atom(dir_path) +
                                     ", write, _, [bom(true)]), error(E, _), true), "
                                     "nonvar(E), E = permission_error(open, source_sink, _).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "m2: unopenable bom(true) raises permission_error");
  mosa_test::check(bm_ok.disk_base == 0 && bm_ok.on_disk == 1,
                   "m2: failed bom(true) open does not trigger reclaim side effect");
  mosa_test::check(machine->query("close(bm_fill), close(bm_ok).").kind == mosa::StopKind::Success, "m2: cleanup");
}

// Medium 3: Append の位置移動後および Write の先頭上書き時に ResourceLimit が起きても、
// position・bytes・unsaved を部分的に汚さない。
void check_output_limit_atomic_state(const std::filesystem::path& append_path, const std::filesystem::path& write_path) {
  std::error_code ec;
  std::filesystem::remove(append_path, ec);
  std::filesystem::remove(write_path, ec);
  {
    auto machine = mosa::Machine::create(16384);
    const auto prep = machine->query("open(" + path_atom(append_path) + ", append, _, [alias(at_a)]), "
                                     "write(at_a, 'abcdef'), flush_output(at_a), "
                                     "set_stream_position(at_a, stream_position(0, 1, 1)).");
    mosa_test::check(prep.kind == mosa::StopKind::Success, "m3a: prepare append at 0");
    mosa_test::check(hits_limit(*machine, "tab(at_a, 200000)."), "m3a: tab hits limit");
    const auto& st = mosa::engine_impl(*machine).streams.at(3);
    mosa_test::check(st.cursor == 0 && st.char_no == 0 && st.line == 1 && st.line_pos == 1 && !st.unsaved,
                     "m3a: append position and unsaved stay clean after limit");
  }
  {
    auto machine = mosa::Machine::create(16384);
    const auto prep = machine->query("open(" + path_atom(write_path) + ", write, _, [alias(at_w)]), "
                                     "write(at_w, 'abcdef'), flush_output(at_w), "
                                     "set_stream_position(at_w, stream_position(0, 1, 1)).");
    mosa_test::check(prep.kind == mosa::StopKind::Success, "m3b: prepare write at 0");
    mosa_test::check(hits_limit(*machine, "tab(at_w, 200000)."), "m3b: tab hits limit");
    const auto& st1 = mosa::engine_impl(*machine).streams.at(3);
    mosa_test::check(st1.bytes == "abcdef" && st1.cursor == 0 && !st1.unsaved,
                     "m3b: write tab leaves bytes, cursor, and unsaved intact");
    const std::string big_atom(140000, 'Z');
    mosa_test::check(hits_limit(*machine, "write(at_w, '" + big_atom + "')."), "m3b: write big atom hits limit");
    const auto& st2 = mosa::engine_impl(*machine).streams.at(3);
    mosa_test::check(st2.bytes == "abcdef" && st2.cursor == 0 && !st2.unsaved,
                     "m3b: write atom leaves bytes, cursor, and unsaved intact");
  }
}

// 二次レビュー M1: 外部削除後に append がファイルを再作成したとき、disk_base > 0 の同僚は rebind せず、
// disk_base == 0 の同僚は rebind したうえで append_disjoint を立てる。
void check_recreate_skips_reclaimed_peer(const std::filesystem::path& path) {
  std::error_code ec;
  std::filesystem::remove(path, ec);
  write_bytes(path, "INIT,");
  auto machine = mosa::Machine::create(16384);
  const std::string p = path_atom(path);
  const auto prep = machine->query("open(" + p + ", append, _, [alias(rc_a1), reposition(true)]), "
                                   "open(" + p + ", append, _, [alias(rc_a2)]), "
                                   "open(" + p + ", append, _, [alias(rc_a3), reposition(true)]), "
                                   "set_stream_position(rc_a1, stream_position(0, 1, 1)), "
                                   "set_stream_position(rc_a3, stream_position(0, 1, 1)), "
                                   "tab(rc_a2, 100000), flush_output(rc_a2), tab(rc_a2, 60000).");
  mosa_test::check(prep.kind == mosa::StopKind::Success, "r2-m1: prepare 3 append streams");
  auto& impl = mosa::engine_impl(*machine);
  const auto old_id = impl.streams.at(4).file_id;
  mosa_test::check(old_id.has_value() && impl.streams.at(3).disk_base == 0 && impl.streams.at(4).disk_base > 0 &&
                       impl.streams.at(5).disk_base == 0,
                   "r2-m1: rc_a2 reclaimed while peers stay unreclaimed");
  std::filesystem::remove(path, ec);
  const auto rec = machine->query("write(rc_a1, 's1'), flush_output(rc_a1).");
  mosa_test::check(rec.kind == mosa::StopKind::Success, "r2-m1: rc_a1 recreates deleted file");
  mosa_test::check(impl.streams.at(3).file_id.has_value() && impl.streams.at(3).file_id != old_id,
                   "r2-m1: rc_a1 switched to new file id");
  mosa_test::check(impl.streams.at(4).file_id == old_id && impl.streams.at(4).sink &&
                       impl.streams.at(4).sink->identity() == old_id,
                   "r2-m1: reclaimed rc_a2 is not rebound");
  mosa_test::check(impl.streams.at(5).file_id == impl.streams.at(3).file_id && impl.streams.at(5).append_disjoint,
                   "r2-m1: unreclaimed rc_a3 rebound and marked append_disjoint");
  const auto done = machine->query("write(rc_a2, 'TAIL'), close(rc_a2, [force(true)]), close(rc_a1), close(rc_a3).");
  mosa_test::check(done.kind == mosa::StopKind::Success, "r2-m1: cleanup close");
  mosa_test::check(slurp_file(path) == "INIT,s1", "r2-m1: rc_a2 tail does not leak into recreated file");
}

// 二次レビュー L1: used > total の赤字状態で ensure_append_budget が自己回収しても足りないときは
// seek_stream_end / trim_flushed_prefix を呼ばずに ResourceLimit を投げ、自己回収で収まるときは成功する。
void check_append_budget_deficit_atomic(const std::filesystem::path& append_path,
                                        const std::filesystem::path& fill_path) {
  std::error_code ec;
  std::filesystem::remove(append_path, ec);
  std::filesystem::remove(fill_path, ec);
  auto machine = mosa::Machine::create(16384);
  const auto prep = machine->query("open(" + path_atom(append_path) + ", append, _, [alias(df_a), reposition(true)]), "
                                   "tab(df_a, 4000), flush_output(df_a), "
                                   "set_stream_position(df_a, stream_position(0, 1, 1)), "
                                   "open(" + path_atom(fill_path) + ", write, _, [alias(df_fill)]).");
  mosa_test::check(prep.kind == mosa::StopKind::Success, "r2-l1: prepare append and fill");
  auto& impl = mosa::engine_impl(*machine);
  const std::size_t total = mosa::heap_byte_budget(impl.heap.limit());
  impl.streams.at(4).bytes.assign(total + 1000, ' ');
  impl.streams.at(4).unsaved = true;
  mosa_test::check(hits_limit(*machine, "write(df_a, 'abc')."), "r2-l1: deficit past self_drop throws ResourceLimit");
  const auto& st = impl.streams.at(3);
  mosa_test::check(st.cursor == 0 && st.char_no == 0 && st.line == 1 && st.line_pos == 1 && st.disk_base == 0 &&
                       st.on_disk == 4000 && st.bytes.size() == 4000 && !st.unsaved,
                   "r2-l1: append state stays completely untouched after limit");
  const std::size_t heap_b = mosa::heap_byte_budget(impl.heap.size());
  const std::size_t fill_size = total > heap_b + 3500 ? total - heap_b - 3500 : 0;
  impl.streams.at(4).bytes.assign(fill_size, ' ');
  mosa_test::check(machine->query("write(df_a, 'abc').").kind == mosa::StopKind::Success,
                   "r2-l1: deficit covered by self_drop succeeds");
  mosa_test::check(impl.streams.at(3).disk_base == 4000 && impl.streams.at(3).bytes == "abc",
                   "r2-l1: self reclaim trimmed flushed prefix before writing");
  impl.streams.at(4).bytes.clear();
  impl.streams.at(4).unsaved = false;
  mosa_test::check(machine->query("close(df_fill), close(df_a).").kind == mosa::StopKind::Success, "r2-l1: close");
  mosa_test::check(slurp_file(append_path) == std::string(4000, ' ') + "abc", "r2-l1: exact file contents kept");
}

// 二次レビュー L2: 外部追記後に回収した append は読戻し・切詰を system_error で拒否し、通常の追記は保つ。
void check_append_external_disjoint_reclaim(const std::filesystem::path& ext_path) {
  std::error_code ec;
  std::filesystem::remove(ext_path, ec);
  write_bytes(ext_path, "HEAD\n");
  auto machine = mosa::Machine::create(16384);
  const std::string ep = path_atom(ext_path);
  const auto prep = machine->query("open(" + ep + ", append, _, [alias(ex_a), reposition(true)]).");
  mosa_test::check(prep.kind == mosa::StopKind::Success, "r2-l2a: open append");
  {
    std::ofstream(ext_path, std::ios::binary | std::ios::app) << "EXT\n";
  }
  const auto rec = machine->query("tab(ex_a, 100000), flush_output(ex_a), tab(ex_a, 60000).");
  const auto& st = mosa::engine_impl(*machine).streams.at(3);
  mosa_test::check(rec.kind == mosa::StopKind::Success && st.append_disjoint && st.reclaimed_disjoint &&
                       st.disk_base == 100005,
                   "r2-l2a: external append + reclaim sets disjoint flags");
  const auto bad_pos = machine->query(
      "catch(set_stream_position(ex_a, stream_position(0, 1, 1)), error(E, _), true), E == system_error.");
  mosa_test::check(bad_pos.kind == mosa::StopKind::Success, "r2-l2a: reposition refused with system_error");
  const auto bad_open = machine->query("catch(open(" + ep + ", write, _), error(E, _), true), E == system_error.");
  mosa_test::check(bad_open.kind == mosa::StopKind::Success, "r2-l2a: peer open(write) refused");
  mosa_test::check(slurp_file(ext_path) == "HEAD\nEXT\n" + std::string(100000, ' '),
                   "r2-l2a: file not truncated by refused open");
  mosa_test::check(machine->query("write(ex_a, 'END'), close(ex_a).").kind == mosa::StopKind::Success,
                   "r2-l2a: streaming append still succeeds");
  mosa_test::check(slurp_file(ext_path) == "HEAD\nEXT\n" + std::string(160000, ' ') + "END",
                   "r2-l2a: full contents including external append preserved");
}

// 二次レビュー L2（同僚 write）: 外部追記後に回収した append があるとき、既に開いている同僚 write の flush も拒否する。
void check_append_disjoint_peer_flush(const std::filesystem::path& peer_path) {
  std::error_code ec;
  std::filesystem::remove(peer_path, ec);
  write_bytes(peer_path, "");
  auto machine = mosa::Machine::create(16384);
  const std::string pp = path_atom(peer_path);
  // write を先に開いてから append を開く（逆順だと open(write) の切詰で append が overwrite 化する）。
  mosa_test::check(machine->query("open(" + pp + ", write, _, [alias(ex_w)]).").kind == mosa::StopKind::Success,
                   "r2-l2b: open peer write");
  {
    std::ofstream(peer_path, std::ios::binary | std::ios::app) << "HEAD\n";
  }
  mosa_test::check(machine->query("open(" + pp + ", append, _, [alias(ex_b)]).").kind == mosa::StopKind::Success,
                   "r2-l2b: open peer append");
  {
    std::ofstream(peer_path, std::ios::binary | std::ios::app) << "EXT\n";
  }
  const auto rec = machine->query("tab(ex_b, 100000), flush_output(ex_b), tab(ex_b, 60000).");
  mosa_test::check(rec.kind == mosa::StopKind::Success && mosa::engine_impl(*machine).streams.at(4).reclaimed_disjoint,
                   "r2-l2b: peer reclaimed_disjoint set");
  const auto bad_flush =
      machine->query("write(ex_w, 'BBBB'), catch(flush_output(ex_w), error(E, _), true), E == system_error.");
  mosa_test::check(bad_flush.kind == mosa::StopKind::Success, "r2-l2b: peer write flush refused");
  mosa_test::check(slurp_file(peer_path) == "HEAD\nEXT\n" + std::string(100000, ' '),
                   "r2-l2b: file not overwritten by peer write");
  mosa_test::check(machine->query("close(ex_w, [force(true)]), close(ex_b).").kind == mosa::StopKind::Success,
                   "r2-l2b: cleanup close");
  mosa_test::check(slurp_file(peer_path) == "HEAD\nEXT\n" + std::string(160000, ' '),
                   "r2-l2b: peer append full bytes preserved");
}

// 二次レビュー L2 対照: 外部追記のない正常な append 回収では読戻しを許可する。
void check_append_clean_reclaim(const std::filesystem::path& clean_path, const std::filesystem::path& tmp_peer) {
  std::error_code ec;
  std::filesystem::remove(clean_path, ec);
  std::filesystem::remove(tmp_peer, ec);
  write_bytes(clean_path, "HEAD\n");
  auto machine = mosa::Machine::create(16384);
  const auto prep = machine->query("open(" + path_atom(clean_path) + ", append, _, [alias(cl_a), reposition(true)]), "
                                   "tab(cl_a, 40000), flush_output(cl_a), "
                                   "open(" + path_atom(tmp_peer) + ", write, P), tab(P, 100000), close(P).");
  const auto& st = mosa::engine_impl(*machine).streams.at(3);
  mosa_test::check(prep.kind == mosa::StopKind::Success && !st.append_disjoint && !st.reclaimed_disjoint &&
                       st.disk_base == 40005,
                   "r2-l2c: clean append reclaim keeps disjoint flags false");
  mosa_test::check(
      machine->query("set_stream_position(cl_a, stream_position(0, 1, 1)), close(cl_a).").kind ==
          mosa::StopKind::Success,
      "r2-l2c: clean append readback succeeds");
}

}  // namespace

int main() {
  const std::filesystem::path root{MOSA_SOURCE_DIR};
  const auto dir = root / "tests" / "tmp";
  std::filesystem::create_directories(dir);
  check_flow_budget(dir / "stream-budget-flow.txt", dir / "stream-budget-eof.txt");
  check_two_streams_share(dir / "stream-budget-two.txt");
  check_first_read_stays_small(dir / "h23-first-read.txt");
  check_reads_across_chunks(dir / "h23-chunks.txt");
  check_text_open_bom_budget(dir / "bom-budget-plain.txt", dir / "bom-budget-bom.txt", dir / "bom-budget-fill.txt",
                             dir / "bom-budget-keep.txt");
  check_output_stream_budget(dir / "out-budget.txt", dir / "out-budget.bin");
  check_flushed_stream_reclaim(dir / "rec-write.txt", dir / "rec-append.txt", dir / "rec-append-init.txt",
                               dir / "rec-bin.bin", dir / "rec-in.txt");
  check_tab_big_standard();
  check_reclaim_reposition_readback(dir / "h1-reposition.txt", dir / "h1-reposition-bom.txt", dir / "h1-peer.txt",
                                    dir / "h1-oom.txt");
  check_reclaim_peer_truncate(dir / "h2-fit.txt", dir / "h2-oom.txt", dir / "h2-peer.txt");
  check_reclaim_peer_save(dir / "h2-fit.txt", dir / "h2-oom.txt", dir / "h2-peer.txt");
  check_reclaim_external_truncate_and_unlink(dir / "m1-write.txt", dir / "m1-append.txt");
  check_bom_open_error_order(dir / "m2-flushed.txt", dir / "m2-fill.txt", dir / "m2-dir");
  check_output_limit_atomic_state(dir / "m3-append.txt", dir / "m3-write.txt");
  check_recreate_skips_reclaimed_peer(dir / "r2-m1-recreate.txt");
  check_append_budget_deficit_atomic(dir / "r2-l1-append.txt", dir / "r2-l1-fill.txt");
  check_append_external_disjoint_reclaim(dir / "r2-l2-ext.txt");
  check_append_disjoint_peer_flush(dir / "r2-l2-peer.txt");
  check_append_clean_reclaim(dir / "r2-l2-clean.txt", dir / "r2-l2-tmp-peer.txt");
  return mosa_test::failures();
}
