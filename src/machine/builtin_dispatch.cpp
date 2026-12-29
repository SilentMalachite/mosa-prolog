// 組み込み述語の O(1) 振り分け表と基本組み込みの実装。
// 8.2.1 (=)/2 (?term, ?term)、8.2.3 (\=)/2 (?term, ?term): 誤りを投げない。
// 7.8.1 true/0、7.8.2 fail/0・false/0（Cor.2）、7.8.4 (!)/0: 誤りを投げない。
// '^^'/1 はスイート専用のフック（非 ISO、is_builtin_procedure は偽）。
// テスト: tests/pl/unify.pl、tests/pl/control.pl、tests/pl/database.pl、tests/cpp/builtin_dispatch_test.cpp

#include "internal.hpp"

#include "../core/fnv.hpp"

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
  kVar,
  kNonvar,
  kAtom,
  kInteger,
  kFloat,
  kAtomic,
  kCompound,
  kNumber,
  kCallable,
  kGround,
  kAcyclicTerm,
  kIsList,
  kUnifyOccurs,
  kTermLt,
  kTermLe,
  kTermEq,
  kTermGe,
  kTermGt,
  kTermNe,
  kCompare,
  kFunctor,
  kArg,
  kUniv,
  kCopyTerm,
  kTermVariables,
  kNumbervars,
  kCall,
  kNot,
  kOnce,
  kRepeat,
  kForall,
  kIf,
  kHalt,
  kDollarOnce,
  kDollarNot,
  kPhrase,
  kSubsumesTerm,
  kDcgTranslate,
  kQualify,
  kIs,
  kArithEq,
  kArithNe,
  kArithLt,
  kArithLe,
  kArithGt,
  kArithGe,
  kAtomLength,
  kAtomConcat,
  kSubAtom,
  kAtomChars,
  kAtomCodes,
  kCharCode,
  kNumberChars,
  kNumberCodes,
  kAtomNumber,
  kFlags,
  kStatistics,
  kDebugger,
  kDatabase,
  kModuleProp,
  kModuleGoal,
  kLength,
  kSort,
  kSort4,
  kKeysort,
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
    &builtin_var,
    &builtin_nonvar,
    &builtin_atom,
    &builtin_integer,
    &builtin_float,
    &builtin_atomic,
    &builtin_compound,
    &builtin_number,
    &builtin_callable,
    &builtin_ground,
    &builtin_acyclic_term,
    &builtin_is_list,
    &builtin_unify_occurs,
    &builtin_term_lt,
    &builtin_term_le,
    &builtin_term_eq,
    &builtin_term_ge,
    &builtin_term_gt,
    &builtin_term_ne,
    &builtin_compare,
    &builtin_functor,
    &builtin_arg,
    &builtin_univ,
    &builtin_copy_term,
    &builtin_term_variables,
    &builtin_numbervars,
    &builtin_call,
    &builtin_not,
    &builtin_once,
    &builtin_repeat,
    &builtin_forall,
    &builtin_if,
    &builtin_halt,
    &builtin_dollar_once,
    &builtin_dollar_not,
    &run_phrase,
    &run_subsumes_term,
    &run_dcg_translate,
    &builtin_qualify,
    &builtin_is,
    &builtin_arith_eq,
    &builtin_arith_ne,
    &builtin_arith_lt,
    &builtin_arith_le,
    &builtin_arith_gt,
    &builtin_arith_ge,
    &builtin_atom_length,
    &builtin_atom_concat,
    &builtin_sub_atom,
    &builtin_atom_chars,
    &builtin_atom_codes,
    &builtin_char_code,
    &builtin_number_chars,
    &builtin_number_codes,
    &builtin_atom_number,
    &run_flags,
    &run_statistics,
    &run_debugger,
    &run_database,
    &run_module_prop,
    &run_module_goal,
    &builtin_length,
    &builtin_sort,
    &builtin_sort4,
    &builtin_keysort,
    &builtin_format_float,
    &run_format_support,
    &builtin_upcase_atom,
    &builtin_char_width,
    &run_solutions,
    &run_streams,
    &run_char_io,
    &run_byte_io,
    &builtin_with_output_to,
    &run_write,
    &run_read,
    &run_operators,
    &builtin_term_to_atom,
    &run_global_vars,
    &run_cleanup,
});

static_assert(kBuiltinHandlers.size() <= 256);
static_assert(kBuiltinHandlers.size() == static_cast<std::size_t>(kCleanup) + 1);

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
    {"var", 1, kVar},
    {"nonvar", 1, kNonvar},
    {"atom", 1, kAtom},
    {"integer", 1, kInteger},
    {"float", 1, kFloat},
    {"atomic", 1, kAtomic},
    {"compound", 1, kCompound},
    {"number", 1, kNumber},
    {"callable", 1, kCallable},
    {"is_list", 1, kIsList},
    {"ground", 1, kGround},
    {"acyclic_term", 1, kAcyclicTerm},
    {"unify_with_occurs_check", 2, kUnifyOccurs},
    {"@<", 2, kTermLt},
    {"@=<", 2, kTermLe},
    {"==", 2, kTermEq},
    {"@>=", 2, kTermGe},
    {"@>", 2, kTermGt},
    {"\\==", 2, kTermNe},
    {"compare", 3, kCompare},
    {"functor", 3, kFunctor},
    {"arg", 3, kArg},
    {"=..", 2, kUniv},
    {"copy_term", 2, kCopyTerm},
    {"term_variables", 2, kTermVariables},
    {"numbervars", 3, kNumbervars},
    {"\\+", 1, kNot},
    {"once", 1, kOnce},
    {"repeat", 0, kRepeat},
    {"is", 2, kIs},
    {"=:=", 2, kArithEq},
    {"=\\=", 2, kArithNe},
    {"<", 2, kArithLt},
    {"=<", 2, kArithLe},
    {">", 2, kArithGt},
    {">=", 2, kArithGe},
    {"atom_length", 2, kAtomLength},
    {"atom_concat", 3, kAtomConcat},
    {"sub_atom", 5, kSubAtom},
    {"atom_chars", 2, kAtomChars},
    {"atom_codes", 2, kAtomCodes},
    {"char_code", 2, kCharCode},
    {"number_chars", 2, kNumberChars},
    {"number_codes", 2, kNumberCodes},
    {"atom_number", 2, kAtomNumber},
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
    {"forall", 2, kForall},
    {"if", 3, kIf},
    {"phrase", 2, kPhrase},
    {"phrase", 3, kPhrase},
    {"subsumes_term", 2, kSubsumesTerm},
    {"predicate_property", 2, kModuleProp},
    {"length", 2, kLength},
    {"sort", 2, kSort},
    {"sort", 4, kSort4},
    {"keysort", 2, kKeysort},
    {"$format_float", 4, kFormatFloat},
    {"$stream_column", 2, kFormatSupport},
    {"$format_radix", 4, kFormatSupport},
    {"$dcg_translate", 2, kDcgTranslate},
    {"$upcase_atom", 2, kCase},
    {"$char_width", 2, kCharWidth},
    {"$once", 1, kDollarOnce},
    {"$not", 1, kDollarNot},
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
    {"call", 1, kCall},
    {"call", 2, kCall},
    {"call", 3, kCall},
    {"call", 4, kCall},
    {"call", 5, kCall},
    {"call", 6, kCall},
    {"call", 7, kCall},
    {"call", 8, kCall},
    {"halt", 0, kHalt},
    {"halt", 1, kHalt},
    {"^^", 1, kSuiteSuper, false},
});

consteval bool is_control_spec(std::string_view name, std::uint16_t arity) {
  return (name == "catch" && arity == 3) || (name == "throw" && arity == 1) || (name == "," && arity == 2) ||
         (name == ";" && arity == 2) || (name == "->" && arity == 2) || (name == "*->" && arity == 2);
}

// 実行時の範囲外書き込み・重複・null/孤立ハンドラを防ぐため、kBuiltinSpecs と kBuiltinHandlers の整合をコンパイル時に保証する。
consteval bool valid_builtin_specs() {
  if (kBuiltinHandlers[0] != nullptr) return false;
  for (std::size_t s = 1; s < kBuiltinHandlers.size(); ++s) {
    if (kBuiltinHandlers[s] == nullptr) return false;
  }
  std::array<bool, kBuiltinHandlers.size()> used{};
  // 全組合せの文字列比較で定数評価の上限を超えないよう、衝突した組だけ名前とアリティを照合する。
  std::array<const BuiltinSpec*, kBuiltinSpecs.size() * 2> seen{};
  std::size_t control_count = 0;
  for (const BuiltinSpec& spec : kBuiltinSpecs) {
    if (spec.arity >= kBuiltinArityCap) return false;
    const auto slot = static_cast<std::size_t>(spec.handler);
    if (slot >= kBuiltinHandlers.size()) return false;
    if (is_control_spec(spec.name, spec.arity)) {
      if (spec.handler != kNone || !spec.is_proc) return false;
      ++control_count;
    } else {
      if (spec.handler == kNone) return false;
    }
    used[slot] = true;
    std::size_t pos = (fnv1a(spec.name) ^ spec.arity) % seen.size();
    while (seen[pos] != nullptr) {
      if (seen[pos]->arity == spec.arity && seen[pos]->name == spec.name) return false;
      pos = (pos + 1) % seen.size();
    }
    seen[pos] = &spec;
  }
  if (control_count != 6) return false;
  for (std::size_t s = 1; s < used.size(); ++s) {
    if (!used[s]) return false;
  }
  return true;
}

static_assert(valid_builtin_specs());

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
  table.once_atom = machine.atoms.intern("once");
  table.not_atom = machine.atoms.intern("\\+");
}

bool neck_static(const Impl& machine, std::uint32_t name, std::uint16_t arity) {
  // :-/1 は指示、:-/2 は節の首。組込表に無いが assert では静的、clause では非公開の手続きとして扱う。
  // 組込表へ足すと retract の誤り種別や resolve_pred の扱いまで変わるためここで個別に判定する。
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
  // init_builtins 以降に intern された利用者述語は rows の範囲外のため、配列参照なしで即座に抜ける。
  // それ以前のアトム（演算子やモジュール名など）も slot == 0 で抜ける。
  if (goal.name >= table.rows.size() || goal.arity >= kBuiltinArityCap) return false;
  const std::uint8_t slot = table.rows[goal.name].slot[goal.arity];
  if (slot == 0) return false;
  return kBuiltinHandlers[slot](machine, goal);
}

}  // namespace mosa
