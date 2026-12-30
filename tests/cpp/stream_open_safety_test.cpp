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
      const auto saved = machine->query("write(p104_w, done), " + save + ".");
      const auto expected_stop = save == "halt" ? mosa::StopKind::Halt : mosa::StopKind::Success;
      mosa_test::check(saved.kind == expected_stop, "p104 (" + save + "): write to renamed A must succeed");
      mosa_test::check(holds(path_a, data_b),
                       "p104 (" + save + "): swapped B must stay 30000B, got size=" +
                           std::to_string(slurp(path_a).value_or("").size()));
      mosa_test::check(holds(path_old, "done"),
                       "p104 (" + save + "): renamed A must receive done, got " + slurp(path_old).value_or("<missing>"));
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
    const std::size_t before_streams = mosa::engine_impl(*machine).streams.next_id();
    bool threw = false;
    try {
      AllocFailGuard guard(fail_at);
      (void)machine->query("open('" + path + "', write, _, [alias(p105_w)]).");
    } catch (const std::bad_alloc&) {
      threw = true;
      saw_bad_alloc = true;
    }
    const auto& streams = mosa::engine_impl(*machine).streams;
    if (threw && streams.next_id() == before_streams) {
      mosa_test::check(holds(path, data),
                       "p105: bad_alloc before commit at step " + std::to_string(fail_at) + " wiped file to size=" +
                           std::to_string(slurp(path).value_or("").size()));
      mosa_test::check(streams.at(3).bytes == "abc", "p105: uncommitted open keeps reader bytes");
    } else if (threw) {
      // open 自体が原子的に完了した後（GC 安全点等）の bad_alloc であれば、読み手が全 30,003B を保持していること。
      mosa_test::check(streams.next_id() == before_streams + 1 && streams.at(3).bytes == data && !streams.at(3).source,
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
  auto& reader = mosa::engine_impl(*machine).streams.at(3);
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
    mosa_test::check(save_w.kind == mosa::StopKind::Success, "p108 dir1: close write A succeeds");
    mosa_test::check(holds(path_a, "BBBEXTERNALp"),
                     "p108 dir1: B must keep external append, got " + slurp(path_a).value_or("<missing>"));
    mosa_test::check(holds(path_old, "done"),
                     "p108 dir1: renamed A keeps write, got " + slurp(path_old).value_or("<missing>"));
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
    mosa_test::check(mosa::engine_impl(*machine).streams.at(3).unsaved,
                     "p108 dir2: write stream A must stay unsaved after append B closes");
    const auto save_w = machine->query("close(p108_w2).");
    mosa_test::check(save_w.kind == mosa::StopKind::Success, "p108 dir2: close write A succeeds");
    mosa_test::check(holds(path_a, "BBBp"), "p108 dir2: B stays BBBp, got " + slurp(path_a).value_or("<missing>"));
    mosa_test::check(holds(path_old, "draft"),
                     "p108 dir2: renamed A keeps draft, got " + slurp(path_old).value_or("<missing>"));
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

// BUG-13（P2-03）および H-4。open/close を繰り返しても開放中ストリーム数が 3 のまま保たれ、番号は再利用しない。
void check_open_close_linear_capacity_growth() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  for (int i = 0; i < 2000; ++i) {
    const auto stop = machine->query("open_string(hello, S), close(S).");
    mosa_test::check(stop.kind == mosa::StopKind::Success, "p203: open_string/close");
    mosa_test::check(impl.streams.open_count() == 3, "p203: closed streams are released immediately");
  }
  mosa_test::check(impl.streams.next_id() == 2003, "p203: stream IDs remain monotonic");
}

// BUG-13（P1-10 パターン A）。write の上書きで overwrite 化した append ストリームが、ファイル入れ替え後に
// close されても入れ替え先 B（30,000B）を切り詰めず、元の A（old）へ書き戻す。
void check_append_overwrite_swap_keeps_b() {
  const auto path_a = tmp_path("bug13_p110a_a.txt");
  const auto path_b = tmp_path("bug13_p110a_b.txt");
  const auto path_old = tmp_path("bug13_p110a_old.txt");
  const std::string data_b(30000, 'Z');
  put_file(path_a, "x,");
  put_file(path_b, data_b);
  fresh(path_old);
  auto machine = mosa::Machine::create();
  const auto setup = machine->query("open('" + path_a + "', append, _, [alias(p110a_ap)]), "
                                    "open('" + path_a + "', write, W), write(W, 'BBBBBB'), close(W).");
  mosa_test::check(setup.kind == mosa::StopKind::Success, "p110a: setup append + write");
  std::error_code ec;
  std::filesystem::rename(mosa::path_from_utf8(path_a), mosa::path_from_utf8(path_old), ec);
  if (!ec) std::filesystem::rename(mosa::path_from_utf8(path_b), mosa::path_from_utf8(path_a), ec);
  if (!ec) {
    const auto saved = machine->query("write(p110a_ap, cc), close(p110a_ap).");
    mosa_test::check(saved.kind == mosa::StopKind::Success, "p110a: close append succeeds");
    mosa_test::check(holds(path_a, data_b),
                     "p110a: swapped B stays 30000B, got size=" + std::to_string(slurp(path_a).value_or("").size()));
    mosa_test::check(holds(path_old, "x,cc"),
                     "p110a: renamed A gets x,cc, got " + slurp(path_old).value_or("<missing>"));
  }
  fresh(path_a);
  fresh(path_b);
  fresh(path_old);
}

// BUG-13（P1-10 パターン B）。純粋 append ストリームでもファイル入れ替え後に B を汚染せず元ファイルへ追記する。
void check_pure_append_swap_keeps_b() {
  const auto path_a = tmp_path("bug13_p110b_a.txt");
  const auto path_b = tmp_path("bug13_p110b_b.txt");
  const auto path_old = tmp_path("bug13_p110b_old.txt");
  const std::string data_b(30000, 'B');
  put_file(path_a, "AAA");
  put_file(path_b, data_b);
  fresh(path_old);
  auto machine = mosa::Machine::create();
  const auto setup = machine->query("open('" + path_a + "', append, _, [alias(p110b_ap)]).");
  mosa_test::check(setup.kind == mosa::StopKind::Success, "p110b: open append A");
  std::error_code ec;
  std::filesystem::rename(mosa::path_from_utf8(path_a), mosa::path_from_utf8(path_old), ec);
  if (!ec) std::filesystem::rename(mosa::path_from_utf8(path_b), mosa::path_from_utf8(path_a), ec);
  if (!ec) {
    const auto saved = machine->query("write(p110b_ap, 'TAIL'), close(p110b_ap).");
    mosa_test::check(saved.kind == mosa::StopKind::Success, "p110b: close append succeeds");
    mosa_test::check(holds(path_a, data_b),
                     "p110b: swapped B stays 30000B, got size=" + std::to_string(slurp(path_a).value_or("").size()));
    mosa_test::check(holds(path_old, "AAATAIL"),
                     "p110b: renamed A gets AAATAIL, got " + slurp(path_old).value_or("<missing>"));
  }
  fresh(path_a);
  fresh(path_b);
  fresh(path_old);
}

// BUG-13（P1-11）。write で開いた A を別名 old へ退避し、元のパス A にディレクトリを作っても、
// 生存中の実体 old へ書き戻せる。
void check_write_rename_then_mkdir_keeps_old() {
  const auto path_a = tmp_path("bug13_p111_a");
  const auto path_old = tmp_path("bug13_p111_old.txt");
  std::error_code ec;
  std::filesystem::remove_all(mosa::path_from_utf8(path_a), ec);
  put_file(path_a, std::string(4096, 'O'));
  fresh(path_old);
  auto machine = mosa::Machine::create();
  const auto opened = machine->query("open('" + path_a + "', write, _, [alias(p111_w)]).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "p111: open write A");
  std::filesystem::rename(mosa::path_from_utf8(path_a), mosa::path_from_utf8(path_old), ec);
  if (!ec) std::filesystem::create_directory(mosa::path_from_utf8(path_a), ec);
  if (!ec) {
    const auto saved = machine->query("write(p111_w, 'NEW_DATA'), close(p111_w).");
    mosa_test::check(saved.kind == mosa::StopKind::Success, "p111: close succeeds for renamed live entity");
    mosa_test::check(holds(path_old, "NEW_DATA"),
                     "p111: renamed file gets NEW_DATA, got " + slurp(path_old).value_or("<missing>"));
  }
  std::filesystem::remove_all(mosa::path_from_utf8(path_a), ec);
  fresh(path_old);
}

// BUG-13（P1-13）。読み取り専用ファイル（書き込み不可）への append open は open 時点で permission_error で拒否する。
void check_readonly_append_refused_at_open() {
  const auto path = tmp_path("bug13_p113_ro.txt");
  const auto fs_path = mosa::path_from_utf8(path);
  std::error_code ec;
  std::filesystem::permissions(fs_path, std::filesystem::perms::owner_all, ec);
  put_file(path, "BASE\n");
  std::filesystem::permissions(fs_path, std::filesystem::perms::owner_read | std::filesystem::perms::group_read |
                                            std::filesystem::perms::others_read,
                               std::filesystem::perm_options::replace, ec);
  // root 権限などで書き込み制限が効かない環境では検査をスキップする。
  const bool blocked = !std::ofstream(fs_path, std::ios::binary | std::ios::app).is_open();
  if (blocked) {
    auto machine = mosa::Machine::create();
    const auto res = machine->query("catch((open('" + path +
                                    "', append, _), fail), error(E, _), true), nonvar(E), "
                                    "E = permission_error(open, source_sink, _).");
    mosa_test::check(res.kind == mosa::StopKind::Success, "p113: readonly append fails with permission_error");
    mosa_test::check(holds(path, "BASE\n"), "p113: readonly file stays untouched");
  }
  std::filesystem::permissions(fs_path, std::filesystem::perms::owner_all, ec);
  fresh(path);
}

// BUG-13（P2-04）。通常読み取り（get_byte / get_char / read_term / at_end_of_stream / stream_property /
// set_stream_position）中に ReadStatus::Error が起きたら EOF 扱いせず system_error を送出する。
void check_read_io_error_raises_system_error() {
  const auto path = tmp_path("bug13_p204_eio.txt");
  put_file(path, "hello.");
  auto machine = mosa::Machine::create();
  const auto opened = machine->query("open('" + path + "', read, _, [type(binary), alias(p204_b)]), "
                                     "open('" + path + "', read, _, [bom(false), alias(p204_t)]).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "p204: open binary and text readers");
  auto& impl = mosa::engine_impl(*machine);
  impl.streams.at(3).source = std::make_unique<FailingReadFileHandle>(impl.streams.at(3).source->identity());
  impl.streams.at(4).source = std::make_unique<FailingReadFileHandle>(impl.streams.at(4).source->identity());
  for (const std::string& goal : {std::string{"get_byte(p204_b, _)"}, std::string{"get_char(p204_t, _)"},
                                  std::string{"read_term(p204_t, _, [])"}, std::string{"at_end_of_stream(p204_t)"},
                                  std::string{"stream_property(p204_t, end_of_stream(_))"},
                                  std::string{"set_stream_position(p204_t, stream_position(10, 1, 11))"}}) {
    const auto res = machine->query("catch(" + goal + ", error(E, _), true), E == system_error.");
    mosa_test::check(res.kind == mosa::StopKind::Success, "p204: " + goal + " must raise system_error");
  }
  (void)machine->query("close(p204_b), close(p204_t).");
  fresh(path);
}

// BUG-13（P2-05）。複数 append 中にファイルが削除され S1 が再作成した後、W が上書きしても S2 の file_id が同期され
// h22_append_open の不変条件（INIT,cc）が保たれる。
void check_deleted_append_recreate_syncs_peer() {
  const auto path = tmp_path("bug13_p205_recreate.txt");
  put_file(path, "INIT,");
  auto machine = mosa::Machine::create();
  const auto opened = machine->query("open('" + path + "', append, _, [alias(p205_s1)]), "
                                     "open('" + path + "', append, _, [alias(p205_s2)]).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "p205: open S1 and S2");
  fresh(path);
  const auto done = machine->query("write(p205_s1, s1), close(p205_s1), "
                                   "open('" + path + "', write, W), write(W, 'WWWWWWWWWW'), close(W), "
                                   "write(p205_s2, cc), close(p205_s2).");
  mosa_test::check(done.kind == mosa::StopKind::Success, "p205: recreate, write, close S2");
  mosa_test::check(holds(path, "INIT,cc"),
                   "p205: peer append stays synced after recreate, got " + slurp(path).value_or("<missing>"));
  fresh(path);
}

// BUG-13（P2-06）。存在しないパスへの write / append open が途中失敗した際、空ファイルを残さない。
void check_failed_new_open_leaves_no_file() {
  const auto path_w = tmp_path("bug13_p206_new_w.txt");
  const auto path_a = tmp_path("bug13_p206_new_a.txt");
  fresh(path_w);
  fresh(path_a);
  auto machine = mosa::Machine::create();
  {
    ScopedProbeError inject;
    const auto rw = machine->query("catch(open('" + path_w + "', write, _), error(E, _), true), E == system_error.");
    const auto ra = machine->query("catch(open('" + path_a + "', append, _), error(E, _), true), E == system_error.");
    mosa_test::check(rw.kind == mosa::StopKind::Success && ra.kind == mosa::StopKind::Success,
                     "p206: probe error aborts new open");
  }
  std::error_code ec;
  mosa_test::check(!std::filesystem::exists(mosa::path_from_utf8(path_w), ec),
                   "p206: failed new write open leaves no empty file");
  mosa_test::check(!std::filesystem::exists(mosa::path_from_utf8(path_a), ec),
                   "p206: failed new append open leaves no empty file");
  // std::bad_alloc が open の途中で起きても新規ファイルが残らないこと。
  for (int fail_at = 1; fail_at <= 48; ++fail_at) {
    fresh(path_w);
    auto m = mosa::Machine::create();
    const std::size_t before = mosa::engine_impl(*m).streams.next_id();
    bool threw = false;
    try {
      AllocFailGuard guard(fail_at);
      (void)m->query("open('" + path_w + "', write, _).");
    } catch (const std::bad_alloc&) {
      threw = true;
    }
    if (threw && mosa::engine_impl(*m).streams.next_id() == before) {
      mosa_test::check(!std::filesystem::exists(mosa::path_from_utf8(path_w), ec),
                       "p206: bad_alloc at step " + std::to_string(fail_at) + " left empty file");
    }
  }
  fresh(path_w);
  fresh(path_a);
}

// BUG-13（P1-14）。open(F, write, W) が 0B に切り詰めた直後に W を空のまま閉じても、同じ実体を開いていた
// append / write ストリームの on_disk が精算され、先頭欠落や異種データ混合破損が起きない。
void check_empty_write_open_settles_peers() {
  const auto path_ap = tmp_path("bug13_p114_ap.txt");
  put_file(path_ap, "x,");
  {
    auto machine = mosa::Machine::create();
    const auto res = machine->query("open('" + path_ap + "', append, Ap), open('" + path_ap +
                                    "', write, W), close(W), write(Ap, cc), close(Ap).");
    mosa_test::check(res.kind == mosa::StopKind::Success, "p114a: append + empty write close");
    mosa_test::check(holds(path_ap, "x,cc"),
                     "p114a: append keeps snapshot after empty write truncate, got " + slurp(path_ap).value_or("<missing>"));
  }
  const auto path_w = tmp_path("bug13_p114_w.txt");
  fresh(path_w);
  {
    auto machine = mosa::Machine::create();
    const auto prep = machine->query("open('" + path_w + "', write, _, [alias(p114_w1)]), write(p114_w1, 'HELLO'), "
                                     "flush_output(p114_w1), open('" + path_w + "', write, W2), close(W2).");
    mosa_test::check(prep.kind == mosa::StopKind::Success, "p114b: flush W1 + empty W2");
    put_file(path_w, "0123456789");
    const auto done = machine->query("write(p114_w1, '!'), close(p114_w1).");
    mosa_test::check(done.kind == mosa::StopKind::Success, "p114b: write and close W1");
    mosa_test::check(holds(path_w, "HELLO!"),
                     "p114b: W1 must not produce hybrid corruption, got " + slurp(path_w).value_or("<missing>"));
  }
  fresh(path_ap);
  fresh(path_w);
}

// BUG-13（P1-15）。discard_created は自分が新規作成した 0B 通常ファイルが同一実体のまま残っているときだけ削除し、
// 差し替えられた別ファイルや外部追記済みファイルを誤削除しない。
void check_discard_created_never_deletes_swapped_or_nonempty() {
  const auto path_new = tmp_path("bug13_p115_new.bin");
  const auto path_b = tmp_path("bug13_p115_b.bin");
  const std::string data_b(30000, 'Z');
  fresh(path_new);
  put_file(path_b, data_b);
  auto opened1 = mosa::WriteTargetHandle::open(mosa::path_from_utf8(path_new));
  mosa_test::check(opened1.status == mosa::OpenWriteStatus::Ok && opened1.handle.has_value(), "p115a: create new");
  std::error_code ec;
  std::filesystem::rename(mosa::path_from_utf8(path_b), mosa::path_from_utf8(path_new), ec);
  if (!ec && opened1.handle) {
    opened1.handle->discard_created(mosa::path_from_utf8(path_new));
    mosa_test::check(holds(path_new, data_b),
                     "p115a: discard_created must not delete swapped B, got size=" +
                         std::to_string(slurp(path_new).value_or("").size()));
  }
  fresh(path_new);
  auto opened2 = mosa::WriteTargetHandle::open(mosa::path_from_utf8(path_new));
  mosa_test::check(opened2.status == mosa::OpenWriteStatus::Ok && opened2.handle.has_value(), "p115b: create new");
  std::ofstream(mosa::path_from_utf8(path_new), std::ios::binary | std::ios::app) << "EXTERNAL_DATA";
  if (opened2.handle) {
    opened2.handle->discard_created(mosa::path_from_utf8(path_new));
    mosa_test::check(holds(path_new, "EXTERNAL_DATA"),
                     "p115b: discard_created must not delete externally written file, got " +
                         slurp(path_new).value_or("<missing>"));
  }
  fresh(path_new);
  fresh(path_b);
}

// BUG-13（P2-07）。削除後再作成時の rebind_matching が失敗した場合、同僚 append の file_id だけを更新して
// sink の実体 ID と分裂させない。
std::atomic<int> g_p207_probe_calls{0};
std::optional<mosa::IdentityProbeStatus> fail_second_probe() {
  if (g_p207_probe_calls.fetch_add(1, std::memory_order_relaxed) == 1) return mosa::IdentityProbeStatus::Error;
  return std::nullopt;
}

void check_recreate_rebind_failure_keeps_file_id_consistent() {
  const auto path = tmp_path("bug13_p207_rebind.txt");
  put_file(path, "INIT,");
  auto machine = mosa::Machine::create();
  const auto opened = machine->query("open('" + path + "', append, _, [alias(p207_s1)]), "
                                     "open('" + path + "', append, _, [alias(p207_s2)]).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "p207: open S1 and S2");
  fresh(path);
  g_p207_probe_calls.store(0, std::memory_order_relaxed);
  const auto prev = mosa::set_identity_probe_hook(&fail_second_probe);
  const auto saved = machine->query("write(p207_s1, s1), close(p207_s1).");
  mosa::set_identity_probe_hook(prev);
  mosa_test::check(saved.kind == mosa::StopKind::Success, "p207: S1 recreate succeeds");
  const auto& s2 = mosa::engine_impl(*machine).streams.at(4);
  mosa_test::check(s2.sink.has_value() && s2.file_id == s2.sink->identity(),
                   "p207: S2 file_id must stay equal to S2 sink identity on rebind failure");
  (void)machine->query("close(p207_s2, [force(true)]).");
  fresh(path);
}

// BUG-13（P3-03）。append_bytes の削除後再作成が probe 失敗で中断されたとき、
// 差し替えられた別ファイルは誤削除せず、未差し替えの空ファイルだけを掃除する。
std::string g_p303_target;
std::string g_p303_swap_src;
std::atomic<bool> g_p303_swapped{false};

std::optional<mosa::IdentityProbeStatus> fail_recreate_and_swap() {
  if (!g_p303_swap_src.empty()) {
    std::error_code ec;
    std::filesystem::rename(mosa::path_from_utf8(g_p303_swap_src), mosa::path_from_utf8(g_p303_target), ec);
    if (!ec) g_p303_swapped.store(true, std::memory_order_relaxed);
  }
  return mosa::IdentityProbeStatus::Error;
}

void check_recreate_cleanup_checks_identity() {
  const auto path_a = tmp_path("bug13_p303_a.txt");
  const auto path_b = tmp_path("bug13_p303_b.txt");
  const std::string data_b(30000, 'Z');
  // ケース A: 再作成直後の probe 失敗時に別ファイル B へ差し替わっていても B を誤削除しない。
  put_file(path_a, "INIT,");
  put_file(path_b, data_b);
  {
    auto machine = mosa::Machine::create();
    const auto opened = machine->query("open('" + path_a + "', append, _, [alias(p303_a)]).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "p303a: open append");
    fresh(path_a);
    g_p303_target = path_a;
    g_p303_swap_src = path_b;
    g_p303_swapped.store(false, std::memory_order_relaxed);
    const auto prev = mosa::set_identity_probe_hook(&fail_recreate_and_swap);
    const auto res = machine->query("write(p303_a, tail), catch((flush_output(p303_a), fail), error(E, _), true), "
                                    "nonvar(E), E = system_error.");
    mosa::set_identity_probe_hook(prev);
    mosa_test::check(res.kind == mosa::StopKind::Success, "p303a: recreate probe error must raise system_error");
    if (g_p303_swapped.load(std::memory_order_relaxed)) {
      mosa_test::check(holds(path_a, data_b),
                       "p303a: recreate failure must not unlink swapped B, got size=" +
                           std::to_string(slurp(path_a).value_or("").size()));
    }
    (void)machine->query("close(p303_a, [force(true)]).");
  }
  // ケース B: 差し替えが無いときは再作成した空ファイルを掃除してゴミを残さない。
  put_file(path_a, "INIT,");
  {
    auto machine = mosa::Machine::create();
    const auto opened = machine->query("open('" + path_a + "', append, _, [alias(p303_b)]).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "p303b: open append");
    fresh(path_a);
    g_p303_target = path_a;
    g_p303_swap_src.clear();
    const auto prev = mosa::set_identity_probe_hook(&fail_recreate_and_swap);
    const auto res = machine->query("write(p303_b, tail), catch((flush_output(p303_b), fail), error(E, _), true), "
                                    "nonvar(E), E = system_error.");
    mosa::set_identity_probe_hook(prev);
    mosa_test::check(res.kind == mosa::StopKind::Success, "p303b: recreate probe error must raise system_error");
    std::error_code ec;
    mosa_test::check(!std::filesystem::exists(mosa::path_from_utf8(path_a), ec) && !ec,
                     "p303b: failed recreate must remove its own empty file");
    (void)machine->query("close(p303_b, [force(true)]).");
  }
  fresh(path_a);
  fresh(path_b);
}

// L-10: 1 段および 2 段の壊れたシンボリックリンク先を open 失敗・discard_created で掃除し、リンク自体は残す。
void check_broken_symlink_open_cleanup() {
  const auto target = tmp_path("wave7_broken_target.txt");
  const auto link1 = tmp_path("wave7_broken_l1.txt");
  const auto link2 = tmp_path("wave7_broken_l2.txt");
  const auto fs_target = mosa::path_from_utf8(target);
  const auto fs_link1 = mosa::path_from_utf8(link1);
  const auto fs_link2 = mosa::path_from_utf8(link2);
  fresh(target);
  fresh(link1);
  fresh(link2);
  std::error_code ec;
  std::filesystem::create_symlink(fs_target, fs_link2, ec);
  if (ec) return;
  std::filesystem::create_symlink(fs_link2, fs_link1, ec);
  if (ec) {
    fresh(link2);
    return;
  }
  auto machine = mosa::Machine::create();
  {
    ScopedProbeError inject;
    for (const std::string& p : {link2, link1}) {
      const auto rw = machine->query("catch(open('" + p + "', write, _), error(E, _), true), E == system_error.");
      const auto ra = machine->query("catch(open('" + p + "', append, _), error(E, _), true), E == system_error.");
      mosa_test::check(rw.kind == mosa::StopKind::Success && ra.kind == mosa::StopKind::Success,
                       "wave7: probe error aborts broken symlink open");
      mosa_test::check(std::filesystem::symlink_status(fs_target, ec).type() == std::filesystem::file_type::not_found,
                       "wave7: failed broken symlink open removes 0B target");
      mosa_test::check(std::filesystem::is_symlink(std::filesystem::symlink_status(mosa::path_from_utf8(p), ec)),
                       "wave7: failed broken symlink open keeps symlink itself");
    }
  }
  auto opened = mosa::WriteTargetHandle::open(fs_link1);
  mosa_test::check(opened.status == mosa::OpenWriteStatus::Ok && opened.handle.has_value(),
                   "wave7: open broken symlink creates target");
  if (opened.handle) opened.handle->discard_created(fs_link1);
  mosa_test::check(std::filesystem::symlink_status(fs_target, ec).type() == std::filesystem::file_type::not_found &&
                       std::filesystem::is_symlink(std::filesystem::symlink_status(fs_link1, ec)),
                   "wave7: discard_created removes 0B target and keeps symlink");
  auto opened2 = mosa::WriteTargetHandle::open(fs_link1);
  if (opened2.handle) {
    std::ofstream(fs_target, std::ios::binary | std::ios::app) << "KEEP";
    opened2.handle->discard_created(fs_link1);
    mosa_test::check(holds(target, "KEEP"), "wave7: discard_created keeps externally written symlink target");
  }
  fresh(target);
  fresh(link1);
  fresh(link2);
}

// H-6-1: 元の実体削除後にパスが壊れた・循環シンボリックリンクへ差し替わった場合、append 再作成でリンク先を作らず失敗する。
void check_append_refuses_broken_symlink_recreate() {
  const auto path_a = tmp_path("wave7_h61_a.txt");
  const auto target = tmp_path("wave7_h61_missing.txt");
  const auto fs_a = mosa::path_from_utf8(path_a);
  const auto fs_target = mosa::path_from_utf8(target);
  for (const auto& dest : {fs_target, fs_a}) {
    put_file(path_a, "INIT,");
    fresh(target);
    auto machine = mosa::Machine::create();
    const auto opened = machine->query("open('" + path_a + "', append, _, [alias(h61_ap)]).");
    mosa_test::check(opened.kind == mosa::StopKind::Success, "h61: open append");
    fresh(path_a);
    std::error_code ec;
    std::filesystem::create_symlink(dest, fs_a, ec);
    if (!ec) {
      const auto res = machine->query("write(h61_ap, tail), catch((flush_output(h61_ap), fail), error(E, _), true), "
                                      "nonvar(E), E = system_error.");
      mosa_test::check(res.kind == mosa::StopKind::Success, "h61: flush raises system_error on broken/cyclic symlink");
      mosa_test::check(std::filesystem::symlink_status(fs_target, ec).type() == std::filesystem::file_type::not_found,
                       "h61: broken symlink target is never created");
      mosa_test::check(std::filesystem::is_symlink(std::filesystem::symlink_status(fs_a, ec)),
                       "h61: broken symlink stays intact");
      (void)machine->query("close(h61_ap, [force(true)]).");
    }
    fresh(path_a);
    fresh(target);
  }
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
  check_append_overwrite_swap_keeps_b();
  check_pure_append_swap_keeps_b();
  check_write_rename_then_mkdir_keeps_old();
  check_readonly_append_refused_at_open();
  check_read_io_error_raises_system_error();
  check_deleted_append_recreate_syncs_peer();
  check_failed_new_open_leaves_no_file();
  check_empty_write_open_settles_peers();
  check_discard_created_never_deletes_swapped_or_nonempty();
  check_recreate_rebind_failure_keeps_file_id_consistent();
  check_recreate_cleanup_checks_identity();
  check_broken_symlink_open_cleanup();
  check_append_refuses_broken_symlink_recreate();
  return mosa_test::failures();
}
