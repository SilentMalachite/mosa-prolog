#pragma once

// mosac build と mosac run（SPEC 第6節「build and run pipeline」、計画 Task 9）。build.cpp が翻訳、コンパイル、リンクを
// 組み、cache.cpp が .mosac-cache/<hash>/ の鍵と置き場所（各ビルドの w-*/ と、当たりを指す current）を受け持つ。
// 実行時ライブラリの場所は runtime_layout.cpp（計画 Task 10）。文面は lib/messages_*.pl の鍵（ADR 0007）。
// テスト: tests/mosac/build_test.cmake（CTest の mosac_build_hello など 6 件と、その _direct の 6 件）、
// tests/mosac/standalone_test.cmake、tests/mosac/installed_layout_test.cmake、tests/mosac/build_parallel_test.cmake、
// tests/cpp/cache_place_test.cpp

#include "codegen.hpp"

#include "mosa/heap.hpp"
#include "mosa/toolchain.hpp"

#include "../core/fnv.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace mosa::codegen {

struct BuildRequest {
  std::string source;                            // コマンド行に書いた .pl のパス
  std::optional<std::string> cxx;                // --cxx
  std::optional<std::filesystem::path> output;   // build の出力先（翻訳直後・コンパイル前の衝突検査用。BUG-14）
  bool explicit_output = false;                  // -o が明示されたか
  bool debug = false;                            // -O0 -g と節の追跡
  bool verbose = false;                          // 起こす命令と、失敗したコンパイラの生の出力を出す
  bool clean = false;                            // 作る前に .mosac-cache を消す
  bool interactive = false;                      // --interactive。読み込んだあと mosa と同じ REPL を起こす実行ファイルにする
  bool runtime_source = false;                   // --runtime-source。同梱の源から libmosa を作って使う（ABI が合わないとき）
  std::size_t heap_limit = kDefaultHeapMax;      // 翻訳用 Machine のヒープ上限（語）
};

// code が 0 なら exe（.mosac-cache/<hash>/ の中）が使える。ほかは mosac の終了コードで、診断は出し終えている。
struct Built {
  int code = 1;
  std::filesystem::path exe;
  std::vector<std::string> source_files;
};

[[nodiscard]] Built build_cached(const BuildRequest& request);

// 実行時ライブラリの場所（計画 Task 10）。root に libmosa（library）、include/、翻訳済みの lib/*.pl の単位 pl/（units_dir）
// がある。runtime_layout.cpp がビルド木の形（mosac の隣）、インストールの形（<prefix>/lib/mosa/<OS>-<arch>-<compiler>/）、
// --runtime-source が同梱の源から作った物（.mosac-cache/runtime/<hash>/w-*/prefix/）の順に見る。
struct RuntimeLayout {
  std::filesystem::path root;
  std::filesystem::path include_dir;
  std::filesystem::path library;
  std::filesystem::path units_dir;
};
// 鍵の前の 2 つ <OS>-<arch>（macos-arm64、linux-x86_64、windows-x86_64）。mosac dist の書庫の名前にも使う（ADR 0023）。
[[nodiscard]] std::string host_os_arch();
// 置き場所の鍵 <OS>-<arch>-<compiler>。compiler は clang、gcc、msvc のどれか（版は入れない）。
[[nodiscard]] std::string runtime_abi(const Toolchain& toolchain);
// 見つからなければ診断を出して nullopt（環境の問題。SPEC 第6節のエラーの扱い）。
[[nodiscard]] std::optional<RuntimeLayout> runtime_layout(const BuildRequest& request, const Toolchain& toolchain);
// 指定 root の実行時ライブラリ配置を検査する。allow_clang_msvc_lib が真なら Windows の GNU clang++ 向けに mosa.lib も許す。
[[nodiscard]] std::optional<RuntimeLayout> runtime_layout_at(const std::filesystem::path& root,
                                                             const Toolchain& toolchain, HostOs os,
                                                             bool allow_clang_msvc_lib = false);
// toolchain.env から PATH 一覧を引く。env が空なら fallback を使う。
[[nodiscard]] std::vector<std::filesystem::path> toolchain_search_path(
    const Toolchain& toolchain, std::span<const std::filesystem::path> fallback, HostOs os);
// 翻訳済みのライブラリ name の静的ライブラリ pl/libmosa_pl_<name>.a（MSVC は mosa_pl_<name>.lib）。
[[nodiscard]] std::filesystem::path unit_archive(const Toolchain& toolchain, const RuntimeLayout& layout,
                                                 std::string_view name);
// 直接ビルドと CMake 構成の旗（単体テストで clang-cl などの CLI 切替を確かめるため公開する）。
[[nodiscard]] std::vector<std::string> direct_compile_args(const Toolchain& toolchain, const RuntimeLayout& runtime,
                                                           const std::filesystem::path& source,
                                                           const std::filesystem::path& object, bool debug);
[[nodiscard]] std::vector<std::string> direct_link_args(const Toolchain& toolchain, const RuntimeLayout& runtime,
                                                        std::span<const std::filesystem::path> objects,
                                                        std::span<const std::string> libraries,
                                                        const std::filesystem::path& exe, bool debug,
                                                        HostOs os = host_os());
[[nodiscard]] std::vector<std::string> cmake_defines(const Toolchain& toolchain, const RuntimeLayout& runtime,
                                                     bool debug, HostOs os = host_os());

// `cmake version 3.31.2` の版が 3.25 以上か。
[[nodiscard]] bool cmake_new_enough(std::string_view line);
// NMake の道に渡せるパスか（Windows の MSVC だけが問う）。
[[nodiscard]] bool nmake_safe_path(std::string_view utf8);
// 実行ファイルの拡張子（Windows は .exe）と、-o の名前に付けるかどうか。
[[nodiscard]] std::string exe_suffix();
[[nodiscard]] std::filesystem::path with_exe_suffix(const std::filesystem::path& path);

[[nodiscard]] std::string mosac_message(std::string_view key, std::vector<std::string> args = {});
// 書けなかった理由で鍵を選ぶ。ディスクの空きと権限は環境の問題として手順を出す（SPEC 第6節のエラーの扱い）。
void report_write_error(const std::filesystem::path& path, std::error_code error);
// コンパイラが見つからないとき。名指しのものが無ければその旨、名指しが無ければ OS ごとの導入手順。
void report_missing_toolchain(const ToolchainQuery& query);

// 以下は cache.cpp。
// 鍵の FNV-1a（kFnvBasis と fnv1a）は節の指紋と同じ ../core/fnv.hpp。
[[nodiscard]] std::string hex16(std::uint64_t value);
// ファイルの中身の FNV-1a。読めなければ nullopt。
[[nodiscard]] std::optional<std::uint64_t> file_digest(const std::filesystem::path& path);
// ディレクトリの下の全ファイル（隠しファイルを除く）の相対名と中身の FNV-1a（並びは名前順）。読めなければ nullopt で、
// failed があれば読めなかった項目を置く。
[[nodiscard]] std::optional<std::uint64_t> tree_digest(const std::filesystem::path& dir,
                                                       std::filesystem::path* failed = nullptr);
// 同梱の源の鍵。dir の CMakeLists.txt、src/、include/、lib/（install の source の部品）だけを見る。
[[nodiscard]] std::optional<std::uint64_t> source_digest(const std::filesystem::path& dir);
// ファイルの全文（読めなければ空）。鍵の比較と、失敗したログの表示に使う。
[[nodiscard]] std::string read_text(const std::filesystem::path& path);
// 記号リンクを辿らずに見た種類が type か。キャッシュの当たりの判定は、どの段も記号リンクを当たりにしない。
[[nodiscard]] bool plain(const std::filesystem::path& path, std::filesystem::file_type type);

struct CacheKeyInputs {
  std::span<const ProjectFile> files;
  const Toolchain* toolchain = nullptr;
  const RuntimeLayout* runtime = nullptr;
  std::vector<std::filesystem::path> units;  // 結ぶ翻訳済みのライブラリ（中身のバイトを鍵に入れる）
  std::string mode;                          // "direct" か "cmake <パス>"
  std::vector<std::string> flags;            // 置き場所に依らない旗だけ（-S や -o の先は鍵に入れない）
  std::string target;                        // 実行ファイルの名前
};

struct CacheKey {
  std::string text;  // .mosac-cache/<hash>/w-*/key.txt に書く全文。当たりの判定はこれの一致で見る
  std::string hash;  // text の FNV-1a 64 の 16 桁
};

// 実行時ライブラリ、その見出しか翻訳済みのライブラリが読めなければ nullopt で、failed があれば読めなかった項目を置く。
[[nodiscard]] std::optional<CacheKey> cache_key(const CacheKeyInputs& inputs, std::filesystem::path* failed = nullptr);
// 今の作業場所の .mosac-cache。
[[nodiscard]] std::filesystem::path cache_root();
// .mosac-cache が記号リンクなら診断を出して偽（中身の入れ替えを防ぐため使わない）。
[[nodiscard]] bool cache_root_usable();
// --clean で .mosac-cache を消してよい状態（未存在または実ディレクトリ）なら真。記号リンクや通常ファイルは診断を出して偽。
[[nodiscard]] bool cache_root_cleanable();
// 2 つのパスが同じファイルを指すか（片方でも無ければ偽）。記号リンクや相対パスの違いも実体で比べる。
[[nodiscard]] bool same_file(const std::filesystem::path& left, const std::filesystem::path& right);
// -o が記号リンクなら辿った実書き込み先（行き先が無ければリンク文字列の解決先）を返す。
[[nodiscard]] std::filesystem::path install_place(const std::filesystem::path& target);
// 既存の通常ファイルが空またはネイティブ実行バイナリ（ELF / Mach-O / Universal / PE）であるか、存在しなければ真。
[[nodiscard]] bool has_executable_magic_or_empty(const std::filesystem::path& path);
// build の出力先 target が構成ソースと衝突せず、非実行ファイルの無断上書きにも当たらなければ真（拒否時は診断を出す）。
[[nodiscard]] bool check_build_output(const std::filesystem::path& target, bool explicit_output,
                                      std::span<const std::string> source_files);
// emit の出力予定パス target が上書き可能（未存在、または非リンク・非ソースかつ生成マーカー先頭一致）なら真。
[[nodiscard]] bool can_emit_target(const std::filesystem::path& target, std::string_view file_name,
                                   std::span<const std::string> source_files);
// entry/current の指す作業用のディレクトリ。current も指す先も記号リンクでなく、中身が w-<16 進 8 桁> のときだけ。
[[nodiscard]] std::optional<std::filesystem::path> current_dir(const std::filesystem::path& entry);
// dir/key.txt が key.text と同じで、dir/bin/exe_name があれば真。
[[nodiscard]] bool build_finished(const std::filesystem::path& dir, const CacheKey& key,
                                  const std::filesystem::path& exe_name);
// entry/current の指す物が build_finished なら、そのディレクトリ。
[[nodiscard]] std::optional<std::filesystem::path> cache_hit(const std::filesystem::path& entry, const CacheKey& key,
                                                             const std::filesystem::path& exe_name);
// 内容を path に書く。失敗したら理由を返す。
[[nodiscard]] std::optional<std::error_code> write_text(const std::filesystem::path& path, std::string_view text);
// mosac run の一時ディレクトリ。名前は推し量れず、既にあれば別の名前で作り直す（排他的に作る）。
[[nodiscard]] std::optional<std::filesystem::path> fresh_temp_dir(std::error_code& error);
// 16 進 8 桁の推し量れない名前の部分。
[[nodiscard]] std::string unique_suffix();
// 失敗したビルドの作業用のディレクトリに印を付ける。次に同じ鍵で作るとき sweep_stale がそれを消す。
void mark_failed(const std::filesystem::path& dir);
// entry の中の前のビルドの残り（current が指さない w-* のうち、失敗の印がある物と 1 日より古い物、1 日より古い
// current.tmp-*）を消す。private_dir と、当たりのときの呼び手が呼ぶ。
void sweep_stale(const std::filesystem::path& entry);
// entry の中の作業用のディレクトリ <entry>/w-<16 進 8 桁>。既にあれば別の名前で作り直す（排他的に作る）。前の
// ビルドの残り（current が指さない w-* のうち、失敗の印がある物と 1 日より古い物）は先に消す。
[[nodiscard]] std::optional<std::filesystem::path> private_dir(const std::filesystem::path& entry, std::error_code& error);
// できた work を entry/current で指す。current が既に finished な物を指せば（先に終えた同じ鍵のビルド）それを残して
// work を消し、そのパスを返す。置けなければ nullopt と error で、work は残す。
[[nodiscard]] std::optional<std::filesystem::path> publish_dir(
    const std::filesystem::path& entry, const std::filesystem::path& work,
    const std::function<bool(const std::filesystem::path&)>& finished, std::error_code& error);

}  // namespace mosa::codegen
