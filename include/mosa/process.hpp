#pragma once

// 子プロセスの起動と待ち合わせ（計画 Task 6、mosatest --bench）。定義は src/platform/process.cpp だけに置く。
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace mosa {

// argv[0] のプログラムを PATH から探して起こし、終わるまで待つ。引数は UTF-8。起こせなければ nullopt、
// 起きれば終了コード。log が空でなければ標準出力と標準エラーをそのファイルに上書きで書き、空なら親のものを継ぐ。
// env が空なら親の環境を継ぎ、空でなければ子の環境をその組だけにする（Toolchain::env、計画 Task 9）。
// PATH から探すのはどちらの場合も親の PATH なので、env の PATH で探させたいプログラムは絶対パスで渡す。
// input が空でなければそのファイルを子の標準入力にし、空なら親の標準入力を継ぐ（mosatest --manual、リリース 0.1.0）。
[[nodiscard]] std::optional<int> run_process(std::span<const std::string> argv, const std::filesystem::path& log,
                                             std::span<const std::pair<std::string, std::string>> env = {},
                                             const std::filesystem::path& input = {});

// path に新しい空のファイルを作る。既にあれば（記号リンクでも）作らずに偽。POSIX では本人だけが読み書きできる 0600 で
// 作る。一時のパスの名前を先に取り、置かれたファイルや記号リンクへ書かないため（レビュー M-41）。
[[nodiscard]] bool create_private_file(const std::filesystem::path& path);

// run_process の終了コードが、子が自分で終わったのでなく落ちたことを示すか。POSIX はシグナル（run_process は
// シェルと同じく 128 + 番号を返すので、128 より大きい値。exit(129) 以上と区別できないのはシェルと同じ）、
// Windows は NTSTATUS のエラー（0xC0000000 以上。アクセス違反など）。
[[nodiscard]] bool exited_abnormally(int code);

// 意図的に std::abort() を踏む試験の子プロセスで、クラッシュダイアログ・WER・コアダンプを抑止する。
void prepare_abort_probe();

// run_process の終了コードが std::abort() による終了か。POSIX は 128 + SIGABRT、Windows は prepare_abort_probe()
// の下の UCRT 終了コード 3 または STATUS_FATAL_APP_EXIT（0x40000015）。アクセス違反や 0 除算は偽だが、POSIX の
// exit(128 + SIGABRT) や Windows の exit(3) とは終了コードだけでは区別できない（呼び手はログの到達印等と併用する）。
[[nodiscard]] bool exited_by_abort(int code);

// parent を基に set の値を差し替え（無ければ後ろに足し）、unset の名前を除く。名前と値は UTF-8。
// fold_case が真のときは Windows の環境変数と同じく Unicode の大小を無視して突き合わせる。
[[nodiscard]] std::vector<std::pair<std::string, std::string>> merge_environment(
    std::span<const std::pair<std::string, std::string>> parent,
    std::span<const std::pair<std::string, std::string>> set, std::span<const std::string> unset, bool fold_case);

// 親の環境の写し。set の名前は値を差し替え（無ければ後ろに足し）、unset の名前は除く。名前と値は UTF-8。
// Windows の名前は大文字と小文字を区別しないので、そこでは Unicode の大小を同じに見る。
[[nodiscard]] std::vector<std::pair<std::string, std::string>> environment_with(
    std::span<const std::pair<std::string, std::string>> set, std::span<const std::string> unset);

// Windows の CreateProcessW（CREATE_UNICODE_ENVIRONMENT）に渡す環境の塊を作る。
// 大小無視の Unicode 昇順（大文字化コード単位順）に並べて重複名を後勝ち統合し、NAME=VALUE\0...\0（空時は \0\0）を返す（M-12）。
[[nodiscard]] std::u16string windows_environment_block(std::span<const std::pair<std::string, std::string>> env);

}
