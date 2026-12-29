// 準拠率バッジの JSON。報告書と同じ名前で拡張子だけ .json にし、shields.io の endpoint 形式で書く。
// README のバッジがリポジトリの JSON を読むので、内容は 1 行に固定して差分を小さくする。

#include "harness.hpp"
#include "mosa/suite.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

bool write_text(const std::filesystem::path& path, std::string_view text) {
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  if (error) return false;
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(text.data(), static_cast<std::streamsize>(text.size()));
  return static_cast<bool>(output);
}

std::string read_text(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

bool path_exists(const std::filesystem::path& path) {
  std::error_code error;
  return std::filesystem::exists(path, error) && !error;
}

std::string badge(std::string_view message, std::string_view color) {
  return std::string{R"({"schemaVersion":1,"label":"ISO conformance","message":")"} + std::string{message} +
         R"(","color":")" + std::string{color} + "\"}\n";
}

std::string library_badge(std::string_view message, std::string_view color) {
  return std::string{R"({"schemaVersion":1,"label":"library conformance","message":")"} + std::string{message} +
         R"(","color":")" + std::string{color} + "\"}\n";
}

// predicates/<dir> に合格 passed 件と不合格 failed 件を置く。
void write_cases(const std::filesystem::path& suite, std::string_view dir, int passed, int failed) {
  std::string body;
  for (int index = 0; index < passed; ++index) body += "test(ok" + std::to_string(index) + ", true) :- {true}.\n";
  for (int index = 0; index < failed; ++index) body += "test(ng" + std::to_string(index) + ", true) :- {fail}.\n";
  mosa_test::check(write_text(suite / "logtalk" / "prolog" / "predicates" / dir / "tests.lgt", body),
                   "write tests " + std::string{dir});
}

// 1 つのフォルダに合格 passed 件と不合格 failed 件を置き、終了コードを返す。
int run_code(const std::filesystem::path& root, std::string_view name, int passed, int failed) {
  const auto suite = root / name;
  write_cases(suite, "atom_length_2", passed, failed);
  const auto report = root / (std::string{name} + ".md");
  return mosa::run_iso_suite(suite.string(), report.string());
}

struct Counts {
  int passed = 0;
  int failed = 0;
};

// 本欄（atom_length_2）とライブラリ欄（between_3）に件を置き、終了コードを返す。
int run_columns(const std::filesystem::path& root, std::string_view name, Counts iso, Counts library) {
  const auto suite = root / name;
  write_cases(suite, "atom_length_2", iso.passed, iso.failed);
  write_cases(suite, "between_3", library.passed, library.failed);
  const auto report = root / (std::string{name} + ".md");
  return mosa::run_iso_suite(suite.string(), report.string());
}

std::string run_with(const std::filesystem::path& root, std::string_view name, int passed, int failed) {
  (void)run_code(root, name, passed, failed);
  return read_text(root / (std::string{name} + ".json"));
}

void check_colors(const std::filesystem::path& root) {
  mosa_test::check(run_with(root, "all", 2, 0) == badge("100.0% (2/2)", "brightgreen"), "all pass is green");
  mosa_test::check(run_with(root, "ninety", 9, 1) == badge("90.0% (9/10)", "brightgreen"), "90 is green");
  mosa_test::check(run_with(root, "quarter", 3, 1) == badge("75.0% (3/4)", "yellow"), "75 is yellow");
  mosa_test::check(run_with(root, "half", 1, 1) == badge("50.0% (1/2)", "red"), "50 is red");
  mosa_test::check(run_with(root, "none", 0, 0) == badge("no tests", "lightgrey"), "zero denominator");
}

// 合格率の後退は終了コード 1（全体レビュー推奨3、SPEC 第8節「合格率を下げる変更はマージしない」）。
// 前回の JSON が物差しで、90% の下限とは別に比べる。後退した回は JSON を書き換えず、物差しを残す。
void check_regression(const std::filesystem::path& root) {
  mosa_test::check(run_code(root, "gate", 19, 1) == 0, "first run has no baseline");
  mosa_test::check(read_text(root / "gate.json") == badge("95.0% (19/20)", "brightgreen"), "baseline written");
  mosa_test::check(run_code(root, "gate", 18, 2) == 1, "90 percent still fails as a regression");
  mosa_test::check(read_text(root / "gate.json") == badge("95.0% (19/20)", "brightgreen"), "baseline kept");
  mosa_test::check(run_code(root, "gate", 18, 2) == 1, "regression keeps failing");
  mosa_test::check(run_code(root, "gate", 20, 0) == 0, "improvement passes");
  mosa_test::check(read_text(root / "gate.json") == badge("100.0% (20/20)", "brightgreen"), "baseline raised");
  mosa_test::check(run_code(root, "gate", 10, 0) == 0, "equal rate passes");
  mosa_test::check(read_text(root / "gate.json") == badge("100.0% (10/10)", "brightgreen"), "equal rate rewrites");
  // レビュー N-09。読めない物差しは関門を外さない。前は 90% の下限だけで通し、壊れたバッジを上書きした。
  mosa_test::check(write_text(root / "broken.json", "not a badge\n"), "seed broken badge");
  mosa_test::check(run_code(root, "broken", 9, 1) == 1, "an unreadable baseline fails the run");
  mosa_test::check(read_text(root / "broken.json") == "not a badge\n", "broken badge kept");
}

// ライブラリ欄は本欄と混ぜず、<報告書>-library.json に書く。90% の下限は掛けないが、後退の判定は本欄と同じ形で掛ける
// （フェーズ11の設計「報告書と後退の判定」）。check_regression の gate.json と混ざらないよう別のフォルダで流す。
void check_library_gate(const std::filesystem::path& root) {
  const auto dir = root / "library";
  mosa_test::check(run_columns(dir, "gate", {9, 1}, {1, 1}) == 0, "library 50 percent has no 90 floor");
  mosa_test::check(read_text(dir / "gate.json") == badge("90.0% (9/10)", "brightgreen"), "iso badge counts iso only");
  mosa_test::check(read_text(dir / "gate-library.json") == library_badge("50.0% (1/2)", "red"),
                   "library badge written: " + read_text(dir / "gate-library.json"));
  // 本欄の物差しを同じ率の別の分数にしておく。書き換われば 9/10 に戻るので、書き換えたことが見える。
  mosa_test::check(write_text(dir / "gate.json", badge("90.0% (18/20)", "brightgreen")), "seed equal iso baseline");
  mosa_test::check(run_columns(dir, "gate", {9, 1}, {0, 2}) == 1, "library regression fails");
  mosa_test::check(read_text(dir / "gate-library.json") == library_badge("50.0% (1/2)", "red"),
                   "library baseline kept: " + read_text(dir / "gate-library.json"));
  mosa_test::check(read_text(dir / "gate.json") == badge("90.0% (9/10)", "brightgreen"),
                   "iso badge rewritten at an equal rate: " + read_text(dir / "gate.json"));
}

// 後退の知らせは std::cerr に出る。言語によらず比べられるよう、引数の率の字面だけを見る。
int run_capturing(const std::filesystem::path& suite, const std::filesystem::path& report, std::string& said) {
  std::ostringstream captured;
  std::streambuf* const saved = std::cerr.rdbuf(captured.rdbuf());
  const int code = mosa::run_iso_suite(suite.string(), report.string());
  std::cerr.rdbuf(saved);
  said = captured.str();
  return code;
}

// Muse のレビューの指摘 2。物差しのある欄で 1 件も流れなかった回は後退とみなし、JSON を書き換えずに 1 で終える。
// 前は分母 0 を後退と見ずに no tests で上書きした。ライブラリ欄は 90% の下限も無いので 0 で終え、物差しが消えた。
// 物差しが無ければ今までどおり no tests を書く（check_colors の zero denominator）。
void check_empty_column(const std::filesystem::path& root) {
  const auto dir = root / "empty";
  std::string said;
  const std::string library = library_badge("99.1% (561/566)", "brightgreen");
  mosa_test::check(write_text(dir / "libgone-library.json", library), "seed library baseline");
  write_cases(dir / "libgone", "atom_length_2", 9, 1);
  mosa_test::check(run_capturing(dir / "libgone", dir / "libgone.md", said) == 1, "empty library column fails");
  mosa_test::check(read_text(dir / "libgone-library.json") == library,
                   "library baseline kept: " + read_text(dir / "libgone-library.json"));
  mosa_test::check(said.find("99.1% (561/566) -> 0.0% (0/0)") != std::string::npos, "library regression said: " + said);
  mosa_test::check(read_text(dir / "libgone.json") == badge("90.0% (9/10)", "brightgreen"), "iso badge still written");
  const std::string iso = badge("95.0% (19/20)", "brightgreen");
  mosa_test::check(write_text(dir / "isogone.json", iso), "seed iso baseline");
  write_cases(dir / "isogone", "between_3", 1, 1);
  mosa_test::check(run_capturing(dir / "isogone", dir / "isogone.md", said) == 1, "empty iso column fails");
  mosa_test::check(read_text(dir / "isogone.json") == iso, "iso baseline kept: " + read_text(dir / "isogone.json"));
  mosa_test::check(said.find("95.0% (19/20) -> 0.0% (0/0)") != std::string::npos, "iso regression said: " + said);
  mosa_test::check(read_text(dir / "isogone-library.json") == library_badge("50.0% (1/2)", "red"),
                   "library badge still written: " + read_text(dir / "isogone-library.json"));
}

// 報告書は生成物でコミットする。^^file_path の絶対パスが不合格行へそのまま出ると、
// 機械ごとに差分が出て再現しない（全体レビュー推奨3）。書く前に相対へ直す。
void check_report_paths(const std::filesystem::path& root) {
  const auto suite = root / "paths";
  mosa_test::check(write_text(suite / "logtalk" / "prolog" / "predicates" / "atom_length_2" / "tests.lgt",
                              "test(pathy, true) :- ^^file_path(missing, Path), open(Path, read, _).\n"),
                   "write path tests");
  const auto report = root / "paths.md";
  (void)mosa::run_iso_suite(suite.string(), report.string());
  const std::string text = read_text(report);
  mosa_test::check(text.find("existence_error(source_sink,") != std::string::npos, "path failure recorded");
  mosa_test::check(text.find(std::string{MOSA_SOURCE_DIR}) == std::string::npos, "report has no absolute path");
  mosa_test::check(text.find("tests/tmp/suite/predicates/atom_length_2/missing") != std::string::npos,
                   "report path is relative");
}

// 全体レビュー推奨3。halt は期待の形を問わず合格にしない。前は StopKind::Halt なら
// succeeded が無条件に true で、false や error 期待でも偽合格した。halt の後も次の件は流す。
void check_halt_rows(const std::filesystem::path& root) {
  const auto suite = root / "halt";
  mosa_test::check(write_text(suite / "logtalk" / "prolog" / "predicates" / "atom_length_2" / "tests.lgt",
                              "test(halt_true, true) :- {halt}.\n"
                              "test(halt_false, false) :- {halt(3)}.\n"
                              "test(after_halt, true) :- {true}.\n"),
                   "write halt tests");
  const auto report = root / "halt.md";
  mosa_test::check(mosa::run_iso_suite(suite.string(), report.string()) == 1, "halt rows fail the suite");
  const std::string text = read_text(report);
  mosa_test::check(text.find("halt_true true halt(0)") != std::string::npos, "halt under true fails: " + text);
  mosa_test::check(text.find("halt_false false halt(3)") != std::string::npos, "halt under false fails: " + text);
  mosa_test::check(text.find("合格数: 1") != std::string::npos, "the row after halt still runs: " + text);
}

void check_absent(const std::filesystem::path& root) {
  const auto dir = root / "absent";
  std::error_code error;
  std::filesystem::create_directories(dir, error);
  mosa_test::check(!error, "absent dir");
  mosa_test::check(mosa::run_iso_suite(dir.string(), (root / "absent.md").string()) == 1, "absent returns 1");
  mosa_test::check(!path_exists(root / "absent.json"), "absent writes no badge");
}

// Muse のレビューの中。報告書を書けない場所なら、合格率が 90 以上でも 1 で終える。前は黙って 0 で終えた。
void check_unwritable(const std::filesystem::path& root) {
  const auto suite = root / "unwritable";
  mosa_test::check(write_text(suite / "logtalk" / "prolog" / "predicates" / "atom_length_2" / "tests.lgt",
                              "test(ok, true) :- {true}.\n"),
                   "write unwritable tests");
  const auto report = root / "no-such-folder" / "unwritable.md";
  mosa_test::check(mosa::run_iso_suite(suite.string(), report.string()) == 1, "unwritable report returns 1");
}

}  // namespace

// レビュー N-09。前のバッジがあるのに合格率が読めなければ、関門を外さずに 1 で終え、バッジを書き換えない。前は物差し
// なしとして 0 で終え、壊れたバッジを新しい値で上書きした。分母 0 の回に書いた no tests は物差しなしのまま通す。
void check_corrupt_baseline(const std::filesystem::path& root) {
  mosa_test::check(write_text(root / "corrupt.json", "{\"message\":\"garbage\"}\n"), "write corrupt badge");
  mosa_test::check(run_code(root, "corrupt", 9, 0) == 1, "a corrupt baseline fails the run");
  mosa_test::check(read_text(root / "corrupt.json") == "{\"message\":\"garbage\"}\n", "the corrupt badge is kept");
  mosa_test::check(write_text(root / "notests.json", badge("no tests", "lightgrey")), "write no-tests badge");
  mosa_test::check(run_code(root, "notests", 9, 0) == 0, "a no-tests badge is no baseline");
  mosa_test::check(read_text(root / "notests.json") == badge("100.0% (9/9)", "brightgreen"), "no-tests badge replaced");
}

// レビュー R-M14。物差しは write_badge が書く 1 行の形のときだけ読む。前は 1 行目の ( / ) だけを拾い、no tests は
// 部分文字列で探し、行き先の無いシンボリックリンクは無いファイルとみなしたので、どれも関門を素通りした。
// 整形した複数行の JSON は持ち主の問いで、既定の A のまま断る（badge_unreadable）。
void check_strict_baseline(const std::filesystem::path& root) {
  const std::string garbage = "garbage (0/1)\n";
  mosa_test::check(write_text(root / "paren.json", garbage), "write paren badge");
  mosa_test::check(run_code(root, "paren", 9, 0) == 1, "text with (0/1) is not a baseline");
  mosa_test::check(read_text(root / "paren.json") == garbage, "the paren badge is kept");
  const std::string broken = "garbage \"message\":\"no tests\" garbage\n";
  mosa_test::check(write_text(root / "broken.json", broken), "write broken no-tests badge");
  mosa_test::check(run_code(root, "broken", 9, 0) == 1, "a broken no-tests badge is not no baseline");
  mosa_test::check(read_text(root / "broken.json") == broken, "the broken badge is kept");
  const std::string pretty = "{\n  \"schemaVersion\": 1,\n  \"label\": \"ISO conformance\",\n"
                             "  \"message\": \"100.0% (9/9)\",\n  \"color\": \"brightgreen\"\n}\n";
  mosa_test::check(write_text(root / "pretty.json", pretty), "write pretty badge");
  mosa_test::check(run_code(root, "pretty", 9, 0) == 1, "a pretty-printed badge is refused (default A)");
  // レビュー RV-m05。欄の名前、率の字面と色も write_badge が書くとおりのときだけ読む。前は本欄の場所のライブラリ欄の
  // バッジと、率の字面の壊れたバッジを 1/2 の物差しとして読み、上書きした。
  for (const auto& [name, text] : {std::pair{"wronglabel", library_badge("50.0% (1/2)", "red")},
                                   std::pair{"wrongrate", badge("zz% (1/2)", "red")},
                                   std::pair{"wrongcolor", badge("50.0% (1/2)", "brightgreen")}}) {
    mosa_test::check(write_text(root / (std::string{name} + ".json"), text), std::string{"write "} + name);
    mosa_test::check(run_code(root, name, 9, 0) == 1, std::string{name} + " is not a baseline");
    mosa_test::check(read_text(root / (std::string{name} + ".json")) == text, std::string{name} + " is kept");
  }
  std::error_code error;
  std::filesystem::create_symlink(root / "missing-target.json", root / "dangle.json", error);
  if (error) return;  // シンボリックリンクを作れない環境（権限の無い Windows）では見ない。
  mosa_test::check(run_code(root, "dangle", 9, 0) == 1, "a dangling symlink is not a missing badge");
  mosa_test::check(!path_exists(root / "missing-target.json"), "nothing written through the dangling symlink");
}

// レビュー L-39。--report が .json なら本欄のバッジと同じファイルになるので、流す前に断って 1 で終える。前はバッジが
// 報告書を黙って上書きし、0 で終えた。拡張子の大小は区別しない（macOS と Windows では同じファイル）。
void check_report_clash(const std::filesystem::path& root) {
  const auto suite = root / "clash";
  write_cases(suite, "atom_length_2", 1, 0);
  for (const char* name : {"clash.json", "clash.JSON"}) {
    const auto report = root / name;
    mosa_test::check(mosa::run_iso_suite(suite.string(), report.string()) == 1, std::string{name} + ": refused");
    mosa_test::check(!path_exists(report), std::string{name} + ": nothing written");
    mosa_test::check(!path_exists(root / "clash-library.json"), std::string{name} + ": no library badge");
  }
}

// M-2。手書きの既存 Markdown、空ファイル、シンボリックリンクを --report に渡しても上書き・削除しない。
void check_report_protection(const std::filesystem::path& root) {
  const auto suite = root / "protect";
  write_cases(suite, "atom_length_2", 1, 0);
  const auto manual = root / "manual.md";
  mosa_test::check(write_text(manual, "# Hand written\n"), "seed manual markdown");
  mosa_test::check(mosa::run_iso_suite(suite.string(), manual.string()) == 1, "manual markdown refused");
  mosa_test::check(read_text(manual) == "# Hand written\n", "manual markdown preserved");
  mosa_test::check(!path_exists(root / "manual.json"), "manual markdown writes no badge");
  const auto empty = root / "empty.md";
  mosa_test::check(write_text(empty, ""), "seed empty markdown");
  mosa_test::check(mosa::run_iso_suite(suite.string(), empty.string()) == 1, "empty markdown refused");
  mosa_test::check(read_text(empty).empty(), "empty markdown preserved");
  const auto generated = root / "regen.md";
  mosa_test::check(write_text(generated, "このファイルは自動生成である。手で編集しない。\nold\n"), "seed generated report");
  mosa_test::check(mosa::run_iso_suite(suite.string(), generated.string()) == 0, "generated report overwritten");
  mosa_test::check(read_text(generated).find("合格数: 1") != std::string::npos, "generated report updated");
  std::error_code error;
  const auto live_link = root / "live_link.md";
  std::filesystem::create_symlink(manual, live_link, error);
  if (!error) {
    mosa_test::check(mosa::run_iso_suite(suite.string(), live_link.string()) == 1, "live symlink refused");
    mosa_test::check(read_text(manual) == "# Hand written\n", "live symlink target preserved");
  }
  error.clear();
  const auto dangle_link = root / "dangle_link.md";
  std::filesystem::create_symlink(root / "missing_md.md", dangle_link, error);
  if (!error) {
    mosa_test::check(mosa::run_iso_suite(suite.string(), dangle_link.string()) == 1, "dangling symlink refused");
    mosa_test::check(!path_exists(root / "missing_md.md"), "dangling symlink target not created");
  }
}

// 隣接するバッジ JSON が壊れている・symlink・ディレクトリの場合は、実行前に拒否して何も書かない。
void check_adjacent_badge_protection(const std::filesystem::path& root) {
  const auto suite = root / "adj_protect";
  write_cases(suite, "atom_length_2", 1, 0);
  const auto pkg_json = root / "pkg.json";
  mosa_test::check(write_text(pkg_json, "{\"name\":\"my-pkg\"}\n"), "seed unrelated pkg.json");
  mosa_test::check(mosa::run_iso_suite(suite.string(), (root / "pkg.md").string()) == 1, "unrelated badge refused");
  mosa_test::check(read_text(pkg_json) == "{\"name\":\"my-pkg\"}\n", "unrelated badge preserved");
  mosa_test::check(!path_exists(root / "pkg.md") && !path_exists(root / "pkg-library.json"),
                   "no report or library badge written on corrupt iso badge");
  const auto valid_target = root / "symbadge_target.json";
  const std::string valid_text = badge("100.0% (1/1)", "brightgreen");
  mosa_test::check(write_text(valid_target, valid_text), "seed valid badge target");
  std::error_code error;
  std::filesystem::create_symlink(valid_target, root / "symbadge.json", error);
  if (!error) {
    mosa_test::check(mosa::run_iso_suite(suite.string(), (root / "symbadge.md").string()) == 1, "symlink badge refused");
    mosa_test::check(read_text(valid_target) == valid_text, "symlink badge target preserved");
    mosa_test::check(!path_exists(root / "symbadge.md") && !path_exists(root / "symbadge-library.json"),
                     "no report or library badge written on symlink badge");
  }
  error.clear();
  std::filesystem::create_directories(root / "dirbadge-library.json", error);
  mosa_test::check(!error, "seed directory library badge");
  mosa_test::check(mosa::run_iso_suite(suite.string(), (root / "dirbadge.md").string()) == 1, "directory badge refused");
  mosa_test::check(!path_exists(root / "dirbadge.md") && !path_exists(root / "dirbadge.json"),
                   "no report or iso badge written on directory library badge");
}

int main() {
  const std::filesystem::path root =
      std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "badge-fixture";
  std::error_code error;
  std::filesystem::remove_all(root, error);
  check_colors(root);
  check_regression(root);
  check_library_gate(root);
  check_empty_column(root);
  check_report_paths(root);
  check_halt_rows(root);
  check_absent(root);
  check_unwritable(root);
  check_report_clash(root);
  check_report_protection(root);
  check_adjacent_badge_protection(root);
  check_corrupt_baseline(root);
  check_strict_baseline(root);
  std::filesystem::remove_all(root, error);
  mosa_test::check(!path_exists(root), "fixture removed");
  return mosa_test::failures();
}
