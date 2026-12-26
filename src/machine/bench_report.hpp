#pragma once

// mosatest --bench --report（計画 Task 13）。測った結果を docs/bench.json の形で書く。CI はその値と今回の値を比べる。
#include <cstdint>
#include <filesystem>
#include <string>

namespace mosa {

struct BenchResult {
  std::string file;  // --bench に渡したままの字面。表の鍵
  std::int64_t count = 0;
  std::int64_t interpreter_ms = 0;
  std::int64_t translated_ms = 0;
  std::string ratio;  // 小数 1 桁の字面（bench.cpp の ratio_text）
};

enum class BenchReportStatus { Ok, Refused, IoError };

// 既存の JSON がベンチマーク報告として上書き可能か（未存在・0B 空ファイル・生成ヘッダ付き通常ファイル）を調べる。
[[nodiscard]] bool can_write_bench_report(const std::filesystem::path& json);
// 出力先パスの妥当性（ファイル名欠落は IoError）と既存ファイル保護（非互換・記号リンクは Refused）を事前検査する。
[[nodiscard]] BenchReportStatus check_bench_report(const std::filesystem::path& json);
// json の中の同じ file の行だけを result に置き換え（無ければ足し）、file の順に並べて書き直す。
[[nodiscard]] BenchReportStatus write_bench_report_checked(const std::filesystem::path& json,
                                                           const BenchResult& result);
[[nodiscard]] bool write_bench_report(const std::filesystem::path& json, const BenchResult& result);

}  // namespace mosa
