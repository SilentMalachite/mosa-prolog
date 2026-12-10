// Phase A: run_builtin・is_builtin_procedure・neck_static の O(1) テーブル振り分けと境界条件を検証する。

#include "harness.hpp"
#include "machine/builtin_table.hpp"
#include "machine/internal.hpp"
#include "machine/lgt_io.hpp"
#include "mosa/cell.hpp"
#include "mosa/machine.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

bool is_control_syntax(std::string_view name, std::uint16_t arity) {
  return (name == "catch" && arity == 3) || (name == "throw" && arity == 1) || (name == "," && arity == 2) ||
         (name == ";" && arity == 2) || (name == "->" && arity == 2) || (name == "*->" && arity == 2);
}

void check_table_completeness() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const auto all = mosa::builtin_procedures();
  mosa_test::check(all.size() == 180, "builtin_procedures returns 180 procedures, got " + std::to_string(all.size()));
  for (const mosa::BuiltinPi& item : all) {
    const auto id = impl.atoms.intern(item.name);
    const std::string label = std::string{item.name} + "/" + std::to_string(item.arity);
    mosa_test::check(id < impl.builtins.rows.size(), label + ": pre-interned in builtins.rows");
    mosa_test::check(item.arity < mosa::kBuiltinArityCap, label + ": arity within table cap");
    mosa_test::check(mosa::is_builtin_procedure(impl, id, item.arity), label + ": is_builtin_procedure");
    const std::uint8_t slot = impl.builtins.rows[id].slot[item.arity];
    if (is_control_syntax(item.name, item.arity)) {
      mosa_test::check(slot == 0, label + ": control syntax keeps slot == 0");
    } else {
      mosa_test::check(slot != 0, label + ": runnable builtin has non-zero slot");
    }
  }
}

void check_non_builtins_and_neck() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const auto neck = impl.atoms.intern(":-");
  mosa_test::check(mosa::neck_static(impl, neck, 1), ":-/1 is neck_static");
  mosa_test::check(mosa::neck_static(impl, neck, 2), ":-/2 is neck_static");
  mosa_test::check(!mosa::neck_static(impl, neck, 0), ":-/0 is not neck_static");
  mosa_test::check(!mosa::neck_static(impl, neck, 3), ":-/3 is not neck_static");
  mosa_test::check(!mosa::is_builtin_procedure(impl, neck, 1), ":-/1 is not builtin procedure");
  mosa_test::check(!mosa::is_builtin_procedure(impl, neck, 2), ":-/2 is not builtin procedure");
  for (const std::uint16_t arity : {std::uint16_t{1}, std::uint16_t{2}}) {
    mosa::Goal goal;
    goal.name = neck;
    goal.arity = arity;
    mosa_test::check(!mosa::run_builtin(impl, goal), ":-/" + std::to_string(arity) + " bypasses run_builtin");
  }

  const std::array<std::pair<std::string_view, std::uint16_t>, 6> non_builtins = {{
      {"call", 0},
      {"call", 9},
      {"halt", 2},
      {"length", 3},
      {"is", 3},
      {"true", 1},
  }};
  for (const auto& [name, arity] : non_builtins) {
    const auto id = impl.atoms.intern(name);
    const std::string label = std::string{name} + "/" + std::to_string(arity);
    mosa_test::check(!mosa::is_builtin_procedure(impl, id, arity), label + ": not a builtin procedure");
    mosa::Goal goal;
    goal.name = id;
    goal.arity = arity;
    mosa_test::check(!mosa::run_builtin(impl, goal), label + ": run_builtin returns false");
  }

  const auto user_id = impl.atoms.intern("user_fast_pred");
  mosa_test::check(user_id >= impl.builtins.rows.size(), "user atom exceeds builtins.rows");
  for (std::uint16_t arity = 0; arity <= 10; ++arity) {
    mosa_test::check(!mosa::neck_static(impl, user_id, arity), "user_fast_pred not neck_static");
    mosa_test::check(!mosa::is_builtin_procedure(impl, user_id, arity), "user_fast_pred not builtin");
    mosa::Goal goal;
    goal.name = user_id;
    goal.arity = arity;
    mosa_test::check(!mosa::run_builtin(impl, goal), "user_fast_pred bypasses run_builtin");
  }
}

bool is_atom_named(mosa::Machine::Impl& impl, mosa::Cell cell, std::string_view name) {
  return cell.raw() == impl.heap.atom(impl.atoms.intern(name)).raw();
}

mosa::SuiteSuper fake_suite_super(mosa::Machine& machine, const mosa::LgtIo&, mosa::Cell goal) {
  auto& impl = mosa::engine_impl(machine);
  const mosa::Cell value = impl.heap.deref(goal);
  if (is_atom_named(impl, value, "ok")) return mosa::SuiteSuper::Ok;
  if (is_atom_named(impl, value, "no")) return mosa::SuiteSuper::No;
  return mosa::SuiteSuper::Skip;
}

void check_suite_super_hook() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const auto super_id = impl.atoms.intern("^^");
  mosa_test::check(super_id < impl.builtins.rows.size(), "^^ pre-interned in builtins.rows");
  mosa_test::check(impl.builtins.rows[super_id].slot[1] != 0, "^^/1 has suite_super slot");
  mosa_test::check(!mosa::is_builtin_procedure(impl, super_id, 1), "^^/1 is not builtin procedure");

  mosa_test::check(machine->load_program("'^^'(hello).\n").ok, "load user ^^/1 clause");
  const mosa::Stop plain = machine->query("'^^'(X).");
  mosa_test::check(plain.kind == mosa::StopKind::Success && plain.bindings.size() == 1, "plain ^^/1 succeeds");
  const mosa::Cell bound = impl.heap.deref(plain.bindings[0].variable);
  mosa_test::check(is_atom_named(impl, bound, "hello"), "plain ^^/1 binds hello");

  mosa::LgtIo io;
  impl.suite_super = &fake_suite_super;
  impl.suite_io = &io;
  impl.suite_self = machine.get();
  mosa_test::check(machine->query("'^^'(ok).").kind == mosa::StopKind::Success, "suite_super Ok succeeds");
  mosa_test::check(machine->query("'^^'(no).").kind == mosa::StopKind::Failure, "suite_super No fails");
  const mosa::Stop skip = machine->query("'^^'(X).");
  mosa_test::check(skip.kind == mosa::StopKind::Success && skip.bindings.size() == 1, "suite_super Skip falls through");
  const mosa::Cell skip_val = impl.heap.deref(skip.bindings[0].variable);
  mosa_test::check(is_atom_named(impl, skip_val, "hello"), "suite_super Skip resolves user clause");
}

void check_internal_dollar_builtins() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const std::array<std::pair<std::string_view, std::uint16_t>, 9> dollars = {{
      {"$call_cleanup", 2},
      {"$format_float", 4},
      {"$stream_column", 2},
      {"$format_radix", 4},
      {"$dcg_translate", 2},
      {"$upcase_atom", 2},
      {"$char_width", 2},
      {"$once", 1},
      {"$not", 1},
  }};
  for (const auto& [name, arity] : dollars) {
    const auto id = impl.atoms.intern(name);
    const std::string label = std::string{name} + "/" + std::to_string(arity);
    mosa_test::check(mosa::is_builtin_procedure(impl, id, arity), label + ": is builtin");
    mosa_test::check(id < impl.builtins.rows.size() && impl.builtins.rows[id].slot[arity] != 0,
                     label + ": has dispatch slot");
  }
  const std::array<std::string_view, 9> queries = {{
      "'$call_cleanup'(true, true).",
      "'$format_float'(f, 2, 1.5, '1.50').",
      "'$stream_column'(user_output, C), integer(C).",
      "'$format_radix'(255, 16, upper, 'FF').",
      "'$dcg_translate'((a --> [1]), Clause), nonvar(Clause).",
      "'$upcase_atom'(abc, 'ABC').",
      "'$char_width'(97, 1).",
      "'$once'(true).",
      "'$not'(fail).",
  }};
  mosa_test::check(impl.builtins.once_atom == impl.atoms.intern("once"), "once_atom pre-interned");
  mosa_test::check(impl.builtins.not_atom == impl.atoms.intern("\\+"), "not_atom pre-interned");
  for (const std::string_view query : queries) {
    mosa_test::check(machine->query(query).kind == mosa::StopKind::Success, "dollar builtin query: " + std::string{query});
  }
}

void check_direct_handlers() {
  // 計 64 個の直結ハンドラ（builtin_* 61 個と単機能 run_* 3 個）の宣言・定義が揃っていることをコンパイルとリンクで確認する。
  const std::array<mosa::BuiltinFn, 64> fns = {{
      &mosa::builtin_is,           &mosa::builtin_arith_eq,     &mosa::builtin_arith_ne,     &mosa::builtin_arith_lt,
      &mosa::builtin_arith_le,     &mosa::builtin_arith_gt,     &mosa::builtin_arith_ge,     &mosa::builtin_var,
      &mosa::builtin_nonvar,       &mosa::builtin_atom,         &mosa::builtin_integer,      &mosa::builtin_float,
      &mosa::builtin_atomic,       &mosa::builtin_compound,     &mosa::builtin_number,       &mosa::builtin_callable,
      &mosa::builtin_ground,       &mosa::builtin_acyclic_term, &mosa::builtin_is_list,      &mosa::builtin_unify_occurs,
      &mosa::builtin_term_lt,      &mosa::builtin_term_le,      &mosa::builtin_term_eq,      &mosa::builtin_term_ge,
      &mosa::builtin_term_gt,      &mosa::builtin_term_ne,      &mosa::builtin_compare,      &mosa::builtin_functor,
      &mosa::builtin_arg,          &mosa::builtin_univ,         &mosa::builtin_copy_term,    &mosa::builtin_term_variables,
      &mosa::builtin_numbervars,   &mosa::builtin_length,       &mosa::builtin_sort,         &mosa::builtin_sort4,
      &mosa::builtin_keysort,      &mosa::builtin_call,         &mosa::builtin_not,          &mosa::builtin_once,
      &mosa::builtin_repeat,       &mosa::builtin_forall,       &mosa::builtin_if,           &mosa::builtin_halt,
      &mosa::builtin_dollar_once,  &mosa::builtin_dollar_not,   &mosa::builtin_atom_length,  &mosa::builtin_atom_concat,
      &mosa::builtin_sub_atom,     &mosa::builtin_atom_chars,   &mosa::builtin_atom_codes,   &mosa::builtin_char_code,
      &mosa::builtin_number_chars, &mosa::builtin_number_codes, &mosa::builtin_atom_number,  &mosa::run_phrase,
      &mosa::run_subsumes_term,    &mosa::run_dcg_translate,    &mosa::builtin_format_float, &mosa::builtin_upcase_atom,
      &mosa::builtin_char_width,   &mosa::builtin_term_to_atom, &mosa::builtin_with_output_to, &mosa::builtin_qualify,
  }};
  for (const mosa::BuiltinFn fn : fns) mosa_test::check(fn != nullptr, "direct handler non-null");

  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const std::array<std::pair<std::string_view, std::uint16_t>, 64> distinct = {{
      {"is", 2},          {"=:=", 2},         {"=\\=", 2},       {"<", 2},           {"=<", 2},
      {">", 2},           {">=", 2},          {"var", 1},        {"nonvar", 1},      {"atom", 1},
      {"integer", 1},     {"float", 1},       {"atomic", 1},     {"compound", 1},    {"number", 1},
      {"callable", 1},    {"ground", 1},      {"acyclic_term", 1}, {"is_list", 1},   {"unify_with_occurs_check", 2},
      {"@<", 2},          {"@=<", 2},         {"==", 2},         {"@>=", 2},         {"@>", 2},
      {"\\==", 2},        {"compare", 3},     {"functor", 3},    {"arg", 3},         {"=..", 2},
      {"copy_term", 2},   {"term_variables", 2}, {"numbervars", 3}, {"length", 2},   {"sort", 2},
      {"sort", 4},        {"keysort", 2},     {"call", 1},       {"\\+", 1},         {"once", 1},
      {"repeat", 0},      {"forall", 2},      {"if", 3},         {"halt", 0},        {"$once", 1},
      {"$not", 1},        {"atom_length", 2}, {"atom_concat", 3}, {"sub_atom", 5},   {"atom_chars", 2},
      {"atom_codes", 2},  {"char_code", 2},   {"number_chars", 2}, {"number_codes", 2}, {"atom_number", 2},
      {"phrase", 2},      {"subsumes_term", 2}, {"$dcg_translate", 2}, {"$format_float", 4}, {"$upcase_atom", 2},
      {"$char_width", 2}, {"term_to_atom", 2}, {"with_output_to", 2}, {":", 2},
  }};
  std::array<bool, 256> seen{};
  for (const auto& [name, arity] : distinct) {
    const auto id = impl.atoms.intern(name);
    const std::string label = std::string{name} + "/" + std::to_string(arity);
    mosa_test::check(id < impl.builtins.rows.size(), label + ": pre-interned");
    mosa_test::check(arity < mosa::kBuiltinArityCap, label + ": arity within table cap");
    if (id >= impl.builtins.rows.size() || arity >= mosa::kBuiltinArityCap) continue;
    const std::uint8_t slot = impl.builtins.rows[id].slot[arity];
    mosa_test::check(slot != 0 && !seen[slot], label + ": has unique direct slot");
    seen[slot] = true;
  }
}

void check_shared_direct_slots() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const auto slot_of = [&impl](std::string_view name, std::uint16_t arity) -> std::uint8_t {
    const auto id = impl.atoms.intern(name);
    if (id >= impl.builtins.rows.size() || arity >= mosa::kBuiltinArityCap) return 0;
    return impl.builtins.rows[id].slot[arity];
  };
  const std::uint8_t call_slot = slot_of("call", 1);
  mosa_test::check(call_slot != 0, "call/1 has direct slot");
  for (std::uint16_t arity = 2; arity <= 8; ++arity) {
    mosa_test::check(slot_of("call", arity) == call_slot,
                     "call/" + std::to_string(arity) + " shares slot with call/1");
  }
  const std::uint8_t halt_slot = slot_of("halt", 0);
  mosa_test::check(halt_slot != 0 && slot_of("halt", 1) == halt_slot, "halt/1 shares slot with halt/0");
  const std::uint8_t phrase_slot = slot_of("phrase", 2);
  mosa_test::check(phrase_slot != 0 && slot_of("phrase", 3) == phrase_slot, "phrase/3 shares slot with phrase/2");
  const std::uint8_t fail_slot = slot_of("fail", 0);
  mosa_test::check(fail_slot != 0 && slot_of("false", 0) == fail_slot, "false/0 shares slot with fail/0");
}

void check_preinterned_high_arity() {
  auto machine = mosa::Machine::create();
  auto& impl = mosa::engine_impl(*machine);
  const auto call_id = impl.atoms.intern("call");
  mosa_test::check(call_id < impl.builtins.rows.size(), "call pre-interned in builtins.rows");
  const std::array<std::uint16_t, 8> arities{
      0, 9, 15, 16, 31, 32, mosa::kMaxFunctorArity, std::numeric_limits<std::uint16_t>::max(),
  };
  for (const std::uint16_t arity : arities) {
    const std::string label = "call/" + std::to_string(arity);
    mosa_test::check(!mosa::is_builtin_procedure(impl, call_id, arity), label + ": not a builtin procedure");
    mosa_test::check(!mosa::neck_static(impl, call_id, arity), label + ": not neck_static");
    mosa::Goal goal;
    goal.name = call_id;
    goal.arity = arity;
    mosa_test::check(!mosa::run_builtin(impl, goal), label + ": run_builtin returns false");
  }
}

}  // namespace

int main() {
  check_table_completeness();
  check_non_builtins_and_neck();
  check_preinterned_high_arity();
  check_suite_super_hook();
  check_internal_dollar_builtins();
  check_direct_handlers();
  check_shared_direct_slots();
  return mosa_test::failures();
}
