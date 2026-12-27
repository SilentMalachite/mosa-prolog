// モジュールごとの演算子（SPEC 第5節、ADR 0006、iso-notes「Section 5 Operators in modules」）。
// 固有層、user 層（ISO の核を含む）の順に引く。公開リストの op(P, T, N) は取り込み側の層へ入る。
// エラー: op/3 と同じ（8.14.3）。instantiation_error、type_error(integer | atom | list)、
//         domain_error(operator_priority | operator_specifier)、permission_error(create | modify, operator, N)。
// テスト: tests/pl/modules.pl、tests/cpp/module_load_test.cpp、tests/cpp/library_ops_test.cpp
#include "module.hpp"

#include "../machine/internal.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <optional>
#include <utility>
#include <vector>

namespace mosa {

namespace {

bool infix_and_postfix(const OperatorView& view, std::string_view name) {
  bool infix = false;
  bool postfix = false;
  for (const OpDef& op : view.lookup(name)) {
    if (op.specifier == Specifier::Xfx || op.specifier == Specifier::Xfy || op.specifier == Specifier::Yfx) {
      infix = true;
    } else if (op.specifier == Specifier::Xf || op.specifier == Specifier::Yf) {
      postfix = true;
    }
  }
  return infix && postfix;
}

bool opposite_infix_postfix(Specifier left, Specifier right) {
  return !is_prefix_specifier(left) && !is_prefix_specifier(right) && !same_op_class(left, right);
}

// 同じバッチの後続で、0 による削除より先に同分類の正定義で上書きされて完全に死ぬ項目か。
bool overwritten_before_clear(std::span<const OpDef> ops, std::size_t index) {
  for (std::size_t next = index + 1; next < ops.size(); ++next) {
    if (ops[next].name != ops[index].name) continue;
    if (ops[next].priority > 0) {
      if (same_op_class(ops[next].specifier, ops[index].specifier)) return true;
      continue;
    }
    if (ops[next].specifier == ops[index].specifier) return false;
  }
  return false;
}

// 同じバッチの後続で同分類の別指定子に最終的に置き換わるなら、その最終生存指定子を返す。
// 同指定子のまま残るか op(0, ...) で消される場合は nullopt を返す。
std::optional<Specifier> surviving_other_specifier(std::span<const OpDef> ops, std::size_t index) {
  Specifier active = ops[index].specifier;
  for (std::size_t next = index + 1; next < ops.size(); ++next) {
    if (ops[next].name != ops[index].name) continue;
    if (ops[next].priority > 0) {
      if (same_op_class(ops[next].specifier, active)) active = ops[next].specifier;
      continue;
    }
    if (ops[next].specifier == active) return std::nullopt;
  }
  if (active == ops[index].specifier) return std::nullopt;
  return active;
}

// 後続の反対分類（中置と後置）の正定義より手前で基底を隠す op(0, ...) か。
// 途中に同じ指定子の op(0, ...) があればそちらが守るため偽を返す。
bool guards_later_opposite(std::span<const OpDef> export_ops, std::size_t index) {
  const OpDef& target = export_ops[index];
  for (std::size_t next = index + 1; next < export_ops.size(); ++next) {
    if (export_ops[next].name != target.name) continue;
    if (export_ops[next].priority == 0 && export_ops[next].specifier == target.specifier) return false;
    if (export_ops[next].priority > 0 && opposite_infix_postfix(export_ops[next].specifier, target.specifier)) {
      return true;
    }
  }
  return false;
}

void erase_same_class_export(std::vector<OpDef>& export_ops, const OpDef& def) {
  std::erase_if(export_ops, [&def](const OpDef& old) {
    if (old.name != def.name) return false;
    return old.priority > 0 ? same_op_class(old.specifier, def.specifier) : old.specifier == def.specifier;
  });
}

// 一時正定義を閉じる op(0, ...) や後続の反対分類正定義を守る op(0, ...) はその場に残し、
// それ以外の重複 0 定義だけを末尾へ寄せる。
void append_zero_export(std::vector<OpDef>& export_ops, const OpDef& def) {
  bool class_open = false;
  Specifier active = def.specifier;
  std::size_t write = 0;
  for (std::size_t read = 0; read < export_ops.size(); ++read) {
    OpDef& cur = export_ops[read];
    if (cur.name == def.name && same_op_class(cur.specifier, def.specifier)) {
      if (cur.priority > 0) {
        class_open = true;
        active = cur.specifier;
      } else if (cur.specifier == def.specifier) {
        const bool closes_open = class_open && active == def.specifier;
        if (closes_open) class_open = false;
        if (!closes_open && !guards_later_opposite(export_ops, read)) continue;
      }
    }
    if (write != read) export_ops[write] = std::move(cur);
    ++write;
  }
  export_ops.resize(write);
  if (!export_ops.empty() && export_ops.back().priority == 0 &&
      export_ops.back().specifier == def.specifier && export_ops.back().name == def.name) {
    return;
  }
  export_ops.push_back(def);
}

}  // namespace

Cell op_permission_formal(Impl& machine, OpResult result, std::string_view name) {
  const Cell culprit = machine.heap.atom(machine.atoms.intern(name));
  return formal_permission(machine, result == OpResult::ModifyComma ? "modify" : "create", "operator", culprit);
}

void merge_export_ops(std::vector<OpDef>& export_ops, std::span<const OpDef> batch) {
  for (std::size_t index = 0; index < batch.size(); ++index) {
    const OpDef& def = batch[index];
    if (def.priority == 0) {
      append_zero_export(export_ops, def);
      continue;
    }
    // 後続の同分類正定義で上書きされる項目でも、同じ指定子の既存 op(0, ...) マスクは define_local と同じく解除する。
    erase_same_class_export(export_ops, def);
    if (overwritten_before_clear(batch, index)) continue;
    if (cleared_in_op_batch(batch, index)) {
      // 既存の生存する反対分類より後に一時消去対を置くと単一バッチ再生時に区間が重なるため、手前に閉じた対で置く。
      std::size_t opp_index = 0;
      for (; opp_index < export_ops.size(); ++opp_index) {
        const OpDef& old = export_ops[opp_index];
        if (old.name == def.name && old.priority > 0 && opposite_infix_postfix(old.specifier, def.specifier) &&
            !cleared_in_op_batch(export_ops, opp_index)) {
          break;
        }
      }
      if (opp_index < export_ops.size()) {
        const auto pos = export_ops.insert(export_ops.begin() + static_cast<std::ptrdiff_t>(opp_index), def);
        export_ops.insert(pos + 1, OpDef{0, def.specifier, def.name});
        continue;
      }
    }
    export_ops.push_back(def);
  }
  assert(OperatorTable{}.define_batch(export_ops) == OpResult::Ok);
}

std::vector<OpDef> visible_export_ops(std::span<const OpDef> export_ops) {
  std::vector<OpDef> out;
  out.reserve(export_ops.size());
  for (const OpDef& def : export_ops) {
    std::erase_if(out, [&def](const OpDef& old) {
      if (old.name != def.name) return false;
      if (def.priority > 0) {
        return old.priority > 0 ? same_op_class(old.specifier, def.specifier)
                                : old.specifier == def.specifier;
      }
      return old.specifier == def.specifier;
    });
    out.push_back(def);
  }
  return out;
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
  OperatorTable self;
  OperatorTable trial = local;
  for (std::size_t index = 0; index < ops.size(); ++index) {
    const OpResult self_res = self.define(ops[index].priority, ops[index].specifier, ops[index].name);
    if (self_res != OpResult::Ok) return UserOpFailure{index, self_res};
    if (!cleared_in_op_batch(ops, index)) {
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
  const std::vector<OpDef> ops = source->export_ops;
  Module* target = into == machine.user_module ? nullptr : find_module(machine, into);
  if (target == nullptr) {
    // user への取り込みは一括で define_user_ops に渡し、公開列途中の仮状態での自己衝突や部分適用を防ぐ。
    if (const auto failure = define_user_ops(machine, ops)) {
      return op_permission_formal(machine, failure->result, ops[failure->index].name);
    }
    return std::nullopt;
  }
  if (const auto failure = define_local_ops(machine, target->ops, ops)) {
    return op_permission_formal(machine, failure->result, ops[failure->index].name);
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
  // CoreOperatorScope 中の trials[0] 等は library(...) 解析用の一時 ISO 核表なので、既存モジュールとの共存は
  // 本来の user 表（退避中は先頭の set_aside_ops = trials[1]）に対し、生き残る中置・後置定義だけを検査する。
  const OperatorTable& user_trial = machine.set_aside_ops.empty() ? trials[0] : trials[1];
  OperatorTable self;
  for (std::size_t index = 0; index < ops.size(); ++index) {
    const OpResult self_res = self.define(ops[index].priority, ops[index].specifier, ops[index].name);
    if (self_res != OpResult::Ok) return UserOpFailure{index, self_res};
    for (OperatorTable& trial : trials) {
      const OpResult result = trial.apply_batch_step(ops, index);
      if (result != OpResult::Ok) return UserOpFailure{index, result};
    }
    if (ops[index].priority == 0 || is_prefix_specifier(ops[index].specifier) ||
        cleared_in_op_batch(ops, index)) {
      continue;
    }
    const std::optional<Specifier> surviving = surviving_other_specifier(ops, index);
    for (const Module& module : machine.modules) {
      if (module.name == machine.user_module) continue;
      if (!infix_and_postfix(OperatorView{user_trial, &module.ops}, ops[index].name)) continue;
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
