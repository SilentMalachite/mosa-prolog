// M-3・M-4・L-3: intake_term 再試行のヒープ回収、標準入力 ResourceLimit 保護、bind_hit の I/O 先行検査を検証する。
#include "harness.hpp"
#include "machine/internal.hpp"
#include "mosa/console.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>

namespace {

class StdinScope {
 public:
  explicit StdinScope(std::streambuf& buf) : old_(std::cin.rdbuf()) {
    drain();
    std::cin.rdbuf(&buf);
    std::cin.clear();
  }
  StdinScope(const StdinScope&) = delete;
  StdinScope& operator=(const StdinScope&) = delete;
  ~StdinScope() {
    drain();
    std::cin.rdbuf(old_);
    std::cin.clear();
  }

 private:
  static void drain() {
    std::stringstream empty;
    std::cin.rdbuf(empty.rdbuf());
    std::cin.clear();
    while (mosa::standard_input_get() != EOF) {
    }
    mosa::standard_input_clear();
  }

  std::streambuf* old_;
};

class FailingReadFileHandle final : public mosa::ReadFileHandle {
 public:
  explicit FailingReadFileHandle(std::optional<mosa::FileIdentity> id) noexcept : mosa::ReadFileHandle(id) {}
  mosa::ReadResult read_at(std::size_t, std::span<char>) const override { return {mosa::ReadStatus::Error, 0}; }
};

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

// M-3: 1._ % .\n を 30 回含め、Reader::next() が毎回 ~4,000 語の構造体セルを確保して再試行する入力でも
// 死んだ部分項セルが累積せず、小さなヒープ上限内で syntax_error を返して完了する。
void check_intake_term_truncates_retries() {
  std::string input = "[";
  for (int i = 0; i < 1000; ++i) input += "f(1,2,3),";
  for (int i = 0; i < 30; ++i) input += "1._ % .\n";
  input += "].\n";
  std::stringstream feed(input);
  StdinScope scope(*feed.rdbuf());
  auto machine = mosa::Machine::create(16384);  // 128 KiB 予算
  const std::size_t before = mosa::engine_impl(*machine).heap.size();
  bool limited = false;
  mosa::Stop stop;
  try {
    stop = machine->query("catch(read(_), error(syntax_error(_), _), true).");
  } catch (const mosa::ResourceLimit&) {
    limited = true;
  }
  mosa_test::check(!limited, "m3: repeated intake_term retries do not exhaust heap_limit");
  mosa_test::check(stop.kind == mosa::StopKind::Success, "m3: returns syntax_error cleanly");
  mosa_test::check(mosa::engine_impl(*machine).heap.size() <= before + 8192,
                   "m3: dead partial cells were reclaimed on retry");
}

// M-4a: 厳密に used == total（remaining == 0）の状態で pull_stream(user_input) を直接呼び、
// 回収不可なら消費前に ResourceLimit、回収可能ならフラッシュ済み先頭を回収して継続することを検証する。
void check_stdin_pull_checks_budget_before_get(const std::filesystem::path& fill_path) {
  {
    std::stringstream feed("z");
    StdinScope scope(*feed.rdbuf());
    auto machine = mosa::Machine::create(16384);
    const auto opened = machine->query("open(" + prolog_path(fill_path) + ", write, _, [alias(m4_fill)]).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "m4a: open fill stream");
    auto& impl = mosa::engine_impl(*machine);
    const std::size_t total = mosa::heap_byte_budget(impl.heap.limit());
    const std::size_t heap_used = mosa::heap_byte_budget(impl.heap.size());
    impl.streams.at(3).bytes.assign(total - heap_used, ' ');
    impl.streams.at(3).unsaved = true;
    mosa_test::check(mosa::stream_bytes_used(impl) == total, "m4a: exact budget saturation (remaining == 0)");
    bool limited = false;
    try {
      (void)mosa::pull_stream(impl, impl.streams.at(0));
    } catch (const mosa::ResourceLimit&) {
      limited = true;
    }
    mosa_test::check(limited, "m4a: pull_stream(user_input) throws ResourceLimit when remaining == 0");
    mosa_test::check(impl.streams.at(0).bytes.empty(), "m4a: no byte pushed past budget");
    mosa_test::check(mosa::standard_input_get() == 'z', "m4a: input byte was not lost");
    impl.streams.at(3).bytes.clear();
    impl.streams.at(3).unsaved = false;
    mosa_test::check(machine->query("close(m4_fill).").kind == mosa::StopKind::Success, "m4a: cleanup fill stream");
  }
  {
    std::stringstream feed("z");
    StdinScope scope(*feed.rdbuf());
    auto machine = mosa::Machine::create(16384);
    const std::string flushed(4096, 'f');
    const auto opened = machine->query(
        "open(" + prolog_path(fill_path) + ", write, _, [alias(m4_rec)]), "
        "write(m4_rec, '" + flushed + "'), flush_output(m4_rec), open_string(x, _).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "m4a reclaim: prepare flushed output and holder");
    auto& impl = mosa::engine_impl(*machine);
    const std::size_t total = mosa::heap_byte_budget(impl.heap.limit());
    const std::size_t base_used = mosa::heap_byte_budget(impl.heap.size()) + impl.streams.at(3).bytes.size();
    impl.streams.at(4).bytes.assign(total - base_used, ' ');
    mosa_test::check(mosa::stream_bytes_used(impl) == total, "m4a reclaim: exact budget saturation (remaining == 0)");
    const auto status = mosa::pull_stream(impl, impl.streams.at(0));
    mosa_test::check(status == mosa::PullStatus::More, "m4a reclaim: pull_stream succeeds after reclaiming");
    mosa_test::check(impl.streams.at(0).bytes == "z", "m4a reclaim: pulled exact byte");
    mosa_test::check(impl.streams.at(3).disk_base > 0, "m4a reclaim: flushed prefix was reclaimed");
    impl.streams.at(4).bytes.clear();
    mosa_test::check(machine->query("close(m4_rec), close('$stream'(4)).").kind == mosa::StopKind::Success,
                     "m4a reclaim: cleanup streams");
  }
}

// M-4b: user_input の未終端巨大項で ResourceLimit が出たあと、未消費バッファを破棄して予算と次クエリを復旧する。
void check_stdin_limit_discards_unconsumed() {
  {
    auto machine = mosa::Machine::create(16384);
    {
      std::stringstream feed("'" + std::string(160000, 'a'));
      StdinScope scope(*feed.rdbuf());
      bool limited = false;
      try {
        (void)machine->query("read(_).");
      } catch (const mosa::ResourceLimit&) {
        limited = true;
      }
      mosa_test::check(limited, "m4b: huge unterminated stdin term hits ResourceLimit");
      mosa_test::check(mosa::engine_impl(*machine).streams.at(0).bytes.empty(),
                       "m4b: unconsumed stdin buffer discarded on ResourceLimit");
      const auto small = machine->query("open_string(hello, S), get_char(S, C), C == h, close(S).");
      mosa_test::check(small.kind == mosa::StopKind::Success, "m4b: budget recovered for subsequent query");
    }
    // 同じ Machine インスタンスで後続入力が新しい read で正しく読めること。
    {
      std::stringstream next_feed("ok.\n");
      StdinScope next_scope(*next_feed.rdbuf());
      const auto next = machine->query("read(X), X == ok.");
      mosa_test::check(next.kind == mosa::StopKind::Success, "m4b: same machine reads ok cleanly");
    }
  }
  // peek_char で 1 文字先読み済み（had == 1）の状態で ResourceLimit が起きても先読み分だけ残ること。
  {
    std::stringstream feed("'" + std::string(160000, 'b'));
    StdinScope scope(*feed.rdbuf());
    auto machine = mosa::Machine::create(16384);
    mosa_test::check(machine->query("peek_char(P), P == ''''.").kind == mosa::StopKind::Success, "m4b: peek quote");
    bool limited = false;
    try {
      (void)machine->query("read(_).");
    } catch (const mosa::ResourceLimit&) {
      limited = true;
    }
    mosa_test::check(limited, "m4b: read after peek hits ResourceLimit");
    mosa_test::check(mosa::engine_impl(*machine).streams.at(0).bytes == "'",
                     "m4b: pre-existing peeked byte preserved while new bytes dropped");
  }
}

// L-3: bind_hit が遅延 I/O（prop_cell）を先に実行し、system_error 時に第 1・第 2 引数を束縛しないこと。
void check_stream_property_no_partial_bind(const std::filesystem::path& path) {
  {
    // 空ファイルにして cursor == bytes.size() とし、end_of_stream の評価で確実に read_at を通す。
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
  }
  auto machine = mosa::Machine::create();
  const auto opened = machine->query("open(" + prolog_path(path) + ", read, _, [alias(l3_r)]).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "l3: open reader");
  auto& impl = mosa::engine_impl(*machine);
  impl.streams.at(3).source = std::make_unique<FailingReadFileHandle>(impl.streams.at(3).source->identity());
  const auto check_err = machine->query(
      "catch((stream_property(S, end_of_stream(E)), fail), error(Err, _), true), "
      "Err == system_error, var(S), var(E).");
  mosa_test::check(check_err.kind == mosa::StopKind::Success,
                   "l3: io error leaves both stream and property unbound");
  mosa_test::check(machine->query("close(l3_r).").kind == mosa::StopKind::Success, "l3: close reader");
  const auto self_match = machine->query("\\+ (stream_property(X, X)), var(X).");
  mosa_test::check(self_match.kind == mosa::StopKind::Success, "l3: stream_property(X, X) fails cleanly");
}

}  // namespace

int main() {
  const std::filesystem::path dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp";
  std::filesystem::create_directories(dir);
  check_intake_term_truncates_retries();
  check_stdin_pull_checks_budget_before_get(dir / "m4a_fill.txt");
  check_stdin_limit_discards_unconsumed();
  check_stream_property_no_partial_bind(dir / "l3_prop.txt");
  return mosa_test::failures();
}
