// Phase A: run_builtin・is_builtin_procedure・neck_static の O(1) テーブル振り分けと境界条件を検証する。

#include "harness.hpp"
#include "machine/builtin_table.hpp"
#include "machine/internal.hpp"
#include "mosa/machine.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa {
struct LgtIo {};
}  // namespace mosa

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
    mosa_test::check(!mosa::is_builtin_procedure(impl, user_id, arity), "user_fast_pred not builtin");
    mosa::Goal goal;
    goal.name = user_id;
    goal.arity = arity;
    mosa_test::check(!mosa::run_builtin(impl, goal), "user_fast_pred bypasses run_builtin");
  }
}

std::uint32_t cell_atom_id(mosa::Cell cell) { return static_cast<std::uint32_t>(cell.raw() >> 3); }

mosa::SuiteSuper fake_suite_super(mosa::Machine& machine, const mosa::LgtIo&, mosa::Cell goal) {
  const auto& impl = mosa::engine_impl(machine);
  const mosa::Cell value = impl.heap.deref(goal);
  if (value.tag() == mosa::Tag::Atom) {
    const std::string_view text = impl.atoms.name(cell_atom_id(value));
    if (text == "ok") return mosa::SuiteSuper::Ok;
    if (text == "no") return mosa::SuiteSuper::No;
  }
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
  mosa_test::check(bound.tag() == mosa::Tag::Atom && impl.atoms.name(cell_atom_id(bound)) == "hello",
                   "plain ^^/1 binds hello");

  mosa::LgtIo io;
  impl.suite_super = &fake_suite_super;
  impl.suite_io = &io;
  impl.suite_self = machine.get();
  mosa_test::check(machine->query("'^^'(ok).").kind == mosa::StopKind::Success, "suite_super Ok succeeds");
  mosa_test::check(machine->query("'^^'(no).").kind == mosa::StopKind::Failure, "suite_super No fails");
  const mosa::Stop skip = machine->query("'^^'(X).");
  mosa_test::check(skip.kind == mosa::StopKind::Success && skip.bindings.size() == 1, "suite_super Skip falls through");
  const mosa::Cell skip_val = impl.heap.deref(skip.bindings[0].variable);
  mosa_test::check(skip_val.tag() == mosa::Tag::Atom && impl.atoms.name(cell_atom_id(skip_val)) == "hello",
                   "suite_super Skip resolves user clause");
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
  for (const std::string_view query : queries) {
    mosa_test::check(machine->query(query).kind == mosa::StopKind::Success, "dollar builtin query: " + std::string{query});
  }
}

}  // namespace

int main() {
  check_table_completeness();
  check_non_builtins_and_neck();
  check_suite_super_hook();
  check_internal_dollar_builtins();
  return mosa_test::failures();
}
