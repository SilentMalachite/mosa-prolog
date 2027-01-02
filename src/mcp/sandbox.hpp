#pragma once

// mosa-mcp のサンドボックス・出力捕捉・共通オプション解析・クエリ整形（ADR 0033）。

#include "json.hpp"
#include "mcp.hpp"
#include "mosa/machine.hpp"
#include "mosa/messages.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <ostream>
#include <streambuf>
#include <string>
#include <string_view>

namespace mosa::mcp {

inline constexpr std::size_t kMaxCapturedBytes = 1024ULL * 1024;  // 1 MiB
inline constexpr std::uint64_t kMaxStepsCap = 10000000;
inline constexpr std::size_t kMinHeapWords = 1024ULL * 1024 / sizeof(std::uint64_t);  // 1 MiB

// Prolog の user_output / user_error をメモリに退避する上限付きバッファ（stdout JSON-RPC 汚染防止）。
class BoundedStreamBuf final : public std::streambuf {
 public:
  explicit BoundedStreamBuf(std::size_t limit = kMaxCapturedBytes) : limit_(limit) {}

  [[nodiscard]] const std::string& str() const noexcept { return data_; }
  [[nodiscard]] bool truncated() const noexcept { return truncated_; }

 protected:
  int_type overflow(int_type ch) override;
  std::streamsize xsputn(const char* ptr, std::streamsize count) override;

 private:
  void mark_truncated() noexcept;

  std::size_t limit_;
  std::string data_;
  bool truncated_ = false;
};

struct CommonOptions {
  std::string kb;
  std::string kb_dir;
  std::string kb_origin;
  bool japanese_punctuation = false;
  std::optional<MessageLanguage> message_language;
  std::uint64_t max_steps = 100000;
  std::size_t heap_limit = kDefaultMcpHeapLimit;
};

// 全ツール共通の引数（kb / kb_file, japanese_punctuation, message_language, max_steps, heap_max_mib）を検証・抽出する。
[[nodiscard]] bool parse_common_options(const JsonValue& args, const McpServerConfig& config, CommonOptions& out,
                                        std::string& error);

// サンドボックス設定済みのクリーンな Machine を RAII で保持する。
class McpMachine {
 public:
  McpMachine(const CommonOptions& options, const McpServerConfig& config);

  [[nodiscard]] Machine& machine() noexcept { return *machine_; }
  [[nodiscard]] const Machine& machine() const noexcept { return *machine_; }
  [[nodiscard]] Machine::Impl& impl() noexcept;
  [[nodiscard]] const Machine::Impl& impl() const noexcept;

  [[nodiscard]] LoadStatus load_kb(const CommonOptions& options);
  [[nodiscard]] std::uint32_t kb_module() const noexcept { return kb_module_; }
  void attach_stdout_fields(JsonValue& payload) const;
  [[nodiscard]] bool is_ja() const noexcept;
  [[nodiscard]] std::uint64_t steps_used() const noexcept;
  [[nodiscard]] bool step_limit_hit() const noexcept;
  void reset_steps(std::uint64_t limit) noexcept;

 private:
  BoundedStreamBuf out_buf_;
  BoundedStreamBuf err_buf_;
  std::ostream out_stream_;
  std::ostream err_stream_;
  std::unique_ptr<Machine> machine_;
  std::uint32_t kb_module_ = 0;
};

struct NormalizedTerm {
  std::string text;
  std::size_t conversion_end = 0;
};

struct QueryCheck {
  bool ok = false;
  std::string normalized;
  std::size_t conversion_end = 0;
  std::size_t line = 1;
  std::size_t column = 1;
  std::string message;
};

// 単一項の文字列に終止符を補う（char_conversion と fullwidth を反映、末尾コメント対策で改行を挟む）。
[[nodiscard]] NormalizedTerm normalize_term_text(const Machine::Impl& state, std::string_view raw);

// クエリ文字列に終止符を補い（末尾コメント対策で改行を挟む）、一時ヒープ上で構文を検査する。
[[nodiscard]] QueryCheck prepare_query(McpMachine& mcp_machine, std::string_view raw);

// 停止結果から answer 文字列と bindings JSON オブジェクトを取り出す。
void append_solution_fields(const Machine& machine, const Stop& stop, JsonValue& out);

// 例外項をエラー JSON に整形する。
[[nodiscard]] JsonValue format_exception_json(const Machine& machine, const Stop& stop);

// 文字列引数（必須）を取得し、空や型違いならエラー文字列をセットする。
[[nodiscard]] bool require_string_arg(const JsonValue& args, std::string_view key, std::string& out,
                                      std::string& error);

// 整数引数を [lo, hi] にクランプして取得する。型が整数以外ならエラーにする。
[[nodiscard]] bool optional_int_clamped(const JsonValue& args, std::string_view key, std::int64_t fallback,
                                        std::int64_t lo, std::int64_t hi, std::int64_t& out, std::string& error);

// bool 引数を取得する。型が bool 以外ならエラーにする。
[[nodiscard]] bool optional_bool_arg(const JsonValue& args, std::string_view key, bool fallback, bool& out,
                                     std::string& error);

// ロード失敗時の構造化エラー JSON と status 文字列を返す。
[[nodiscard]] std::string_view load_failure_status(const McpMachine& mcp_machine) noexcept;
[[nodiscard]] JsonValue load_error_entry(const McpMachine& mcp_machine, const LoadStatus& status);
// ヒープ上限到達時の構造化エラー応答を作る（ツール別スキーマを維持し途中 stdout/stderr を引き継ぐ）。
[[nodiscard]] JsonValue heap_limit_check_payload(const McpMachine* mcp_machine = nullptr);
[[nodiscard]] JsonValue heap_limit_query_payload(std::string_view query, const McpMachine* mcp_machine = nullptr);
[[nodiscard]] JsonValue heap_limit_diagnose_payload(std::string_view query, std::string_view mode,
                                                    const McpMachine* mcp_machine = nullptr);
[[nodiscard]] JsonValue heap_limit_whatif_payload(std::string_view query, const McpMachine* mcp_machine = nullptr);

// path が allowed_dirs のいずれか配下か（パス要素単位）を調べる。
[[nodiscard]] bool is_path_allowed(const std::filesystem::path& target,
                                   const std::vector<std::filesystem::path>& allowed_dirs);

}  // namespace mosa::mcp
