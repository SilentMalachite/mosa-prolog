// モジュールごとの演算子（SPEC 第5節、ADR 0006、iso-notes「Section 5 Operators in modules」）。
// 固有層、user 層（ISO の核を含む）の順に引く。公開リストの op(P, T, N) は取り込み側の層へ入る。
// エラー: op/3 と同じ（8.14.3）。instantiation_error、type_error(integer | atom | list)、
//         domain_error(operator_priority | operator_specifier)、permission_error(create | modify, operator, N)。
// テスト: tests/pl/modules.pl、tests/cpp/module_load_test.cpp、tests/cpp/module_ops_test.cpp、tests/cpp/export_ops_test.cpp、tests/cpp/library_ops_test.cpp
#include "module.hpp"

#include "../machine/internal.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace mosa {

namespace {

constexpr std::size_t kSpecCount = 7;

Specifier class_rep(int cls) {
  if (cls == 0) return Specifier::Fx;
  if (cls == 1) return Specifier::Xfx;
  return Specifier::Xf;
}

bool module_conflicts_with_user_op(const OperatorTable& local, const OpDef& op) {
  // op は既に本来の user 表へ !cleared で適用済みのため user 側に反対分類は無く、
  // モジュールとの共存衝突は「local に反対分類の正定義があり、かつ op.specifier を隠していない」ことと同値。
  const OperatorTable empty;
  return OperatorView{empty, &local}.admits(op.priority, op.specifier, op.name) == OpResult::InfixAndPostfix &&
         !local.hides(op.name, op.specifier);
}

std::optional<UserOpFailure> define_local_export_ops(const Impl& machine, OperatorTable& local,
                                                     const ExportOpSet& ops) {
  if (ops.empty()) return std::nullopt;
  std::vector<const OperatorTable*> bases;
  bases.reserve(machine.set_aside_ops.size() + 1);
  bases.push_back(&machine.operators);
  for (const OperatorTable& aside : machine.set_aside_ops) bases.push_back(&aside);
  OperatorTable trial = local;
  // Phase 1: 残余の分類消去と明示マスク解除、および最終 op(0) 印を適用する。
  for (const ExportOpEffect& eff : ops.effects) {
    for (int cls = 0; cls < 3; ++cls) {
      if ((eff.wiped & (1U << static_cast<unsigned>(cls))) != 0) {
        trial.wipe_local_class(eff.name, class_rep(cls), bases);
      }
    }
    for (std::size_t sp = 0; sp < kSpecCount; ++sp) {
      if ((eff.unmask & (1U << sp)) != 0) trial.erase_local_zero(eff.name, static_cast<Specifier>(sp));
    }
  }
  for (const OpDef& op : ops.visible) {
    if (op.priority == 0) trial.define_local(0, op.specifier, op.name, bases);
  }
  // Phase 2: 最終生存する正定義だけを左から右へ検査・適用する。
  for (std::size_t index = 0; index < ops.visible.size(); ++index) {
    const OpDef& op = ops.visible[index];
    if (op.priority == 0) continue;
    for (const OperatorTable* base : bases) {
      const OpResult result = OperatorView{*base, &trial}.admits(op.priority, op.specifier, op.name);
      if (result != OpResult::Ok) return UserOpFailure{index, result};
    }
    trial.define_local(op.priority, op.specifier, op.name, bases);
  }
  local = std::move(trial);
  return std::nullopt;
}

std::optional<UserOpFailure> define_user_export_ops(Impl& machine, const ExportOpSet& ops) {
  if (ops.empty()) return std::nullopt;
  std::vector<OperatorTable> trials;
  trials.reserve(machine.set_aside_ops.size() + 1);
  trials.push_back(machine.operators);
  trials.insert(trials.end(), machine.set_aside_ops.begin(), machine.set_aside_ops.end());
  // Phase 1: 残余の分類消去と最終 op(0) 削除を先に適用する。
  for (const ExportOpEffect& eff : ops.effects) {
    for (int cls = 0; cls < 3; ++cls) {
      if ((eff.wiped & (1U << static_cast<unsigned>(cls))) == 0) continue;
      for (OperatorTable& trial : trials) trial.wipe_class(eff.name, class_rep(cls));
    }
  }
  for (std::size_t index = 0; index < ops.visible.size(); ++index) {
    const OpDef& op = ops.visible[index];
    if (op.priority != 0) continue;
    for (OperatorTable& trial : trials) {
      const OpResult result = trial.define(0, op.specifier, op.name);
      if (result != OpResult::Ok) return UserOpFailure{index, result};
    }
  }
  // Phase 2: 最終生存する正定義だけを適用し、既存モジュールとの最終共存を O(|L_m|) で確かめる。
  for (std::size_t index = 0; index < ops.visible.size(); ++index) {
    const OpDef& op = ops.visible[index];
    if (op.priority == 0) continue;
    for (OperatorTable& trial : trials) {
      const OpResult result = trial.define(op.priority, op.specifier, op.name);
      if (result != OpResult::Ok) return UserOpFailure{index, result};
    }
    if (is_prefix_specifier(op.specifier)) continue;
    for (const Module& module : machine.modules) {
      if (module.name == machine.user_module) continue;
      if (module_conflicts_with_user_op(module.ops, op)) return UserOpFailure{index, OpResult::InfixAndPostfix};
    }
  }
  machine.operators = std::move(trials.front());
  for (std::size_t index = 0; index < machine.set_aside_ops.size(); ++index) {
    machine.set_aside_ops[index] = std::move(trials[index + 1]);
  }
  return std::nullopt;
}

}  // namespace

Cell op_permission_formal(Impl& machine, OpResult result, std::string_view name) {
  const Cell culprit = machine.heap.atom(machine.atoms.intern(name));
  return formal_permission(machine, result == OpResult::ModifyComma ? "modify" : "create", "operator", culprit);
}

OperatorView op_view(const Impl& machine, std::uint32_t module) {
  if (module == machine.user_module) return OperatorView{machine.operators};
  const Module* found = find_module(machine, module);
  if (found == nullptr) return OperatorView{machine.operators};
  return OperatorView{machine.operators, &found->ops};
}

std::optional<UserOpFailure> define_local_ops(const Impl& machine, OperatorTable& local,
                                              std::span<const OpDef> ops) {
  if (ops.empty()) return std::nullopt;
  // library(...) 読み込み中は user の表が set_aside_ops に退避しているため、復帰後に中置と後置が
  // 共存しないよう現在の基底表と退避中の全表の両方で拒否を確かめ、上書き対象にも渡す（ADR 0006 改訂 1）。
  std::vector<const OperatorTable*> bases;
  bases.reserve(machine.set_aside_ops.size() + 1);
  bases.push_back(&machine.operators);
  for (const OperatorTable& aside : machine.set_aside_ops) bases.push_back(&aside);
  const std::vector<BatchOpFate> fates = analyze_op_batch(ops);
  OperatorTable self;
  OperatorTable trial = local;
  for (std::size_t index = 0; index < ops.size(); ++index) {
    const OpResult self_res = self.define(ops[index].priority, ops[index].specifier, ops[index].name);
    if (self_res != OpResult::Ok) return UserOpFailure{index, self_res};
    if (!fates[index].cleared) {
      for (const OperatorTable* base : bases) {
        const OpResult result =
            OperatorView{*base, &trial}.admits(ops[index].priority, ops[index].specifier, ops[index].name);
        if (result != OpResult::Ok) return UserOpFailure{index, result};
      }
    }
    trial.define_local(ops[index].priority, ops[index].specifier, ops[index].name, bases);
  }
  local = std::move(trial);
  return std::nullopt;
}

OpResult define_local_op(const Impl& machine, OperatorTable& local, int priority, Specifier specifier,
                         std::string name) {
  const std::array<OpDef, 1> op{OpDef{priority, specifier, std::move(name)}};
  const auto failure = define_local_ops(machine, local, op);
  return failure ? failure->result : OpResult::Ok;
}

OpResult define_op(Impl& machine, std::uint32_t module, int priority, Specifier specifier, std::string name) {
  Module* found = module == machine.user_module ? nullptr : find_module(machine, module);
  // user の op/3 はすべてのモジュールから見える。user の層は全体の表そのものである。
  if (found == nullptr) {
    const std::array<OpDef, 1> op{OpDef{priority, specifier, std::move(name)}};
    const auto failure = define_user_ops(machine, op);
    return failure ? failure->result : OpResult::Ok;
  }
  return define_local_op(machine, found->ops, priority, specifier, std::move(name));
}

std::optional<Cell> import_ops(Impl& machine, std::uint32_t from, std::uint32_t into) {
  const Module* source = find_module(machine, from);
  if (source == nullptr || source->export_ops.empty()) return std::nullopt;
  const ExportOpSet ops = source->export_ops;
  Module* target = into == machine.user_module ? nullptr : find_module(machine, into);
  if (target == nullptr) {
    // user への取り込みは一括で define_user_export_ops に渡し、公開列途中の仮状態での自己衝突や部分適用を防ぐ。
    if (const auto failure = define_user_export_ops(machine, ops)) {
      return op_permission_formal(machine, failure->result, ops.visible[failure->index].name);
    }
    return std::nullopt;
  }
  if (const auto failure = define_local_export_ops(machine, target->ops, ops)) {
    return op_permission_formal(machine, failure->result, ops.visible[failure->index].name);
  }
  return std::nullopt;
}

std::optional<UserOpFailure> define_user_ops(Impl& machine, std::span<const OpDef> ops) {
  if (ops.empty()) return std::nullopt;
  // 写しにすべて入れてから替える。退けた表だけが拒否する定義（利用者の表の後置と同じ名前の中置など）や
  // 既存モジュールとの衝突も含め、左から右の評価順で最初に失敗した位置と理由を返す（ADR 0006 改訂 1、8.14.3.3）。
  std::vector<OperatorTable> trials;
  trials.reserve(machine.set_aside_ops.size() + 1);
  trials.push_back(machine.operators);
  trials.insert(trials.end(), machine.set_aside_ops.begin(), machine.set_aside_ops.end());
  // CoreOperatorScope 中でも trials には退避中の本来の user 表が含まれ既に op を !cleared 適用済みのため、
  // 既存モジュールとの共存検査は module.ops 単体で O(|L_m|) に判定できる。
  const std::vector<BatchOpFate> fates = analyze_op_batch(ops);
  OperatorTable self;
  for (std::size_t index = 0; index < ops.size(); ++index) {
    const OpResult self_res = self.define(ops[index].priority, ops[index].specifier, ops[index].name);
    if (self_res != OpResult::Ok) return UserOpFailure{index, self_res};
    for (OperatorTable& trial : trials) {
      const OpResult result = trial.apply_batch_step(ops[index], fates[index].cleared);
      if (result != OpResult::Ok) return UserOpFailure{index, result};
    }
    if (ops[index].priority == 0 || is_prefix_specifier(ops[index].specifier) || fates[index].cleared) {
      continue;
    }
    const std::optional<Specifier> surviving = fates[index].surviving_other;
    for (const Module& module : machine.modules) {
      if (module.name == machine.user_module) continue;
      if (!module_conflicts_with_user_op(module.ops, ops[index])) continue;
      // 最終生存指定子（同分類の別指定子）をこのモジュールが隠していれば、中間指定子の衝突だけなので見送る。
      if (surviving && module.ops.hides(ops[index].name, *surviving)) continue;
      return UserOpFailure{index, OpResult::InfixAndPostfix};
    }
  }
  machine.operators = std::move(trials.front());
  for (std::size_t index = 0; index < machine.set_aside_ops.size(); ++index) {
    machine.set_aside_ops[index] = std::move(trials[index + 1]);
  }
  return std::nullopt;
}

// 写しと ISO の表は作り終えてから入れ替える。作る途中で確保に失敗しても、利用者の表はまだ動いていない（L19 の Codex
// レビュー）。戻すときはムーブだけなので、デストラクタは投げない。
CoreOperatorScope::CoreOperatorScope(Impl& machine)
    : machine_(machine), saved_aside_(machine.set_aside_ops), saved_ops_(OperatorTable::iso_core()) {
  machine_.set_aside_ops.push_back(machine_.operators);
  std::swap(machine_.operators, saved_ops_);
}

CoreOperatorScope::~CoreOperatorScope() {
  if (restored_) return;
  machine_.operators = std::move(saved_ops_);
  machine_.set_aside_ops = std::move(saved_aside_);
}

// 退けた表は読み込みの間の user の op/3 を受けているので、そのまま戻す。核の表と見比べて写すと、ISO の既定と同じ値への
// 変更が消えた（L19 A1 の Codex レビュー）。
void CoreOperatorScope::finish() {
  if (restored_) return;
  machine_.operators = std::move(machine_.set_aside_ops.back());
  machine_.set_aside_ops.pop_back();
  restored_ = true;
}

}
