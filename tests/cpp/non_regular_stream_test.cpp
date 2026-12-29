// H-2・M-13: 非通常ファイル（/dev/null・NUL）の sink 保持・差分書出・予算回収と、書込専用通常ファイルの回収抑止を検証する。
#include "harness.hpp"
#include "machine/internal.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"

#include <filesystem>
#include <fstream>
#include <string>

namespace {

constexpr const char* kNullDevice = MOSA_NULL_DEVICE;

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

struct FileCleanup {
  std::filesystem::path path;
  ~FileCleanup() {
    std::error_code ec;
    std::filesystem::permissions(path, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec);
    std::filesystem::remove(path, ec);
  }
};

void check_null_device_sink_and_reclaim() {
  const std::string dev = prolog_path(mosa::path_from_utf8(kNullDevice));
  auto machine = mosa::Machine::create(16384);  // 128 KiB 予算
  const auto opened = machine->query("open(" + dev + ", write, _, [alias(null_w)]).");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "h2: open null device for write");
  const auto& st = mosa::engine_impl(*machine).streams.at(3);
  mosa_test::check(st.sink.has_value() && !st.file_id.has_value() && !st.sink->can_read_prefix(),
                   "h2: null device keeps sink without file_id or read_prefix");

  const std::string chunk(40960, 'n');
  bool limited = false;
  try {
    for (int i = 0; i < 8; ++i) {
      const auto wrote = machine->query("write(null_w, '" + chunk + "'), flush_output(null_w).");
      mosa_test::check(wrote.kind == mosa::StopKind::Success, "h2: null device flush round " + std::to_string(i));
    }
  } catch (const mosa::ResourceLimit&) {
    limited = true;
  }
  mosa_test::check(!limited, "h2: 320 KB to null device stays within 128 KiB budget");
  mosa_test::check(mosa::engine_impl(*machine).streams.at(3).disk_base > 0,
                   "h2: null device flushed prefix was reclaimed");
  mosa_test::check(machine->query("close(null_w).").kind == mosa::StopKind::Success, "h2: close null device");
}

void check_null_device_dual_and_bom() {
  const std::string dev = prolog_path(mosa::path_from_utf8(kNullDevice));
  auto machine = mosa::Machine::create(16384);
  const auto opened = machine->query(
      "open(" + dev + ", write, _, [alias(n1)]), open(" + dev + ", write, _, [alias(n2), bom(true)]), "
      "write(n1, 'first'), write(n2, 'second').");
  mosa_test::check(opened.kind == mosa::StopKind::Success, "h2: open two null device streams");
  auto& impl = mosa::engine_impl(*machine);
  mosa_test::check(machine->query("flush_output(n1).").kind == mosa::StopKind::Success, "h2: flush n1");
  mosa_test::check(impl.streams.at(4).unsaved && impl.streams.at(4).bytes == std::string{"\xEF\xBB\xBF"} + "second",
                   "h2: flushing n1 does not settle n2");
  mosa_test::check(machine->query("flush_output(n2), close(n1), close(n2).").kind == mosa::StopKind::Success,
                   "h2: flush n2 with bom and close both");
}

void check_null_device_reposition() {
  const std::string dev = prolog_path(mosa::path_from_utf8(kNullDevice));
  auto machine = mosa::Machine::create(16384);
  const auto w_default = machine->query(
      "open(" + dev + ", write, W), stream_property(W, reposition(false)), "
      "\\+ stream_property(W, position(_)), "
      "catch(set_stream_position(W, stream_position(0, 1, 1)), error(E, _), true), "
      "E == permission_error(reposition, stream, W), close(W).");
  mosa_test::check(w_default.kind == mosa::StopKind::Success, "h2: null device write defaults to reposition(false)");
  const auto w_true = machine->query(
      "catch(open(" + dev + ", write, _, [reposition(true)]), error(E, _), true), "
      "E == permission_error(open, source_sink, " + dev + ").");
  mosa_test::check(w_true.kind == mosa::StopKind::Success, "h2: null device write rejects explicit reposition(true)");
  const auto w_false = machine->query(
      "open(" + dev + ", write, W, [reposition(false)]), stream_property(W, reposition(false)), close(W).");
  mosa_test::check(w_false.kind == mosa::StopKind::Success, "h2: null device write accepts reposition(false)");
  const auto r_default = machine->query(
      "open(" + dev + ", read, R), stream_property(R, reposition(false)), close(R).");
  mosa_test::check(r_default.kind == mosa::StopKind::Success, "h2: null device read defaults to reposition(false)");
  const auto r_true = machine->query(
      "catch(open(" + dev + ", read, _, [reposition(true)]), error(E, _), true), "
      "E == permission_error(open, source_sink, " + dev + ").");
  mosa_test::check(r_true.kind == mosa::StopKind::Success, "h2: null device read rejects explicit reposition(true)");
}

void check_write_only_regular_skips_reclaim(const std::filesystem::path& path,
                                            const std::filesystem::path& peer_path) {
  FileCleanup guard_target{path};
  FileCleanup guard_peer{peer_path};
  std::error_code ec;
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "seed";
  }
  std::filesystem::permissions(path, std::filesystem::perms::owner_write, std::filesystem::perm_options::replace, ec);
  if (ec) return;
  // root 等で読めてしまう環境では書込専用フォールバックが起きないためスキップする。
  {
    std::ifstream probe(path, std::ios::binary);
    if (probe.is_open()) return;
  }

  auto machine = mosa::Machine::create(16384);
  const std::string p = prolog_path(path);
  const std::string peer = prolog_path(peer_path);
  const std::string block(40960, 'w');
  const auto prep = machine->query("open(" + p + ", write, _, [alias(wo_w), reposition(true)]), "
                                   "write(wo_w, '" + block + "'), flush_output(wo_w).");
  mosa_test::check(prep.kind == mosa::StopKind::Success, "m13: open and flush write-only regular file");
  const auto& st = mosa::engine_impl(*machine).streams.at(3);
  mosa_test::check(st.sink.has_value() && st.sink->identity().has_value() && !st.sink->can_read_prefix(),
                   "m13: write-only regular file has identity and can_read_prefix == false");
  // 別ストリームで予算を圧迫して回収を促す。書込専用ストリームは回収されてはいけない。
  try {
    (void)machine->query("open(" + peer + ", write, P), tab(P, 100000), close(P).");
  } catch (const mosa::ResourceLimit&) {
  }
  mosa_test::check(mosa::engine_impl(*machine).streams.at(3).disk_base == 0,
                   "m13: write-only regular file suppresses prefix reclaim");
  const auto done = machine->query("set_stream_position(wo_w, stream_position(0, 1, 1)), write(wo_w, 'Z'), close(wo_w).");
  mosa_test::check(done.kind == mosa::StopKind::Success, "m13: reposition and overwrite succeed without EBADF");

  std::filesystem::permissions(path, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec);
  std::ifstream in(path, std::ios::binary);
  const std::string got{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
  std::string expect = block;
  expect[0] = 'Z';
  mosa_test::check(got == expect, "m13: write-only file contents match exactly");
}

}  // namespace

int main() {
  const std::filesystem::path dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp";
  std::filesystem::create_directories(dir);
  check_null_device_sink_and_reclaim();
  check_null_device_dual_and_bom();
  check_null_device_reposition();
  check_write_only_regular_skips_reclaim(dir / "m13_write_only.txt", dir / "m13_peer.txt");
  return mosa_test::failures();
}
