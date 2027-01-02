#include "sandbox.hpp"

#include "../machine/internal.hpp"
#include "mosa/heap_option.hpp"
#include "mosa/lexer.hpp"
#include "mosa/path_text.hpp"
#include "mosa/reader.hpp"
#include "mosa/syntax_error.hpp"
#include "mosa/writer.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace mosa::mcp {

void BoundedStreamBuf::mark_truncated() noexcept {
  if (truncated_) return;
  truncated_ = true;
  // バイト上限でマルチバイト UTF-8 文字の途中が切断された場合、直前の完全な文字境界まで切り戻す。
  std::size_t pos = data_.size();
  std::size_t cont = 0;
  while (pos > 0 && cont < 3 && (static_cast<unsigned char>(data_[pos - 1]) & 0xC0U) == 0x80U) {
    --pos;
    ++cont;
  }
  if (pos == 0) return;
  const auto lead = static_cast<unsigned char>(data_[pos - 1]);
  std::size_t expected = 0;
  if (lead >= 0xC2U && lead <= 0xDFU) expected = 2;
  else if (lead >= 0xE0U && lead <= 0xEFU) expected = 3;
  else if (lead >= 0xF0U && lead <= 0xF4U) expected = 4;
  if (expected > 0 && cont + 1 < expected) data_.resize(pos - 1);
}

BoundedStreamBuf::int_type BoundedStreamBuf::overflow(int_type ch) {
  if (traits_type::eq_int_type(ch, traits_type::eof())) return traits_type::not_eof(ch);
  if (truncated_) return ch;
  if (data_.size() < limit_) data_.push_back(static_cast<char>(ch));
  else mark_truncated();
  return ch;
}

std::streamsize BoundedStreamBuf::xsputn(const char* ptr, std::streamsize count) {
  if (count <= 0) return 0;
  if (truncated_) return count;
  const auto want = static_cast<std::size_t>(count);
  const std::size_t room = data_.size() < limit_ ? limit_ - data_.size() : 0;
  const std::size_t take = std::min(want, room);
  if (take > 0) data_.append(ptr, take);
  if (take < want) mark_truncated();
  return count;
}

bool is_path_allowed(const std::filesystem::path& target, const std::vector<std::filesystem::path>& allowed_dirs) {
  std::error_code err;
  const auto canon = std::filesystem::weakly_canonical(target, err);
  if (err) return false;
  for (const auto& dir : allowed_dirs) {
    std::error_code dir_err;
    const auto canon_dir = std::filesystem::weakly_canonical(dir, dir_err);
    if (dir_err) continue;
    auto t_it = canon.begin();
    bool match = true;
    for (auto d_it = canon_dir.begin(); d_it != canon_dir.end(); ++d_it, ++t_it) {
      if (t_it == canon.end() || *t_it != *d_it) {
        match = false;
        break;
      }
    }
    if (match) return true;
  }
  return false;
}

namespace {

std::string_view trim_ascii(std::string_view text) noexcept {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n')) {
    text.remove_prefix(1);
  }
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n')) {
    text.remove_suffix(1);
  }
  return text;
}

bool ends_with_full_stop(std::string_view text, bool japanese_punct, const CharConv* conv) {
  Lexer lexer(text, conv);
  lexer.set_fullwidth(japanese_punct);
  TokenKind last = TokenKind::End;
  while (true) {
    const Scan scan = lexer.next();
    if (scan.failure) return false;
    if (scan.token.kind == TokenKind::End) break;
    last = scan.token.kind;
  }
  return last == TokenKind::EndFullStop;
}

bool load_kb_file(std::string_view raw_path, const McpServerConfig& config, CommonOptions& out, std::string& error) {
  if (raw_path.find('\0') != std::string_view::npos) {
    error = "kb_file must not contain NUL bytes";
    return false;
  }
  if (config.allowed_dirs.empty()) {
    error = "kb_file is disabled unless --allow-dir is configured";
    return false;
  }
  const std::filesystem::path file = path_from_utf8(raw_path);
  if (!is_path_allowed(file, config.allowed_dirs)) {
    error = "kb_file is outside allowed directories";
    return false;
  }
  std::error_code ec;
  if (!std::filesystem::is_regular_file(file, ec) || ec) {
    error = "kb_file does not exist or is not a regular file";
    return false;
  }
  const std::size_t budget = heap_byte_budget(out.heap_limit);
  const auto size = std::filesystem::file_size(file, ec);
  if (ec || size > budget) {
    error = "kb_file exceeds heap byte budget or cannot be sized";
    return false;
  }
  std::ifstream input(file, std::ios::binary);
  if (!input) {
    error = "cannot open kb_file";
    return false;
  }
  out.kb.assign(static_cast<std::size_t>(size), '\0');
  if (size > 0) input.read(out.kb.data(), static_cast<std::streamsize>(size));
  out.kb.resize(static_cast<std::size_t>(input.gcount()));
  const auto canon = std::filesystem::weakly_canonical(file, ec);
  out.kb_dir = utf8_from_path((ec ? file : canon).parent_path());
  out.kb_origin = utf8_from_path(ec ? file : canon);
  return true;
}

bool parse_language(const JsonValue& args, std::optional<MessageLanguage>& out, std::string& error) {
  const JsonValue* lang = args.find("message_language");
  if (lang == nullptr || lang->is_null()) return true;
  if (!lang->is_string()) {
    error = "message_language must be a string";
    return false;
  }
  if (lang->as_string() == "ja") out = MessageLanguage::Ja;
  else if (lang->as_string() == "en") out = MessageLanguage::En;
  else {
    error = "message_language must be 'ja' or 'en'";
    return false;
  }
  return true;
}

}  // namespace

bool require_string_arg(const JsonValue& args, std::string_view key, std::string& out, std::string& error) {
  const JsonValue* val = args.find(key);
  if (val == nullptr || !val->is_string()) {
    error = std::string{key} + " must be a string";
    return false;
  }
  out = val->as_string();
  return true;
}

bool optional_int_clamped(const JsonValue& args, std::string_view key, std::int64_t fallback, std::int64_t lo,
                          std::int64_t hi, std::int64_t& out, std::string& error) {
  const JsonValue* val = args.find(key);
  if (val == nullptr || val->is_null()) {
    out = std::clamp(fallback, lo, hi);
    return true;
  }
  if (val->is_int()) {
    out = std::clamp(val->as_int(), lo, hi);
    return true;
  }
  if (val->is_double()) {
    const double d = val->as_double();
    // JSON では 1e5 や 10.0 も整数値として有効なため、int64 範囲内の厳密な整数値に限り受理する。
    const double min_i64 = -std::ldexp(1.0, 63);
    const double max_i64_excl = std::ldexp(1.0, 63);
    if (std::isfinite(d) && std::trunc(d) == d && d >= min_i64 && d < max_i64_excl) {
      out = std::clamp(static_cast<std::int64_t>(d), lo, hi);
      return true;
    }
  }
  error = std::string{key} + " must be an integer";
  return false;
}

bool optional_bool_arg(const JsonValue& args, std::string_view key, bool fallback, bool& out, std::string& error) {
  const JsonValue* val = args.find(key);
  if (val == nullptr || val->is_null()) {
    out = fallback;
    return true;
  }
  if (!val->is_bool()) {
    error = std::string{key} + " must be a boolean";
    return false;
  }
  out = val->as_bool();
  return true;
}

bool parse_common_options(const JsonValue& args, const McpServerConfig& config, CommonOptions& out, std::string& error) {
  if (!args.is_object()) {
    error = "arguments must be an object";
    return false;
  }
  if (!optional_bool_arg(args, "japanese_punctuation", false, out.japanese_punctuation, error)) return false;
  if (!parse_language(args, out.message_language, error)) return false;
  std::int64_t steps = static_cast<std::int64_t>(config.default_max_steps);
  if (!optional_int_clamped(args, "max_steps", steps, 1, static_cast<std::int64_t>(kMaxStepsCap), steps, error)) {
    return false;
  }
  out.max_steps = static_cast<std::uint64_t>(steps);
  const std::size_t max_mib = std::max<std::size_t>(1, config.heap_limit / kMinHeapWords);
  std::int64_t heap_mib = static_cast<std::int64_t>(max_mib);
  if (!optional_int_clamped(args, "heap_max_mib", heap_mib, 1, static_cast<std::int64_t>(max_mib), heap_mib, error)) {
    return false;
  }
  out.heap_limit = std::min(config.heap_limit, static_cast<std::size_t>(heap_mib) * kMinHeapWords);
  const JsonValue* kb_val = args.find("kb");
  const JsonValue* file_val = args.find("kb_file");
  const bool has_kb = kb_val != nullptr && !kb_val->is_null();
  const bool has_file = file_val != nullptr && !file_val->is_null();
  if (has_kb && has_file) {
    error = "specify either kb or kb_file, not both";
    return false;
  }
  if (!has_kb && !has_file) {
    error = "either kb or kb_file is required";
    return false;
  }
  if (has_kb) {
    if (!kb_val->is_string()) {
      error = "kb must be a string";
      return false;
    }
    out.kb = kb_val->as_string();
    return true;
  }
  if (!file_val->is_string()) {
    error = "kb_file must be a string";
    return false;
  }
  return load_kb_file(file_val->as_string(), config, out, error);
}

McpMachine::McpMachine(const CommonOptions& options, const McpServerConfig& config)
    : out_stream_(&out_buf_), err_stream_(&err_buf_), machine_(Machine::create(options.heap_limit)) {
  Impl& state = engine_impl(*machine_);
  state.std_out = &out_stream_;
  state.std_err = &err_stream_;
  state.disable_stdin = true;
  state.sandbox_no_open = true;
  state.sandbox_no_file_load = true;
  state.allowed_read_dirs = config.allowed_dirs;
  state.step_limit = options.max_steps;
  state.japanese_punct = options.japanese_punctuation;
  if (options.message_language) state.message_lang = *options.message_language;
  state.load_report = [this](std::string_view line) { err_stream_ << line; };
  kb_module_ = state.user_module;
}

Machine::Impl& McpMachine::impl() noexcept { return engine_impl(*machine_); }
const Machine::Impl& McpMachine::impl() const noexcept { return engine_impl(*machine_); }

LoadStatus McpMachine::load_kb(const CommonOptions& options) {
  std::uint32_t mod = impl().user_module;
  const LoadStatus status = load_source(impl(), options.kb, options.kb_dir, options.kb_origin, nullptr, &mod);
  if (status.ok) kb_module_ = mod;
  return status;
}

void McpMachine::attach_stdout_fields(JsonValue& payload) const {
  payload.set("stdout", out_buf_.str());
  payload.set("stderr", err_buf_.str());
  payload.set("stdout_truncated", out_buf_.truncated());
  payload.set("stderr_truncated", err_buf_.truncated());
}

bool McpMachine::is_ja() const noexcept { return impl().message_lang == MessageLanguage::Ja; }
std::uint64_t McpMachine::steps_used() const noexcept { return impl().step_count; }
bool McpMachine::step_limit_hit() const noexcept { return impl().step_limit_hit; }

void McpMachine::reset_steps(std::uint64_t limit) noexcept {
  Impl& state = impl();
  state.step_limit = limit;
  state.step_count = 0;
  state.step_limit_hit = false;
}

NormalizedTerm normalize_term_text(const Machine::Impl& state, std::string_view raw) {
  const std::string_view trimmed = trim_ascii(raw);
  if (trimmed.empty()) return {};
  if (ends_with_full_stop(trimmed, state.japanese_punct, &state.char_conv)) {
    return NormalizedTerm{std::string{trimmed}, trimmed.size()};
  }
  // 合成する終止符は conversion_end 以降に置き、char_conversion で '.' が変換されていても誤変換しない。
  return NormalizedTerm{std::string{trimmed} + "\n.", trimmed.size()};
}

QueryCheck prepare_query(McpMachine& mcp_machine, std::string_view raw) {
  QueryCheck result;
  const std::string_view trimmed = trim_ascii(raw);
  if (trimmed.empty()) {
    result.message = mcp_machine.is_ja() ? "クエリが空です" : "query is empty";
    return result;
  }
  Impl& state = mcp_machine.impl();
  const NormalizedTerm norm = normalize_term_text(state, trimmed);
  result.normalized = norm.text;
  result.conversion_end = norm.conversion_end;
  const std::size_t mark = state.heap.size();
  Reader reader(result.normalized, state.heap, state.operators, current_double_quotes(state), &state.char_conv);
  reader.set_conversion_end(result.conversion_end);
  reader.set_fullwidth(state.japanese_punct);
  const ReadOutcome outcome = reader.single();
  if (state.heap.size() >= mark) state.heap.truncate(mark);
  if (outcome.failure) {
    result.line = outcome.failure->line;
    result.column = outcome.failure->column;
    result.message = message_text(state, syntax_key(outcome.failure->reason));
    return result;
  }
  if (!outcome.term) {
    result.message = mcp_machine.is_ja() ? "クエリを読み取れません" : "could not parse query";
    return result;
  }
  result.ok = true;
  return result;
}

void append_solution_fields(const Machine& machine, const Stop& stop, JsonValue& out) {
  out.set("answer", format_answer(machine, stop));
  JsonValue bindings = JsonValue::object();
  const Impl& state = engine_impl(machine);
  WriteOptions opts;
  opts.quoted = true;
  opts.numbervars = true;
  opts.max_depth = 64;
  opts.fullwidth = state.japanese_punct;
  opts.max_bytes = heap_byte_budget(machine.heap().limit());
  // クエリ変数名を共有しつつ 1 回の write_terms で一括整形し、無関係な未束縛変数同士の _G1 衝突を防ぐ。
  std::vector<VarName> names;
  std::vector<Cell> values;
  names.reserve(stop.bindings.size());
  values.reserve(stop.bindings.size());
  for (const Binding& b : stop.bindings) {
    names.push_back(VarName{b.name, b.variable});
    values.push_back(machine.heap().deref(b.variable));
  }
  const std::vector<std::string> texts = write_terms(machine.heap(), machine.operators(), values, opts, names);
  for (std::size_t i = 0; i < stop.bindings.size(); ++i) bindings.set(stop.bindings[i].name, texts[i]);
  out.set("bindings", std::move(bindings));
}

JsonValue format_exception_json(const Machine& machine, const Stop& stop) {
  const Impl& state = engine_impl(machine);
  WriteOptions opts;
  opts.quoted = true;
  opts.numbervars = true;
  opts.max_depth = 64;
  opts.fullwidth = state.japanese_punct;
  opts.max_bytes = heap_byte_budget(machine.heap().limit());
  const std::string term = write_term(machine.heap(), machine.operators(), stop.exception, opts, {});
  JsonValue err = JsonValue::object();
  // 整形済み term を直接結合し、~q による二重クォートと巨大例外項での format/2 文字リスト展開（GC 下 O(N^2)）を避ける。
  const std::string_view prefix = state.message_lang == MessageLanguage::Ja ? "警告: ゴールは例外を送出しました: "
                                                                            : "Warning: goal raised exception: ";
  err.set("term", term);
  err.set("message", std::string{prefix} + term);
  return err;
}

std::string_view load_failure_status(const McpMachine& mcp_machine) noexcept {
  if (mcp_machine.step_limit_hit()) return "step_limit_exceeded";
  if (mcp_machine.impl().halt_now) return "halted";
  return "load_error";
}

JsonValue load_error_entry(const McpMachine& mcp_machine, const LoadStatus& status) {
  const Impl& state = mcp_machine.impl();
  JsonValue entry = JsonValue::object();
  if (mcp_machine.step_limit_hit()) {
    entry.set("kind", "step_limit_exceeded");
    entry.set("message", mcp_machine.is_ja() ? "読み込み中に推論ステップ上限を超えました"
                                             : "step limit exceeded while loading knowledge base");
    return entry;
  }
  if (state.halt_now) {
    entry.set("kind", "halted");
    entry.set("code", static_cast<std::int64_t>(state.halt_code));
    entry.set("message", mcp_machine.is_ja() ? "読み込み中に halt が呼ばれました"
                                             : "halt was called while loading knowledge base");
    return entry;
  }
  entry.set("kind", state.syntax_diag ? "syntax_error" : "load_error");
  if (state.syntax_diag) {
    entry.set("line", static_cast<std::int64_t>(state.diag_line));
    entry.set("column", static_cast<std::int64_t>(state.diag_column));
  }
  entry.set("message", status.message.empty() ? std::string{mcp_machine.machine().diagnostic()} : status.message);
  return entry;
}

namespace {

void attach_optional_stdout(JsonValue& payload, const McpMachine* mcp_machine) {
  if (mcp_machine != nullptr) {
    mcp_machine->attach_stdout_fields(payload);
    return;
  }
  payload.set("stdout", "");
  payload.set("stderr", "");
  payload.set("stdout_truncated", false);
  payload.set("stderr_truncated", false);
}

JsonValue make_heap_limit_error() {
  JsonValue err = JsonValue::object();
  err.set("kind", "heap_limit_exceeded");
  err.set("message", "heap_limit");
  return err;
}

}  // namespace

JsonValue heap_limit_check_payload(const McpMachine* mcp_machine) {
  JsonValue errors = JsonValue::array();
  errors.push(make_heap_limit_error());
  JsonValue payload = JsonValue::object();
  payload.set("ok", false);
  payload.set("errors", std::move(errors));
  payload.set("warnings", JsonValue::array());
  payload.set("predicates", JsonValue::array());
  payload.set("modules", JsonValue::array());
  attach_optional_stdout(payload, mcp_machine);
  return payload;
}

JsonValue heap_limit_query_payload(std::string_view query, const McpMachine* mcp_machine) {
  JsonValue payload = JsonValue::object();
  payload.set("status", "heap_limit_exceeded");
  payload.set("query", query);
  payload.set("solution_count", static_cast<std::int64_t>(0));
  payload.set("has_more", false);
  payload.set("solutions", JsonValue::array());
  payload.set("steps", static_cast<std::int64_t>(mcp_machine != nullptr ? mcp_machine->steps_used() : 0));
  payload.set("error", make_heap_limit_error());
  attach_optional_stdout(payload, mcp_machine);
  return payload;
}

JsonValue heap_limit_diagnose_payload(std::string_view query, std::string_view mode, const McpMachine* mcp_machine) {
  JsonValue payload = JsonValue::object();
  payload.set("status", "heap_limit_exceeded");
  payload.set("query", query);
  payload.set("mode_used", mode == "what_needs" ? "what_needs" : "why_not");
  const bool ja = mcp_machine != nullptr && mcp_machine->is_ja();
  payload.set("summary", ja ? "ヒープ上限に達したため診断を中断しました。" : "Diagnosis stopped due to heap limit.");
  payload.set("failed_attempts", JsonValue::array());
  payload.set("missing_facts", JsonValue::array());
  payload.set("blocking_negations", JsonValue::array());
  payload.set("trace_truncated", false);
  payload.set("steps", static_cast<std::int64_t>(mcp_machine != nullptr ? mcp_machine->steps_used() : 0));
  payload.set("error", make_heap_limit_error());
  attach_optional_stdout(payload, mcp_machine);
  return payload;
}

JsonValue heap_limit_whatif_payload(std::string_view query, const McpMachine* mcp_machine) {
  JsonValue payload = JsonValue::object();
  payload.set("status", "heap_limit_exceeded");
  payload.set("query", query);
  payload.set("error", make_heap_limit_error());
  attach_optional_stdout(payload, mcp_machine);
  return payload;
}

}  // namespace mosa::mcp
