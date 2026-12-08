#include "internal.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace mosa {
namespace {

// 節の ^^ は判定器を通らない。ここで閉じないと put_byte/1 がバイナリへ書いて成功する。
bool builtin_suite_super(Impl& machine, const Goal& goal) {
  if (machine.suite_super == nullptr || machine.suite_self == nullptr || machine.suite_io == nullptr) return false;
  const SuiteSuper code = machine.suite_super(*machine.suite_self, *machine.suite_io, goal.arg(machine, 0));
  if (code == SuiteSuper::Skip) return false;
  if (code == SuiteSuper::Ok) machine.ip = goal.cont;
  else machine.failed = true;
  return true;
}

bool builtin_unify(Impl& machine, const Goal& goal) {
  if (!do_unify(machine, goal.arg(machine, 0), goal.arg(machine, 1))) machine.failed = true;
  else machine.ip = goal.cont;
  return true;
}

bool builtin_not_unifiable(Impl& machine, const Goal& goal) {
  const auto heap_mark = machine.heap.size();
  const auto trail_mark = machine.trail.slots.size();
  const auto extras_mark = machine.extras.size();
  if (do_unify(machine, goal.arg(machine, 0), goal.arg(machine, 1))) {
    restore_state(machine, heap_mark, trail_mark, extras_mark);
    machine.failed = true;
  } else {
    machine.ip = goal.cont;
  }
  return true;
}

bool builtin_true(Impl& machine, const Goal& goal) {
  machine.ip = goal.cont;
  return true;
}

bool builtin_fail(Impl& machine, const Goal&) {
  machine.failed = true;
  return true;
}

bool builtin_cut(Impl& machine, const Goal& goal) {
  trim_stack(machine, goal.cut);
  machine.ip = goal.cont;
  return true;
}

enum HandlerId : std::uint8_t {
  kNone = 0,
  kSuiteSuper,
  kUnify,
  kNotUnifiable,
  kTrue,
  kFail,
  kCut,
  kConsult,
  kLoadGoal,
  kTypes,
  kOrder,
  kTerms,
  kControl,
  kPhrase,
  kSubsumesTerm,
  kDcgTranslate,
  kQualify,
  kArith,
  kAtoms,
  kFlags,
  kStatistics,
  kDebugger,
  kDatabase,
  kModuleProp,
  kModuleGoal,
  kLists,
  kFormatFloat,
  kFormatSupport,
  kCase,
  kCharWidth,
  kSolutions,
  kStreams,
  kCharIo,
  kByteIo,
  kWithOutput,
  kWrite,
  kRead,
  kOperators,
  kTermText,
  kGlobalVars,
  kCleanup,
};

// HandlerId と 1 対 1 に対応するハンドラ配列。slot の 1 バイトで直接引く。
constexpr auto kBuiltinHandlers = std::to_array<BuiltinFn>({
    nullptr,
    &builtin_suite_super,
    &builtin_unify,
    &builtin_not_unifiable,
    &builtin_true,
    &builtin_fail,
    &builtin_cut,
    &run_consult,
    &run_load_goal,
    &run_types,
    &run_order,
    &run_terms,
    &run_control,
    &run_phrase,
    &run_subsumes_term,
    &run_dcg_translate,
    &run_qualify,
    &run_arith,
    &run_atoms,
    &run_flags,
    &run_statistics,
    &run_debugger,
    &run_database,
    &run_module_prop,
    &run_module_goal,
    &run_lists,
    &run_format_float,
    &run_format_support,
    &run_case,
    &run_char_width,
    &run_solutions,
    &run_streams,
    &run_char_io,
    &run_byte_io,
    &run_with_output,
    &run_write,
    &run_read,
    &run_operators,
    &run_term_text,
    &run_global_vars,
    &run_cleanup,
});

static_assert(kBuiltinHandlers.size() <= 256);

struct BuiltinSpec {
  std::string_view name;
  std::uint16_t arity;
  HandlerId handler;
  bool is_proc = true;
};

// 組み込み述語とフックの単一ソース。init_builtins と builtin_procedures の両方をこの表から駆動する。
// 制御構文 6 種は compile_goal と launch が先に取るため handler は kNone のまま is_proc だけ立てる。
// reexport/1,2 は指令だけなのでここへ置かない。^^/1 はスイート専用フックで is_proc は偽。
constexpr auto kBuiltinSpecs = std::to_array<BuiltinSpec>({
    {"=", 2, kUnify},
    {"\\=", 2, kNotUnifiable},
    {"true", 0, kTrue},
    {"fail", 0, kFail},
    {"false", 0, kFail},
    {"consult", 1, kConsult},
    {"use_module", 1, kLoadGoal},
    {"use_module", 2, kLoadGoal},
    {"ensure_loaded", 1, kLoadGoal},
    {"!", 0, kCut},
    {"var", 1, kTypes},
    {"nonvar", 1, kTypes},
    {"atom", 1, kTypes},
    {"integer", 1, kTypes},
    {"float", 1, kTypes},
    {"atomic", 1, kTypes},
    {"compound", 1, kTypes},
    {"number", 1, kTypes},
    {"callable", 1, kTypes},
    {"is_list", 1, kTypes},
    {"ground", 1, kTypes},
    {"acyclic_term", 1, kTypes},
    {"unify_with_occurs_check", 2, kTypes},
    {"@<", 2, kOrder},
    {"@=<", 2, kOrder},
    {"==", 2, kOrder},
    {"@>=", 2, kOrder},
    {"@>", 2, kOrder},
    {"\\==", 2, kOrder},
    {"compare", 3, kOrder},
    {"functor", 3, kTerms},
    {"arg", 3, kTerms},
    {"=..", 2, kTerms},
    {"copy_term", 2, kTerms},
    {"term_variables", 2, kTerms},
    {"numbervars", 3, kTerms},
    {"\\+", 1, kControl},
    {"once", 1, kControl},
    {"repeat", 0, kControl},
    {"is", 2, kArith},
    {"=:=", 2, kArith},
    {"=\\=", 2, kArith},
    {"<", 2, kArith},
    {"=<", 2, kArith},
    {">", 2, kArith},
    {">=", 2, kArith},
    {"atom_length", 2, kAtoms},
    {"atom_concat", 3, kAtoms},
    {"sub_atom", 5, kAtoms},
    {"atom_chars", 2, kAtoms},
    {"atom_codes", 2, kAtoms},
    {"char_code", 2, kAtoms},
    {"number_chars", 2, kAtoms},
    {"number_codes", 2, kAtoms},
    {"atom_number", 2, kAtoms},
    {"current_prolog_flag", 2, kFlags},
    {"set_prolog_flag", 2, kFlags},
    {"asserta", 1, kDatabase},
    {"assertz", 1, kDatabase},
    {"retract", 1, kDatabase},
    {"retractall", 1, kDatabase},
    {"abolish", 1, kDatabase},
    {"clause", 2, kDatabase},
    {"current_predicate", 1, kDatabase},
    {"findall", 3, kSolutions},
    {"findall", 4, kSolutions},
    {"open", 3, kStreams},
    {"open", 4, kStreams},
    {"open_string", 2, kStreams},
    {"close", 1, kStreams},
    {"close", 2, kStreams},
    {"flush_output", 0, kStreams},
    {"flush_output", 1, kStreams},
    {"current_input", 1, kStreams},
    {"current_output", 1, kStreams},
    {"set_input", 1, kStreams},
    {"set_output", 1, kStreams},
    {"stream_property", 2, kStreams},
    {"at_end_of_stream", 0, kStreams},
    {"at_end_of_stream", 1, kStreams},
    {"set_stream_position", 2, kStreams},
    {"get_char", 1, kCharIo},
    {"get_char", 2, kCharIo},
    {"get_code", 1, kCharIo},
    {"get_code", 2, kCharIo},
    {"peek_char", 1, kCharIo},
    {"peek_char", 2, kCharIo},
    {"peek_code", 1, kCharIo},
    {"peek_code", 2, kCharIo},
    {"put_char", 1, kCharIo},
    {"put_char", 2, kCharIo},
    {"put_code", 1, kCharIo},
    {"put_code", 2, kCharIo},
    {"nl", 0, kCharIo},
    {"nl", 1, kCharIo},
    {"get_byte", 1, kByteIo},
    {"get_byte", 2, kByteIo},
    {"peek_byte", 1, kByteIo},
    {"peek_byte", 2, kByteIo},
    {"put_byte", 1, kByteIo},
    {"put_byte", 2, kByteIo},
    {"tab", 1, kCharIo},
    {"tab", 2, kCharIo},
    {"read_term", 2, kRead},
    {"read_term", 3, kRead},
    {"read", 1, kRead},
    {"read", 2, kRead},
    {"write_term", 2, kWrite},
    {"write_term", 3, kWrite},
    {"write", 1, kWrite},
    {"write", 2, kWrite},
    {"writeq", 1, kWrite},
    {"writeq", 2, kWrite},
    {"write_canonical", 1, kWrite},
    {"write_canonical", 2, kWrite},
    {"print", 1, kWrite},
    {"print", 2, kWrite},
    {"term_to_atom", 2, kTermText},
    {"nb_setval", 2, kGlobalVars},
    {"nb_getval", 2, kGlobalVars},
    {"setup_call_cleanup", 3, kCleanup},
    {"$call_cleanup", 2, kCleanup},
    {"with_output_to", 2, kWithOutput},
    {"op", 3, kOperators},
    {"current_op", 3, kOperators},
    {"char_conversion", 2, kOperators},
    {"current_char_conversion", 2, kOperators},
    {"bagof", 3, kSolutions},
    {"setof", 3, kSolutions},
    {"catch", 3, kNone},
    {"throw", 1, kNone},
    {",", 2, kNone},
    {";", 2, kNone},
    {"->", 2, kNone},
    {"*->", 2, kNone},
    {":", 2, kQualify},
    {"current_module", 1, kModuleProp},
    {"strip_module", 3, kModuleGoal},
    {"context_module", 1, kModuleGoal},
    {"module_property", 2, kModuleGoal},
    {"import", 1, kModuleGoal},
    {"forall", 2, kControl},
    {"if", 3, kControl},
    {"phrase", 2, kPhrase},
    {"phrase", 3, kPhrase},
    {"subsumes_term", 2, kSubsumesTerm},
    {"predicate_property", 2, kModuleProp},
    {"length", 2, kLists},
    {"sort", 2, kLists},
    {"sort", 4, kLists},
    {"keysort", 2, kLists},
    {"$format_float", 4, kFormatFloat},
    {"$stream_column", 2, kFormatSupport},
    {"$format_radix", 4, kFormatSupport},
    {"$dcg_translate", 2, kDcgTranslate},
    {"$upcase_atom", 2, kCase},
    {"$char_width", 2, kCharWidth},
    {"$once", 1, kControl},
    {"$not", 1, kControl},
    {"garbage_collect", 0, kStatistics},
    {"statistics", 2, kStatistics},
    {"trace", 0, kDebugger},
    {"notrace", 0, kDebugger},
    {"debug", 0, kDebugger},
    {"nodebug", 0, kDebugger},
    {"spy", 1, kDebugger},
    {"nospy", 1, kDebugger},
    {"nospyall", 0, kDebugger},
    {"leash", 1, kDebugger},
    {"debugging", 0, kDebugger},
    {"call", 1, kControl},
    {"call", 2, kControl},
    {"call", 3, kControl},
    {"call", 4, kControl},
    {"call", 5, kControl},
    {"call", 6, kControl},
    {"call", 7, kControl},
    {"call", 8, kControl},
    {"halt", 0, kControl},
    {"halt", 1, kControl},
    {"^^", 1, kSuiteSuper, false},
});

}  // namespace

void init_builtins(Impl& machine) {
  BuiltinTable& table = machine.builtins;
  table.rows.clear();
  table.neck_atom = machine.atoms.intern(":-");
  for (const BuiltinSpec& spec : kBuiltinSpecs) {
    const std::uint32_t id = machine.atoms.intern(spec.name);
    if (id >= table.rows.size()) table.rows.resize(static_cast<std::size_t>(id) + 1);
    BuiltinAtomRow& row = table.rows[id];
    row.slot[spec.arity] = static_cast<std::uint8_t>(spec.handler);
    if (spec.is_proc) {
      row.proc_mask = static_cast<std::uint16_t>(row.proc_mask | (1u << spec.arity));
    }
  }
}

bool neck_static(const Impl& machine, std::uint32_t name, std::uint16_t arity) {
  // :-/1 は指示、:-/2 は節の首。組込表に無いが assert では静的。
  // 表へ足すと retract と clause の誤り種別まで変わる。
  return name == machine.builtins.neck_atom && (arity == 1 || arity == 2);
}

bool is_builtin_procedure(const Impl& machine, std::uint32_t name, std::uint16_t arity) {
  const BuiltinTable& table = machine.builtins;
  if (name >= table.rows.size() || arity >= kBuiltinArityCap) return false;
  return (table.rows[name].proc_mask & (1u << arity)) != 0;
}

std::vector<BuiltinPi> builtin_procedures() {
  std::vector<BuiltinPi> all;
  all.reserve(kBuiltinSpecs.size());
  for (const BuiltinSpec& spec : kBuiltinSpecs) {
    if (spec.is_proc) all.push_back(BuiltinPi{spec.name, spec.arity});
  }
  return all;
}

bool run_builtin(Impl& machine, const Goal& goal) {
  const BuiltinTable& table = machine.builtins;
  // 利用者述語は事前 intern 済みの組み込みアトム範囲外なので、配列参照なしで即座に抜ける。
  if (goal.name >= table.rows.size() || goal.arity >= kBuiltinArityCap) return false;
  const std::uint8_t slot = table.rows[goal.name].slot[goal.arity];
  if (slot == 0) return false;
  return kBuiltinHandlers[slot](machine, goal);
}

}  // namespace mosa
