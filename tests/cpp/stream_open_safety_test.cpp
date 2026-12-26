// BUG-13B（P1-04・P1-05・P1-06）。書き込みストリームの実体保持・切り詰め後の無確保コミット・先読み I/O 障害中止を検証する。
// file_flush_test.cpp が 800 行上限に近づいたため、open/save の原子性テストを分離した。

#include "harness.hpp"
#include "machine/internal.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"
#include "mosa/repl.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <new>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

// P1-05 の std::bad_alloc 注入用カウンタ。有効な間だけ指定回数目の通常確保で std::bad_alloc を送出する。
std::atomic<bool> g_inject_active{false};
std::atomic<int> g_fail_countdown{0};

}  // namespace

void* operator new(std::size_t size) {
  if (g_inject_active.load(std::memory_order_relaxed)) {
    const int left = g_fail_countdown.fetch_sub(1, std::memory_order_relaxed);
    if (left == 1) throw std::bad_alloc();
  }
  if (size == 0) size = 1;
  void* ptr = std::malloc(size);
  if (ptr == nullptr) throw std::bad_alloc();
  return ptr;
}

void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }

namespace {

struct AllocFailGuard {
  explicit AllocFailGuard(int fail_at) {
    g_fail_countdown.store(fail_at, std::memory_order_relaxed);
    g_inject_active.store(true, std::memory_order_release);
  }
  ~AllocFailGuard() { g_inject_active.store(false, std::memory_order_release); }
};

std::string tmp_path(std::string_view name) {
  return std::string(MOSA_SOURCE_DIR) + "/tests/tmp/" + std::string(name);
}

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

// BUG-13B（P1-04）。open(A, write, W) 後に A を改名し B を A へ差し替えてから write(W, done) を
// close / flush_output / halt のいずれで保存しても、差し替え先 B（30,000 B）が破壊されない。
void check_write_after_swap_keeps_swapped_file() {
  const auto path_a = tmp_path("bug13_p104_a.bin");
  const auto path_b = tmp_path("bug13_p104_b.bin");
  const auto path_old = tmp_path("bug13_p104_old.bin");
  const std::string data_a(4096, 'A');
  const std::string data_b(30000, 'Z');
  for (const std::string save : {"close(p104_w)", "flush_output(p104_w)", "halt"}) {
    put_file(path_a, data_a);
    put_file(path_b, data_b);
    fresh(path_old);
    auto machine = mosa::Machine::create();
    const auto opened = machine->query("open('" + path_a + "', write, _, [alias(p104_w)]).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "p104 (" + save + "): open write");
    std::error_code ec;
    std::filesystem::rename(mosa::path_from_utf8(path_a), mosa::path_from_utf8(path_old), ec);
    if (!ec) std::filesystem::rename(mosa::path_from_utf8(path_b), mosa::path_from_utf8(path_a), ec);
    if (!ec) {
      (void)machine->query("write(p104_w, done), " + save + ".");
      mosa_test::check(holds(path_a, data_b),
                       "p104 (" + save + "): swapped B must stay 30000B, got size=" +
                           std::to_string(slurp(path_a).value_or("").size()));
    }
  }
  fresh(path_a);
  fresh(path_b);
  fresh(path_old);
}

// BUG-13B（P1-04 並行版）。先読み中のファイル入れ替え後に write(W, done), close(W) しても B が破壊されない。
void check_concurrent_swap_with_write_keeps_b() {
  const auto path_a = tmp_path("bug13_p104c_a.bin");
  const auto path_b = tmp_path("bug13_p104c_b.bin");
  const auto path_old = tmp_path("bug13_p104c_old.bin");
  const std::string big_a(32 * 1024 * 1024, 'A');
  const std::string data_b(30000, 'Z');
  for (int round = 0; round < 3; ++round) {
    put_file(path_a, big_a);
    put_file(path_b, data_b);
    fresh(path_old);
    auto machine = mosa::Machine::create();
    const auto opened = machine->query("open('" + path_a + "', read, _, [type(binary), alias(ra)]), "
                                       "open('" + path_b + "', read, _, [type(binary), alias(rb)]).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "p104c: open A and B");
    std::atomic<bool> start{false};
    std::thread swapper([&] {
      while (!start.load(std::memory_order_acquire)) {}
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      std::error_code ec;
      std::filesystem::rename(mosa::path_from_utf8(path_a), mosa::path_from_utf8(path_old), ec);
      if (!ec) std::filesystem::rename(mosa::path_from_utf8(path_b), mosa::path_from_utf8(path_a), ec);
    });
    start.store(true, std::memory_order_release);
    (void)machine->query("open('" + path_a + "', write, W), write(W, done), close(W).");
    swapper.join();
    const auto read_b = machine->query("get_byte(rb, B), B =:= 90, close(ra), close(rb).");
    mosa_test::check(read_b.kind == mosa::StopKind::Success,
                     "p104c: B reader keeps unread bytes after write+close (round " + std::to_string(round) + ")");
  }
  fresh(path_a);
  fresh(path_b);
  fresh(path_old);
}

// BUG-13B（P1-05）。BOM 3 バイト保持のテキスト read がある状態で write open 中のどのメモリ確保が
// std::bad_alloc で失敗しても、元ファイルが 0 バイトに破壊されず未読データも失われない。
void check_bad_alloc_keeps_file() {
  const auto path = tmp_path("bug13_p105_alloc.txt");
  const std::string data = "abc" + std::string(30000, 'x');
  bool saw_bad_alloc = false;
  for (int fail_at = 1; fail_at <= 64; ++fail_at) {
    put_file(path, data);
    auto machine = mosa::Machine::create();
    const auto opened = machine->query("open('" + path + "', read, _, [alias(p105_r)]).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "p105: open text reader");
    const std::size_t before_streams = mosa::engine_impl(*machine).streams.size();
    bool threw = false;
    try {
      AllocFailGuard guard(fail_at);
      (void)machine->query("open('" + path + "', write, _, [alias(p105_w)]).");
    } catch (const std::bad_alloc&) {
      threw = true;
      saw_bad_alloc = true;
    }
    const auto& streams = mosa::engine_impl(*machine).streams;
    if (threw && streams.size() == before_streams) {
      mosa_test::check(holds(path, data),
                       "p105: bad_alloc before commit at step " + std::to_string(fail_at) + " wiped file to size=" +
                           std::to_string(slurp(path).value_or("").size()));
      mosa_test::check(streams[3].bytes == "abc", "p105: uncommitted open keeps reader bytes");
    } else if (threw) {
      // open 自体が原子的に完了した後（GC 安全点等）の bad_alloc であれば、読み手が全 30,003B を保持していること。
      mosa_test::check(streams.size() == before_streams + 1 && streams[3].bytes == data && !streams[3].source,
                       "p105: committed open after step " + std::to_string(fail_at) + " must preserve all reader bytes");
    } else {
      const auto closed = machine->query("close(p105_w), get_char(p105_r, A), get_char(p105_r, B), "
                                         "get_char(p105_r, C), get_char(p105_r, D), [A,B,C,D] == [a,b,c,x], "
                                         "close(p105_r).");
      mosa_test::check(closed.kind == mosa::StopKind::Success, "p105: successful open preserves reader");
    }
  }
  mosa_test::check(saw_bad_alloc, "p105: bad_alloc was injected");
  fresh(path);
}

class FailingReadFileHandle : public mosa::ReadFileHandle {
 public:
  explicit FailingReadFileHandle(std::optional<mosa::FileIdentity> id) noexcept : mosa::ReadFileHandle(id) {}
  mosa::ReadResult read_at(std::size_t, std::span<char>) const override { return {mosa::ReadStatus::Error, 0}; }
};

// BUG-13B（P1-06）。先読み中に I/O エラー（EIO 等）が発生したら EOF と誤認せず切り詰めを中止し、元ファイルを保つ。
void check_stage_io_error_aborts_truncate() {
  const auto path = tmp_path("bug13_p106_eio.txt");
  const std::string data = "abc" + std::string(30000, 'x');
  put_file(path, data);
  auto machine = mosa::Machine::create();
  const auto opened = machine->query("open('" + path + "', read, _, [alias(p106_r)]).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "p106: open text reader");
  auto& reader = mosa::engine_impl(*machine).streams[3];
  const auto id = reader.source->identity();
  mosa_test::check(id.has_value(), "p106: reader has file identity");
  reader.source = std::make_unique<FailingReadFileHandle>(id);
  const auto stop = machine->query("catch(open('" + path + "', write, _), error(E, _), true), E == system_error.");
  mosa_test::check(stop.kind == mosa::StopKind::Success, "p106: io error aborts write open with system_error");
  mosa_test::check(holds(path, data),
                   "p106: file stays intact on stage io error, got size=" +
                       std::to_string(slurp(path).value_or("").size()));
  fresh(path);
}

}  // namespace

int main() {
  check_write_after_swap_keeps_swapped_file();
  check_concurrent_swap_with_write_keeps_b();
  check_bad_alloc_keeps_file();
  check_stage_io_error_aborts_truncate();
  return mosa_test::failures();
}
