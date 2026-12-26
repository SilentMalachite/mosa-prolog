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

// BUG-13（P1-08 方向 1）。write で開いたファイル A を改名して B を A へ移し、B を append で開いたあと
// A 側を close しても、B の append ストリームが overwrite 化せず外部追記データを保持する。
void check_write_then_append_swap() {
  const auto path_a = tmp_path("bug13_p108_a.txt");
  const auto path_b = tmp_path("bug13_p108_b.txt");
  const auto path_old = tmp_path("bug13_p108_old.txt");
  put_file(path_a, "AAA");
  put_file(path_b, "BBB");
  fresh(path_old);
  auto machine = mosa::Machine::create();
  const auto open_w = machine->query("open('" + path_a + "', write, _, [alias(p108_w)]).");
  mosa_test::check(open_w.kind == mosa::StopKind::Success, "p108 dir1: open write A");
  std::error_code ec;
  std::filesystem::rename(mosa::path_from_utf8(path_a), mosa::path_from_utf8(path_old), ec);
  if (!ec) std::filesystem::rename(mosa::path_from_utf8(path_b), mosa::path_from_utf8(path_a), ec);
  if (!ec) {
    const auto open_ap = machine->query("open('" + path_a + "', append, _, [alias(p108_ap)]).");
    mosa_test::check(open_ap.kind == mosa::StopKind::Success, "p108 dir1: open append B");
    const auto save_w = machine->query("write(p108_w, done), close(p108_w).");
    std::ofstream(mosa::path_from_utf8(path_a), std::ios::binary | std::ios::app) << "EXTERNAL";
    const auto save_ap = machine->query("write(p108_ap, p), close(p108_ap).");
    mosa_test::check(save_ap.kind == mosa::StopKind::Success, "p108 dir1: close append B");
    mosa_test::check(holds(path_a, "BBBEXTERNALp"),
                     "p108 dir1: B must keep external append, got " + slurp(path_a).value_or("<missing>"));
    if (save_w.kind == mosa::StopKind::Success) {
      mosa_test::check(holds(path_old, "done"),
                       "p108 dir1: renamed A keeps write, got " + slurp(path_old).value_or("<missing>"));
    }
  }
  fresh(path_a);
  fresh(path_b);
  fresh(path_old);
}

// BUG-13（P1-08 方向 2）。入れ替え後に B の append 側を先に close しても、元の write ストリーム A の
// 未保存書き込み（draft）が消されない。
void check_append_then_write_swap() {
  const auto path_a = tmp_path("bug13_p108_a2.txt");
  const auto path_b = tmp_path("bug13_p108_b2.txt");
  const auto path_old = tmp_path("bug13_p108_old2.txt");
  put_file(path_a, "AAA");
  put_file(path_b, "BBB");
  fresh(path_old);
  auto machine = mosa::Machine::create();
  const auto open_w = machine->query("open('" + path_a + "', write, _, [alias(p108_w2)]), write(p108_w2, draft).");
  mosa_test::check(open_w.kind == mosa::StopKind::Success, "p108 dir2: open write A and edit");
  std::error_code ec;
  std::filesystem::rename(mosa::path_from_utf8(path_a), mosa::path_from_utf8(path_old), ec);
  if (!ec) std::filesystem::rename(mosa::path_from_utf8(path_b), mosa::path_from_utf8(path_a), ec);
  if (!ec) {
    const auto save_ap = machine->query("open('" + path_a + "', append, Ap), write(Ap, p), close(Ap).");
    mosa_test::check(save_ap.kind == mosa::StopKind::Success, "p108 dir2: append B and close");
    mosa_test::check(mosa::engine_impl(*machine).streams[3].unsaved,
                     "p108 dir2: write stream A must stay unsaved after append B closes");
    const auto save_w = machine->query("close(p108_w2).");
    mosa_test::check(holds(path_a, "BBBp"), "p108 dir2: B stays BBBp, got " + slurp(path_a).value_or("<missing>"));
    if (save_w.kind == mosa::StopKind::Success) {
      mosa_test::check(holds(path_old, "draft"),
                       "p108 dir2: renamed A keeps draft, got " + slurp(path_old).value_or("<missing>"));
    }
  }
  fresh(path_a);
  fresh(path_b);
  fresh(path_old);
}

struct ScopedProbeError {
  mosa::IdentityProbeHook previous = nullptr;
  ScopedProbeError() noexcept
      : previous(mosa::set_identity_probe_hook(
            []() -> std::optional<mosa::IdentityProbeStatus> { return mosa::IdentityProbeStatus::Error; })) {}
  ~ScopedProbeError() { mosa::set_identity_probe_hook(previous); }
};

// BUG-13（P1-09）。fstat / GetFileInformationByHandle による実体 ID 取得が失敗したとき、非通常ファイルと
// 混同して保護を無効化せず、read / write / append のいずれでも system_error で open を中止して元ファイルを保つ。
void check_identity_probe_error_aborts_open() {
  const auto path = tmp_path("bug13_p109_probe.bin");
  const std::string data(4096, 'Q');
  put_file(path, data);
  auto machine = mosa::Machine::create();
  // 正常な read ストリームを 1 本開いておく。
  const auto ok_read = machine->query("open('" + path + "', read, _, [type(binary), alias(p109_ok)]).");
  mosa_test::check(ok_read.kind == mosa::StopKind::Success, "p109: open healthy reader");
  {
    ScopedProbeError inject;
    const auto fail_r = machine->query("catch(open('" + path + "', read, _), error(E, _), true), E == system_error.");
    mosa_test::check(fail_r.kind == mosa::StopKind::Success, "p109: read open aborts with system_error");
    const auto fail_w = machine->query("catch(open('" + path + "', write, _), error(E, _), true), E == system_error.");
    mosa_test::check(fail_w.kind == mosa::StopKind::Success, "p109: write open aborts with system_error");
    const auto fail_a =
        machine->query("catch(open('" + path + "', append, _), error(E, _), true), E == system_error.");
    mosa_test::check(fail_a.kind == mosa::StopKind::Success, "p109: append open aborts with system_error");
  }
  mosa_test::check(holds(path, data),
                   "p109: file stays 4096B on probe error, got size=" +
                       std::to_string(slurp(path).value_or("").size()));
  const auto read_ok = machine->query("get_byte(p109_ok, B), B =:= 81, close(p109_ok).");
  mosa_test::check(read_ok.kind == mosa::StopKind::Success, "p109: existing reader stays healthy");
  fresh(path);
}

// BUG-13（P2-03）。open/close を繰り返しても streams / trail.slots ベクタが毎回再確保されず幾何級数的に拡張する。
void check_open_close_linear_capacity_growth() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  std::size_t last_cap = impl.streams.capacity();
  std::size_t reallocs = 0;
  for (int i = 0; i < 2000; ++i) {
    const auto stop = machine->query("open_string(hello, S), close(S).");
    mosa_test::check(stop.kind == mosa::StopKind::Success, "p203: open_string/close");
    if (impl.streams.capacity() != last_cap) {
      ++reallocs;
      last_cap = impl.streams.capacity();
    }
  }
  mosa_test::check(reallocs <= 20,
                   "p203: streams capacity should grow geometrically, got reallocs=" + std::to_string(reallocs));
}

}  // namespace

int main() {
  check_write_after_swap_keeps_swapped_file();
  check_concurrent_swap_with_write_keeps_b();
  check_bad_alloc_keeps_file();
  check_stage_io_error_aborts_truncate();
  check_write_then_append_swap();
  check_append_then_write_swap();
  check_identity_probe_error_aborts_open();
  check_open_close_linear_capacity_growth();
  return mosa_test::failures();
}
