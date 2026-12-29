// モジュール表と述語の解決（SPEC 第5節、ADR 0006）。system の組み込みは run_builtin が先に引く。
#include "module.hpp"

#include "../machine/internal.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace mosa {

namespace {

const Import* find_import(const Module& module, std::uint32_t name, std::uint16_t arity) {
  for (const Import& item : module.imports) {
    if (item.alias == name && item.arity == arity) return &item;
  }
  return nullptr;
}

}  // namespace

PredKey export_target(const Module& module, const Export& exported) {
  if (exported.from == module.name) {
    if (const Import* item = find_import(module, exported.from_name, exported.arity)) {
      return PredKey{item->from, item->name, item->arity};
    }
  }
  return PredKey{exported.from, exported.from_name, exported.arity};
}

void install_modules(Impl& machine) {
  machine.user_module = machine.atoms.intern("user");
  machine.system_module = machine.atoms.intern("system");
  Module system;
  system.name = machine.system_module;
  system.default_import = machine.system_module;
  machine.modules.push_back(std::move(system));
  Module user;
  user.name = machine.user_module;
  user.default_import = machine.system_module;
  machine.modules.push_back(std::move(user));
  machine.load_module = machine.user_module;
}

const Module* find_module(const Impl& machine, std::uint32_t name) {
  for (const Module& module : machine.modules) {
    if (module.name == name) return &module;
  }
  return nullptr;
}

Module* find_module(Impl& machine, std::uint32_t name) {
  for (Module& module : machine.modules) {
    if (module.name == name) return &module;
  }
  return nullptr;
}

// 表の索引で引く（ADR 0018）。表をなめると、呼び出しのたびに述語の数だけかかった（レビュー M25）。
Predicate* find_pred(Impl& machine, PredKey key) { return machine.predicates.find(key); }

const Predicate* find_pred(const Impl& machine, PredKey key) { return machine.predicates.find(key); }

Predicate& add_predicate(Impl& machine, Predicate made) {
  made.serial = ++machine.pred_serial;
  made.defined_at = made.serial;
  return machine.predicates.add(std::move(made));
}

// 番号は serial と同じ数から取るので、定義の始まりどうしも枠の作成とも重ならず、読み込みの始めの pred_serial と
// 比べれば読み込みの間に始めた定義かがわかる。serial は振り直さないので、表の昇順（M18）は崩れない。
void begin_definition(Impl& machine, Predicate& predicate, bool by_goal) {
  predicate.defined_at = ++machine.pred_serial;
  predicate.defined_by_goal = by_goal;
  predicate.text_clause_at = 0;
  // ゴールが始めた定義はどのファイルのテキストでもない。読み直しはそれを消さない（ADR 0020）。
  if (by_goal) predicate.source_file = 0;
}

// 表は serial の昇順なので二分探索で引く。current_predicate/1 のやり直しごとに表をなめない。
const Predicate* pred_by_serial(const Impl& machine, std::size_t serial) {
  const auto found = std::ranges::lower_bound(machine.predicates, serial, {}, &Predicate::serial);
  if (found == machine.predicates.end() || found->serial != serial) return nullptr;
  return &*found;
}

ResolvedPred resolve_pred(Impl& machine, std::uint32_t context, std::uint32_t name, std::uint16_t arity) {
  if (is_builtin_procedure(machine, name, arity)) return {nullptr, name};
  return resolve_user(machine, context, name, arity);
}

ResolvedPred resolve_user(Impl& machine, std::uint32_t context, std::uint32_t name, std::uint16_t arity) {
  // 既定の取り込み元をたどる。表の大きさで打ち切り、取り込み元の循環で止まらなくならないようにする。
  std::uint32_t current = context;
  for (std::size_t step = 0; step <= machine.modules.size(); ++step) {
    if (Predicate* own = find_pred(machine, PredKey{current, name, arity}); own != nullptr && !own->abolished) {
      return {own, std::nullopt};
    }
    const Module* module = find_module(machine, current);
    if (module == nullptr) return {};
    if (const Import* imported = find_import(*module, name, arity)) {
      if (is_builtin_procedure(machine, imported->name, arity)) return {nullptr, imported->name};
      Predicate* target = find_pred(machine, PredKey{imported->from, imported->name, arity});
      return {target != nullptr && !target->abolished ? target : nullptr, std::nullopt};
    }
    if (module->default_import == current) return {};
    current = module->default_import;
  }
  return {};
}

}
