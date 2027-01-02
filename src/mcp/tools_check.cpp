#include "tools.hpp"

#include "../codegen/project.hpp"
#include "../machine/internal.hpp"
#include "../module/module.hpp"
#include "mosa/heap_option.hpp"
#include "sandbox.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mosa::mcp {
namespace {

bool is_suppressed_singleton(std::string_view name) noexcept {
  // '_' で始まり 2 文字目が ASCII の変数（例: _Unused）は意図的な未使用として抑止する。
  // 日本語変数（例: _丁）は 2 バイト目が非 ASCII なので警告対象に残す。
  return name.size() >= 2 && name[0] == '_' && static_cast<unsigned char>(name[1]) < 0x80U;
}

std::string predicate_kind(const Predicate& predicate) {
  bool has_fact = false;
  bool has_rule = false;
  for (const Clause& clause : predicate.clauses) {
    if (clause.dead()) continue;
    if (clause.body && clause.body->tag == IrTag::True) has_fact = true;
    else has_rule = true;
  }
  if (has_fact && has_rule) return "mixed";
  if (has_rule) return "rules";
  return "facts";
}

std::string pred_indicator(const Machine::Impl& state, const Predicate& predicate) {
  std::string out;
  if (predicate.module != state.user_module) {
    out = std::string{state.atoms.name(predicate.module)} + ":";
  }
  out += std::string{state.atoms.name(predicate.name)} + "/" + std::to_string(predicate.arity);
  return out;
}

bool is_library_mod(const Machine::Impl& state, std::uint32_t mod_name) {
  const Module* mod = find_module(state, mod_name);
  return mod != nullptr && mod->library;
}

JsonValue collect_predicates(const Machine::Impl& state) {
  JsonValue out = JsonValue::array();
  for (const Predicate& predicate : state.predicates) {
    if (predicate.abolished || predicate.live == 0) continue;
    if (predicate.module == state.system_module || is_library_mod(state, predicate.module)) continue;
    JsonValue item = JsonValue::object();
    item.set("indicator", pred_indicator(state, predicate));
    item.set("module", std::string{state.atoms.name(predicate.module)});
    item.set("clauses", static_cast<std::int64_t>(predicate.live));
    item.set("kind", predicate_kind(predicate));
    item.set("dynamic", predicate.dynamic);
    out.push(std::move(item));
  }
  return out;
}

JsonValue collect_modules(const Machine::Impl& state) {
  JsonValue out = JsonValue::array();
  for (const Module& mod : state.modules) {
    if (mod.name == state.system_module || mod.library) continue;
    out.push(std::string{state.atoms.name(mod.name)});
  }
  return out;
}

void append_structured_warnings(const std::vector<std::string>& lines, std::string_view kind, JsonValue& target) {
  for (const std::string& line : lines) {
    JsonValue item = JsonValue::object();
    item.set("kind", kind);
    item.set("message", line);
    target.push(std::move(item));
  }
}

constexpr std::string_view kInlineKbOrigin = "__mosa_mcp_kb__.pl";

void collect_singletons(Machine::Impl& state, const ReadTerm& read, std::string_view origin, JsonValue& warnings) {
  for (const VarName& var : read.singletons) {
    if (is_suppressed_singleton(var.name)) continue;
    JsonValue item = JsonValue::object();
    item.set("kind", "singleton_variable");
    if (!origin.empty() && origin != kInlineKbOrigin) item.set("file", origin);
    item.set("line", static_cast<std::int64_t>(read.line));
    item.set("column", static_cast<std::int64_t>(read.column));
    item.set("variable", var.name);
    const std::string msg = state.message_lang == MessageLanguage::Ja
                                ? "警告: シングルトン変数 " + var.name
                                : "Warning: singleton variable " + var.name;
    item.set("message", msg);
    warnings.push(std::move(item));
  }
}

void analyze_loaded_kb(Machine::Impl& state, const TranslationLog& log, std::string_view display_origin,
                       JsonValue& errors, JsonValue& warnings) {
  codegen::DisplayNames names;
  names.reserve(log.files.size());
  for (std::size_t i = 0; i < log.files.size(); ++i) {
    if (i == 0 && !display_origin.empty()) names.push_back(std::string{display_origin});
    else names.push_back(log.files[i].key.empty() ? std::string{"<kb>"} : log.files[i].key);
  }
  append_structured_warnings(codegen::export_warnings(state, log, names, false), "undefined_export", errors);
  append_structured_warnings(codegen::export_warnings(state, log, names, true), "undefined_export", warnings);
  append_structured_warnings(codegen::call_warnings(state, log, names), "undefined_call", warnings);
}

}  // namespace

ToolCallResult tool_check_kb(const JsonValue& args, const McpServerConfig& config) {
  CommonOptions opts;
  std::string err;
  if (!parse_common_options(args, config, opts, err)) return {true, err, {}};
  std::unique_ptr<McpMachine> mcp_machine;
  try {
    mcp_machine = std::make_unique<McpMachine>(opts, config);
    Machine::Impl& state = mcp_machine->impl();
    JsonValue errors = JsonValue::array();
    JsonValue warnings = JsonValue::array();
    TranslationLog log;
    // check_kb では mosac 向けのエラー抑止やディレクティブスキップを無効化し、通常実行と同一基準で検証する。
    log.observe_only = true;
    struct TermHookGuard {
      Machine::Impl& s;
      ~TermHookGuard() { s.term_hook = nullptr; }
    } hook_guard{state};
    state.term_hook = [&state, &log, &warnings](const ReadTerm& read, std::string_view origin) {
      // library(...) 経由で読み込まれたファイル（内部 include を含む）はユーザー KB のシングルトン警告から除外する。
      if (log.current < log.files.size() && log.files[log.current].library) return false;
      collect_singletons(state, read, origin, warnings);
      return false;
    };
    const bool inline_kb = opts.kb_origin.empty();
    if (inline_kb) opts.kb_origin = std::string{kInlineKbOrigin};
    LoadStatus status;
    {
      codegen::TranslationScope scope(state, log);
      status = mcp_machine->load_kb(opts);
    }
    state.term_hook = nullptr;
    if (!status.ok) {
      errors.push(load_error_entry(*mcp_machine, status));
    } else {
      analyze_loaded_kb(state, log, inline_kb ? std::string_view{"<kb>"} : std::string_view{}, errors, warnings);
    }
    JsonValue payload = JsonValue::object();
    payload.set("ok", errors.as_array().empty());
    payload.set("errors", std::move(errors));
    payload.set("warnings", std::move(warnings));
    payload.set("predicates", collect_predicates(state));
    payload.set("modules", collect_modules(state));
    mcp_machine->attach_stdout_fields(payload);
    return {false, {}, std::move(payload)};
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    return {false, {}, heap_limit_check_payload(mcp_machine.get())};
  }
}

}  // namespace mosa::mcp
