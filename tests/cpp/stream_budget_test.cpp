// 流れの読みのバイト予算（Claude のレビューの M1、L2、L3、L10）。予算は開いた時点の写しではなく
// 読むたびに全体から数え、止まった塊は抜けず、終わりを見た後で足された分も peek の後なら読める。
// stream_test.cpp が 800 行に近づいたので分けた。
#include "harness.hpp"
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
  return mosa_test::failures();
}
