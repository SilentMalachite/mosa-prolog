// レビュー M-44。mosac build と --runtime-source は <hash>/w-*/ で作り、publish_dir で <hash>/current にその名を置く。
// 同時に流す確かめ（tests/mosac/build_parallel_test.cmake）は空のキャッシュから始まり、初めて置く道しか通らないので、
// current が既にある道と同時に置く道をここで確かめる: 当たりを指す current は替えずに自分の work を消す、当たりを
// 指さない current（.. や区切り、記号リンク、ディレクトリ、消された物）は外れで、自分の work のほかは消さない、
// 同時に置くと 1 つだけが置き、ほかは負けて消える、前のビルドの残りは失敗の印か古さで消え、作りかけは残る。
#include "harness.hpp"

#include "codegen/build.hpp"
#include "mosa/path_text.hpp"

#include <filesystem>
#include <fstream>
#include <chrono>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include <system_error>

namespace {

namespace fs = std::filesystem;

void write_file(const fs::path& path, const std::string& text) {
  std::ofstream out{path, std::ios::binary};
  out << text;
}

std::string read_file(const fs::path& path) {
  std::ifstream in{path, std::ios::binary};
  return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

// 当たりは done があるディレクトリ（build_finished の実行ファイルと key.txt の代わり）。記号リンクは辿らない。
bool finished(const fs::path& dir) {
  std::error_code error;
  return fs::symlink_status(dir / "done", error).type() == fs::file_type::regular;
}

// entry の中に作業用のディレクトリを作り、mark を書く。done は当たりのときだけ置く。
fs::path make_work(const fs::path& entry, const std::string& mark, bool done) {
  std::error_code error;
  const auto work = mosa::codegen::private_dir(entry, error);
  mosa_test::check(work.has_value() && !error, "private_dir makes a directory");
  if (!work) return {};
  const std::string name = work->filename().string();
  mosa_test::check(work->parent_path() == entry && name.size() == 10 && name.starts_with("w-"),
                   "private_dir names it <entry>/w-<8 hex digits>");
  write_file(*work / "mark", mark);
  if (done) write_file(*work / "done", "");
  return *work;
}

std::string current_mark(const fs::path& entry) {
  const auto dir = mosa::codegen::current_dir(entry);
  return dir ? read_file(*dir / "mark") : std::string{"<none>"};
}

// entry に残るのは current と、名を挙げた作業用のディレクトリだけ（current.tmp-* は残らない）。
void expect_entries(const fs::path& entry, std::size_t dirs, const std::string& label) {
  std::error_code error;
  std::size_t found = 0;
  bool stray = false;
  for (const fs::directory_entry& item : fs::directory_iterator{entry, error}) {
    const std::string name = item.path().filename().string();
    if (name.starts_with("w-")) {
      ++found;
    } else if (name != "current") {
      stray = true;
    }
  }
  mosa_test::check(!error && found == dirs && !stray, label + ": the entry holds current and the expected w-* only");
}

std::optional<fs::path> publish(const fs::path& entry, const fs::path& work) {
  std::error_code error;
  return mosa::codegen::publish_dir(entry, work, finished, error);
}

void first_and_later(const fs::path& entry) {
  const fs::path first = make_work(entry, "first", true);
  mosa_test::check(publish(entry, first) == first, "first: a finished work is published");
  mosa_test::check(current_mark(entry) == "first", "first: current names it");
  const fs::path second = make_work(entry, "second", true);
  mosa_test::check(publish(entry, second) == first, "later: the earlier finished entry is returned");
  mosa_test::check(!fs::exists(second), "later: the losing work is removed");
  mosa_test::check(current_mark(entry) == "first", "later: current is not replaced");
  expect_entries(entry, 1, "later");
}

// private_dir は、current が指さない w-* のうち失敗の印がある物と 1 日より古い物を消し、current の指す物（古くても）と
// 新しい作りかけ（同時に走っているビルド）は残す。当たりのときに呼ぶ sweep_stale は、1 日より古い current.tmp-* も消す。
void sweep(const fs::path& entry) {
  const auto two_days_ago = fs::file_time_type::clock::now() - std::chrono::hours{48};
  const fs::path good = make_work(entry, "good", true);
  static_cast<void>(publish(entry, good));
  fs::last_write_time(good, two_days_ago);
  const fs::path failed = make_work(entry, "failed", false);
  mosa::codegen::mark_failed(failed);
  const fs::path old = make_work(entry, "old", false);
  fs::last_write_time(old, two_days_ago);
  const fs::path live = make_work(entry, "live", false);
  const fs::path fresh = make_work(entry, "fresh", false);
  mosa_test::check(!fs::exists(failed), "sweep: a failed build's directory is removed");
  mosa_test::check(!fs::exists(old), "sweep: a directory older than a day is removed");
  mosa_test::check(fs::exists(live / "mark") && fs::exists(fresh / "mark"), "sweep: a build in progress is kept");
  mosa_test::check(current_mark(entry) == "good" && fs::exists(good / "mark"), "sweep: the published entry is kept");
  const fs::path stale_temp = entry / "current.tmp-0000aaaa";
  const fs::path new_temp = entry / "current.tmp-0000bbbb";
  write_file(stale_temp, "w-00000000");
  write_file(new_temp, "w-00000000");
  fs::last_write_time(stale_temp, two_days_ago);
  const fs::path killed = make_work(entry, "killed", false);
  fs::last_write_time(killed, two_days_ago);
  mosa::codegen::sweep_stale(entry);
  mosa_test::check(!fs::exists(stale_temp) && fs::exists(new_temp), "sweep: only an old current.tmp-* is removed");
  mosa_test::check(!fs::exists(killed) && current_mark(entry) == "good", "sweep on a hit: an old build is removed");
}

// 同じ entry へ 4 つのビルドが同時に置く。どれも同じ 1 つを返し、current はそれを指し、負けた 3 つは消える。
void concurrent(const fs::path& root) {
  for (int round = 0; round < 50; ++round) {
    const fs::path entry = root / ("round" + std::to_string(round));
    std::vector<fs::path> works;
    for (int index = 0; index < 4; ++index) works.push_back(make_work(entry, "w" + std::to_string(index), true));
    std::vector<std::optional<fs::path>> results(works.size());
    std::vector<std::thread> threads;
    for (std::size_t index = 0; index < works.size(); ++index) {
      threads.emplace_back([&, index] { results[index] = publish(entry, works[index]); });
    }
    for (std::thread& thread : threads) thread.join();
    const auto winner = mosa::codegen::current_dir(entry);
    bool same = winner.has_value();
    for (const auto& result : results) same = same && result == winner;
    mosa_test::check(same, "concurrent: every build gets the one published entry");
    expect_entries(entry, 1, "concurrent");
  }
}

// 当たりを指さない current は外れ。置き換えて自分の work を指し、指していた物も置き場所の外も消さない。
void invalid_current(const fs::path& root, const std::string& text, const std::string& label) {
  const fs::path entry = root / label;
  const fs::path outside = root / (label + "-outside");
  fs::create_directories(outside);
  write_file(outside / "mark", "outside");
  fs::create_directories(entry);
  write_file(outside / "done", "");
  write_file(entry / "current", text);
  mosa_test::check(!mosa::codegen::current_dir(entry), label + ": an invalid current is a miss");
  const fs::path work = make_work(entry, "ours", true);
  mosa_test::check(publish(entry, work) == work, label + ": an invalid current is replaced");
  mosa_test::check(current_mark(entry) == "ours", label + ": current names the new work");
  mosa_test::check(read_file(outside / "mark") == "outside", label + ": nothing outside the entry is removed");
}

// current がディレクトリなら外れ。名前替えでは置けないので消してから置く。
void invalid_dir_current(const fs::path& root) {
  const fs::path entry = root / "dir_current";
  fs::create_directories(entry / "current");
  write_file(entry / "current" / "junk", "");
  const fs::path work = make_work(entry, "ours", true);
  mosa_test::check(publish(entry, work) == work, "dir current: a directory current is replaced");
  mosa_test::check(current_mark(entry) == "ours", "dir current: current names the new work");
}

// 置き場所が記号リンクかファイルなら、private_dir はそれだけを消して作り直し、リンクの先は残す。
void invalid_entry(const fs::path& root) {
  const fs::path file_entry = root / "file_entry";
  write_file(file_entry, "not a directory");
  static_cast<void>(make_work(file_entry, "ours", true));
  mosa_test::check(fs::is_directory(fs::symlink_status(file_entry)), "file entry: replaced by a directory");
  const fs::path target = root / "entry_target";
  fs::create_directories(target);
  write_file(target / "mark", "target");
  const fs::path link_entry = root / "link_entry";
  std::error_code error;
  fs::create_directory_symlink(target, link_entry, error);
  if (error) return;
  static_cast<void>(make_work(link_entry, "ours", true));
  mosa_test::check(!fs::is_symlink(fs::symlink_status(link_entry)), "link entry: the link is replaced by a directory");
  mosa_test::check(read_file(target / "mark") == "target" && std::distance(fs::directory_iterator{target}, {}) == 1,
                   "link entry: nothing is written into the link's target");
}

// current が記号リンクなら外れ。名前替えはリンクそのものを替え、リンクの先は残す。リンクを作れない所では飛ばす。
void symlink_current(const fs::path& root) {
  const fs::path entry = root / "link";
  fs::create_directories(entry);
  const fs::path decoy = make_work(entry, "decoy", true);
  write_file(root / "pointer", decoy.filename().string());
  std::error_code error;
  fs::create_symlink(root / "pointer", entry / "current", error);
  if (error) return;
  mosa_test::check(!mosa::codegen::current_dir(entry), "symlink: a symlinked current is a miss");
  const fs::path work = make_work(entry, "ours", true);
  mosa_test::check(publish(entry, work) == work, "symlink: the link is replaced");
  mosa_test::check(!fs::is_symlink(fs::symlink_status(entry / "current")) && current_mark(entry) == "ours",
                   "symlink: current is a plain file naming the new work");
  mosa_test::check(read_file(root / "pointer") == decoy.filename().string(), "symlink: the link's target is kept");
}

// BUG-14A。ELF / Mach-O 4 種 / Universal / 有効 PE / 空ファイルは許可し、MZ テキストやスクリプト・Prolog 原文は拒否する。
void executable_magic_and_output_guards(const fs::path& root) {
  fs::create_directories(root);
  mosa_test::check(mosa::codegen::has_executable_magic_or_empty(root / "missing"), "missing file is allowed");
  write_file(root / "empty", "");
  mosa_test::check(mosa::codegen::has_executable_magic_or_empty(root / "empty"), "empty file is allowed");
  std::string pe64(68, '\0');
  pe64[0] = 'M';
  pe64[1] = 'Z';
  pe64[0x3C] = 64;
  pe64[64] = 'P';
  pe64[65] = 'E';
  const std::vector<std::pair<std::string, std::string>> magics{
      {"elf", std::string("\x7f""ELF", 4)},
      {"macho32_be", std::string("\xfe\xed\xfa\xce", 4)},
      {"macho64_be", std::string("\xfe\xed\xfa\xcf", 4)},
      {"macho32_le", std::string("\xce\xfa\xed\xfe", 4)},
      {"macho64_le", std::string("\xcf\xfa\xed\xfe", 4)},
      {"fat_be", std::string("\xca\xfe\xba\xbe", 4)},
      {"pe64", pe64},
  };
  for (const auto& [name, bytes] : magics) {
    const fs::path file = root / name;
    write_file(file, bytes);
    mosa_test::check(mosa::codegen::has_executable_magic_or_empty(file), name + ": native executable magic allowed");
    mosa_test::check(mosa::codegen::check_build_output(file, {}), name + ": implicit rebuild allowed");
  }
  write_file(root / "short_mz", "MZ");
  write_file(root / "mz_text", "MZ_CONFIG=1\n" + std::string(80, 'a') + "\n");
  write_file(root / "script", "#!/bin/sh\necho hi\n");
  write_file(root / "plain", "p(1).\n");
  write_file(root / "other.pl", "q(2).\n");
  mosa_test::check(!mosa::codegen::has_executable_magic_or_empty(root / "short_mz"), "2B MZ is rejected");
  mosa_test::check(!mosa::codegen::has_executable_magic_or_empty(root / "mz_text"), "64B+ ASCII MZ text is rejected");
  mosa_test::check(!mosa::codegen::check_build_output(root / "script", {}), "implicit script is rejected");
  mosa_test::check(!mosa::codegen::check_build_output(root / "script", {}), "direct shebang script is rejected");
  mosa_test::check(!mosa::codegen::check_build_output(root / "plain", {}), "implicit text is rejected");
  mosa_test::check(!mosa::codegen::check_build_output(root / "plain", {}),
                   "direct non-executable file is rejected");
  mosa_test::check(!mosa::codegen::check_build_output(root / "other.pl", {}), ".pl file is rejected");
  const std::vector<std::string> sources{mosa::utf8_from_path(root / "elf")};
  mosa_test::check(!mosa::codegen::check_build_output(root / "elf", sources),
                   "source file is always refused even with executable magic");
}

// H-6-2 案 A。記号リンク経由も直接指定と同じ基準で保護し、多段リンク・循環リンク・直接渡されたリンクを検査する。
void symlink_output_guards(const fs::path& root) {
  const fs::path plain = root / "plain";
  const fs::path script = root / "script";
  const fs::path empty = root / "empty";
  const fs::path elf = root / "elf";
  const fs::path cargo = root / "Cargo.toml";
  const fs::path dotenv = root / ".env";
  write_file(cargo, "[package]\nname = \"keep\"\n");
  write_file(dotenv, "SECRET=1\n");
  std::error_code sym_err;
  fs::create_symlink(plain, root / "link_plain", sym_err);
  if (sym_err) return;  // 記号リンクを作れない環境では見ない。
  mosa_test::check(!mosa::codegen::check_build_output(root / "link_plain", {}),
                   "symlink to plain non-executable target is refused");
  fs::create_symlink(script, root / "link_script", sym_err);
  mosa_test::check(!sym_err && !mosa::codegen::check_build_output(root / "link_script", {}),
                   "symlink to shebang script is refused");
  fs::create_symlink(cargo, root / "cargo_hop2", sym_err);
  fs::create_symlink(root / "cargo_hop2", root / "cargo_hop1", sym_err);
  mosa_test::check(!sym_err && mosa::codegen::install_place(root / "cargo_hop1") == fs::canonical(cargo),
                   "install_place resolves two-hop symlink to Cargo.toml");
  mosa_test::check(!mosa::codegen::check_build_output(cargo, {}) &&
                       !mosa::codegen::check_build_output(root / "cargo_hop2", {}) &&
                       !mosa::codegen::check_build_output(root / "cargo_hop1", {}),
                   "Cargo.toml and 1/2-hop symlinks to it are refused");
  fs::create_symlink(dotenv, root / "env_hop2", sym_err);
  fs::create_symlink(root / "env_hop2", root / "env_hop1", sym_err);
  mosa_test::check(!sym_err && !mosa::codegen::check_build_output(root / "env_hop2", {}) &&
                       !mosa::codegen::check_build_output(root / "env_hop1", {}),
                   "1/2-hop symlinks to .env are refused");
  fs::create_symlink(empty, root / "link_empty", sym_err);
  fs::create_symlink(elf, root / "link_elf", sym_err);
  fs::create_symlink(root / "missing_target", root / "link_missing", sym_err);
  mosa_test::check(!sym_err && mosa::codegen::check_build_output(root / "link_empty", {}) &&
                       mosa::codegen::check_build_output(root / "link_elf", {}),
                   "symlinks to empty and ELF files remain allowed");
  mosa_test::check(!mosa::codegen::has_executable_magic_or_empty(root / "link_empty") &&
                       !mosa::codegen::has_executable_magic_or_empty(root / "link_elf") &&
                       !mosa::codegen::has_executable_magic_or_empty(root / "link_missing"),
                   "has_executable_magic_or_empty rejects symlinks directly");
}

// H-6-2 案 A。壊れた 2 段相対リンクのディレクトリ横断解決と、循環リンクのホップ上限拒否を検査する。
void symlink_chain_and_loop_guards(const fs::path& root) {
  std::error_code sym_err;
  const fs::path sub1 = root / "sub1";
  const fs::path sub2 = root / "sub2";
  fs::create_directories(sub1);
  fs::create_directories(sub2);
  fs::create_symlink("missing_out", sub2 / "d2", sym_err);
  if (sym_err) return;  // 記号リンクを作れない環境では見ない。
  fs::create_symlink(fs::path{".."} / "sub2" / "d2", sub1 / "d1", sym_err);
  const fs::path resolved = mosa::codegen::install_place(sub1 / "d1");
  mosa_test::check(!sym_err && resolved == fs::canonical(sub2) / "missing_out" &&
                       !fs::is_symlink(fs::symlink_status(resolved, sym_err)),
                   "two-hop broken relative symlink resolves across directories");
  mosa_test::check(mosa::codegen::check_build_output(sub1 / "d1", {}),
                   "two-hop broken relative symlink to new file is allowed");
  fs::create_symlink("loop_b", root / "loop_a", sym_err);
  fs::create_symlink("loop_a", root / "loop_b", sym_err);
  const fs::path loop_place = mosa::codegen::install_place(root / "loop_a");
  std::error_code loop_err;
  mosa_test::check(!sym_err && fs::is_symlink(fs::symlink_status(loop_place, loop_err)) &&
                       !mosa::codegen::has_executable_magic_or_empty(loop_place) &&
                       !mosa::codegen::check_build_output(root / "loop_a", {}),
                   "symlink loop stops at hop limit and is refused");
}

// 権限エラー等で symlink_status が file_type::none（status_known が偽）のときは安全側（拒否）へ倒す。
void unreadable_status_guards(const fs::path& root) {
  const fs::path locked = root / "locked";
  fs::create_directories(locked);
  write_file(locked / "existing.cpp", "int keep() { return 0; }\n");
  std::error_code error;
  fs::permissions(locked, fs::perms::none, fs::perm_options::replace, error);
  if (!error) {
    std::error_code probe_err;
    const auto st = fs::symlink_status(locked / "existing.cpp", probe_err);
    if (!fs::status_known(st)) {
      mosa_test::check(!mosa::codegen::can_emit_target(locked / "existing.cpp", "existing.cpp", {}),
                       "emit refuses when symlink_status is unknown");
      mosa_test::check(!mosa::codegen::has_executable_magic_or_empty(locked / "existing.cpp"),
                       "executable magic check refuses when symlink_status is unknown");
    }
    std::error_code restore_err;
    fs::permissions(locked, fs::perms::owner_all, fs::perm_options::replace, restore_err);
  }
}

// BUG-14B。emit 対象は未存在または対応マーカー付きの生成物のみ許可し、手書き・壊れた記号リンク・原文・種別不一致を拒否する。
void emit_target_guards(const fs::path& root) {
  fs::create_directories(root);
  mosa_test::check(mosa::codegen::can_emit_target(root / "new.cpp", "new.cpp", {}), "new file can be emitted");
  write_file(root / "CMakeLists.txt", "# mosac が出した\ncmake_minimum_required(VERSION 3.25)\n");
  write_file(root / "u0.cpp", "// mosac が単位 a.pl のモジュール user から出した\n");
  write_file(root / "u0.hpp", "// mosac が単位 a.pl のモジュール user から出した\n#pragma once\n");
  write_file(root / "hand.cpp", "int main() {}\n");
  write_file(root / "wrong_cmake", "// mosac wrong prefix for cmake\n");
  mosa_test::check(mosa::codegen::can_emit_target(root / "CMakeLists.txt", "CMakeLists.txt", {}),
                   "generated CMakeLists.txt allowed");
  mosa_test::check(mosa::codegen::can_emit_target(root / "u0.cpp", "u0.cpp", {}), "generated .cpp allowed");
  mosa_test::check(mosa::codegen::can_emit_target(root / "u0.hpp", "u0.hpp", {}), "generated .hpp allowed");
  mosa_test::check(!mosa::codegen::can_emit_target(root / "hand.cpp", "hand.cpp", {}), "hand-written .cpp refused");
  mosa_test::check(!mosa::codegen::can_emit_target(root / "wrong_cmake", "CMakeLists.txt", {}),
                   "CMakeLists.txt with // mosac prefix refused");
  const std::vector<std::string> sources{mosa::utf8_from_path(root / "u0.cpp")};
  mosa_test::check(!mosa::codegen::can_emit_target(root / "u0.cpp", "u0.cpp", sources), "source file refused in emit");
  std::error_code error;
  fs::create_symlink(root / "does_not_exist", root / "broken.cpp", error);
  if (!error) {
    mosa_test::check(!mosa::codegen::can_emit_target(root / "broken.cpp", "broken.cpp", {}),
                     "broken symlink refused in emit");
  }
}

}  // namespace

int main() {
  const fs::path root = fs::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "cache_place";
  fs::remove_all(root);
  fs::create_directories(root);
  first_and_later(root / "later");
  sweep(root / "sweep");
  concurrent(root / "concurrent");
  invalid_dir_current(root);
  invalid_entry(root);
  invalid_current(root, "", "empty");
  invalid_current(root, "../empty-outside", "parent");
  invalid_current(root, "w-0000000/", "separator");
  invalid_current(root, "w-zzzzzzzz", "not_hex");
  invalid_current(root, "w-0000aaaa", "missing");
  symlink_current(root);
  executable_magic_and_output_guards(root / "guards");
  symlink_output_guards(root / "guards");
  symlink_chain_and_loop_guards(root / "guards");
  unreadable_status_guards(root / "unreadable");
  emit_target_guards(root / "emit_guards");
  fs::remove_all(root);
  return mosa_test::failures();
}
