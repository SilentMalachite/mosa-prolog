// モジュールごとの演算子（SPEC 第5節、ADR 0006、iso-notes「Section 5 Operators in modules」）。
// 固有層、user 層（ISO の核を含む）の順に引く。公開リストの op(P, T, N) は取り込み側の層へ入る。
// エラー: op/3 と同じ（8.14.3）。instantiation_error、type_error(integer | atom | list)、
//         domain_error(operator_priority | operator_specifier)、permission_error(create | modify, operator, N)。
// テスト: tests/pl/modules.pl、tests/cpp/module_load_test.cpp、tests/cpp/module_ops_test.cpp、tests/cpp/library_ops_test.cpp
#include "module.hpp"

#include "../machine/internal.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <optional>
#include <unordered_map>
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

std::uint8_t spec_bit(Specifier specifier) {
  const auto rank = static_cast<unsigned>(specifier);
  assert(rank < 7U);
  return static_cast<std::uint8_t>(1U << rank);
}

int class_group(Specifier specifier) {
  if (is_prefix_specifier(specifier)) return 0;
  if (specifier == Specifier::Xf || specifier == Specifier::Yf) return 2;
  return 1;
}

// index の正定義より後ろに未見の反対分類 op(0, S_opp, N) があり、前に同じ (N, Spec) 正定義が無いなら順序制約を持つ。
bool has_unseen_opposite_zero_after(std::span<const OpDef> export_ops, std::size_t index) {
  const OpDef& target = export_ops[index];
  for (std::size_t prev = 0; prev < index; ++prev) {
    if (export_ops[prev].name == target.name && export_ops[prev].priority > 0 &&
        export_ops[prev].specifier == target.specifier) {
      return false;
    }
  }
  for (std::size_t next = index + 1; next < export_ops.size(); ++next) {
    const OpDef& cur = export_ops[next];
    if (cur.name != target.name || cur.priority != 0 || !opposite_infix_postfix(cur.specifier, target.specifier)) {
      continue;
    }
    bool seen_before = false;
    for (std::size_t prev = 0; prev < index; ++prev) {
      if (export_ops[prev].name == target.name && export_ops[prev].specifier == cur.specifier) {
        seen_before = true;
        break;
      }
    }
    if (!seen_before) return true;
  }
  return false;
}

// 消去対象の指定子集合 spec_bits 以外の指定子を含む閉じた同分類スパンは、片方だけ消すと未閉鎖になるため保護する。
std::vector<bool> protected_closed_span_mask(std::span<const OpDef> export_ops, std::string_view name,
                                             Specifier sample_spec, std::uint8_t spec_bits) {
  std::vector<bool> protected_idx(export_ops.size(), false);
  std::optional<Specifier> active;
  std::vector<std::size_t> span;
  for (std::size_t idx = 0; idx < export_ops.size(); ++idx) {
    const OpDef& cur = export_ops[idx];
    if (cur.name != name || !same_op_class(cur.specifier, sample_spec)) continue;
    if (cur.priority > 0) {
      active = cur.specifier;
      span.push_back(idx);
    } else if (active && cur.specifier == *active) {
      bool has_other = false;
      for (const std::size_t pos : span) {
        if ((spec_bit(export_ops[pos].specifier) & spec_bits) == 0) has_other = true;
      }
      if (has_other) {
        for (const std::size_t pos : span) protected_idx[pos] = true;
        protected_idx[idx] = true;
      }
      span.clear();
      active.reset();
    }
  }
  return protected_idx;
}

// 同じ名前・指定子集合に属する古い重複項目だけを除き、異指定子のマスク解除作用・順序制約・混在スパンは残す。
void erase_specs_export(std::vector<OpDef>& export_ops, std::string_view name, Specifier sample_spec,
                        std::uint8_t spec_bits, std::size_t keep_zero_after, std::uint8_t keep_zero_bits) {
  const std::vector<BatchOpFate> exp_fates = analyze_op_batch(export_ops);
  const std::vector<bool> protected_span = protected_closed_span_mask(export_ops, name, sample_spec, spec_bits);
  std::size_t write = 0;
  for (std::size_t read = 0; read < export_ops.size(); ++read) {
    const OpDef& old = export_ops[read];
    bool drop = false;
    if (old.name == name && (spec_bit(old.specifier) & spec_bits) != 0 && !protected_span[read]) {
      if (old.priority == 0) {
        drop = !(read > keep_zero_after && (spec_bit(old.specifier) & keep_zero_bits) != 0);
      } else {
        drop = exp_fates[read].cleared || !has_unseen_opposite_zero_after(export_ops, read);
      }
    }
    if (!drop) {
      if (write != read) export_ops[write] = std::move(export_ops[read]);
      ++write;
    }
  }
  export_ops.resize(write);
}

bool has_later_same_class_before_close(std::span<const OpDef> batch, std::size_t index) {
  const OpDef& cur = batch[index];
  for (std::size_t next = index + 1; next < batch.size(); ++next) {
    if (batch[next].name != cur.name) continue;
    if (batch[next].priority > 0 && same_op_class(batch[next].specifier, cur.specifier)) return true;
    if (batch[next].priority == 0 && batch[next].specifier == cur.specifier) return false;
  }
  return false;
}

// 生存する反対分類より手前へ移す閉じた一時スパン（同分類の正定義群）と、スパン途中で再設定された他指定子 0 を集める。
std::uint8_t collect_cleared_span(std::span<const OpDef> batch, std::size_t index, std::vector<OpDef>& span_ops,
                                  std::uint8_t& remasked_bits) {
  span_ops.clear();
  remasked_bits = 0;
  std::optional<Specifier> active;
  const OpDef& target = batch[index];
  for (std::size_t prev = 0; prev <= index; ++prev) {
    const OpDef& cur = batch[prev];
    if (cur.name != target.name || !same_op_class(cur.specifier, target.specifier)) continue;
    if (cur.priority > 0) {
      std::erase_if(span_ops, [&cur](const OpDef& kept) { return kept.specifier == cur.specifier; });
      span_ops.push_back(cur);
      remasked_bits = static_cast<std::uint8_t>(remasked_bits & ~spec_bit(cur.specifier));
      active = cur.specifier;
    } else if (active && cur.specifier == *active) {
      span_ops.clear();
      remasked_bits = 0;
      active.reset();
    } else if (active) {
      remasked_bits = static_cast<std::uint8_t>(remasked_bits | spec_bit(cur.specifier));
    }
  }
  std::uint8_t bits = 0;
  for (const OpDef& op : span_ops) bits = static_cast<std::uint8_t>(bits | spec_bit(op.specifier));
  return bits;
}

std::optional<std::size_t> find_surviving_opposite(std::span<const OpDef> export_ops, std::string_view name,
                                                   Specifier specifier) {
  const std::vector<BatchOpFate> exp_fates = analyze_op_batch(export_ops);
  for (std::size_t idx = 0; idx < export_ops.size(); ++idx) {
    const OpDef& old = export_ops[idx];
    if (old.name == name && old.priority > 0 && opposite_infix_postfix(old.specifier, specifier) &&
        !exp_fates[idx].cleared) {
      return idx;
    }
  }
  return std::nullopt;
}

struct ClosedSpan {
  std::vector<std::size_t> pos_indices;
  std::uint8_t pos_bits = 0;
  Specifier close_spec = Specifier::Xfx;
  std::size_t close_idx = 0;
};

// 間に反対分類の正定義が無い上位閉鎖スパンへ吸収される手前スパンと、再マスクを挟まない後続重複スパンを取り除く。
void mark_redundant_spans(std::span<const OpDef> export_ops, std::string_view name,
                          std::span<const ClosedSpan> spans, std::vector<bool>& drop) {
  std::vector<bool> dropped(spans.size(), false);
  for (std::size_t i = 0; i < spans.size(); ++i) {
    for (std::size_t j = i + 1; j < spans.size(); ++j) {
      if ((spans[i].pos_bits & ~spans[j].pos_bits) != 0) continue;
      bool opp_between = false;
      for (std::size_t k = spans[i].close_idx + 1; k < spans[j].pos_indices.front(); ++k) {
        if (export_ops[k].name == name && export_ops[k].priority > 0 &&
            opposite_infix_postfix(export_ops[k].specifier, spans[i].close_spec)) {
          opp_between = true;
          break;
        }
      }
      if (!opp_between) {
        dropped[i] = true;
        for (const std::size_t p : spans[i].pos_indices) drop[p] = true;
        drop[spans[i].close_idx] = true;
        break;
      }
    }
  }
  std::vector<std::size_t> kept;
  for (std::size_t i = 0; i < spans.size(); ++i) {
    if (dropped[i]) continue;
    bool duplicate = false;
    for (const std::size_t prev : kept) {
      if (spans[prev].close_spec != spans[i].close_spec || (spans[i].pos_bits & ~spans[prev].pos_bits) != 0) continue;
      bool remasked = false;
      for (std::size_t k = spans[prev].close_idx + 1; k < spans[i].pos_indices.front(); ++k) {
        if (export_ops[k].name == name && export_ops[k].priority == 0 &&
            (spec_bit(export_ops[k].specifier) & spans[i].pos_bits) != 0 &&
            export_ops[k].specifier != spans[i].close_spec) {
          remasked = true;
          break;
        }
      }
      if (!remasked) {
        duplicate = true;
        break;
      }
    }
    if (duplicate) {
      for (const std::size_t p : spans[i].pos_indices) drop[p] = true;
      drop[spans[i].close_idx] = true;
    } else {
      kept.push_back(i);
    }
  }
}

void dedup_closed_spans(std::vector<OpDef>& export_ops) {
  if (export_ops.size() < 4) return;
  std::unordered_map<std::string_view, std::array<std::vector<std::size_t>, 3>> by_name;
  for (std::size_t idx = 0; idx < export_ops.size(); ++idx) {
    by_name[export_ops[idx].name][static_cast<std::size_t>(class_group(export_ops[idx].specifier))].push_back(idx);
  }
  std::vector<bool> drop(export_ops.size(), false);
  for (const auto& [name, groups] : by_name) {
    for (const auto& idxs : groups) {
      std::vector<ClosedSpan> spans;
      std::optional<Specifier> active;
      ClosedSpan cur_span;
      for (const std::size_t idx : idxs) {
        const OpDef& op = export_ops[idx];
        if (op.priority > 0) {
          active = op.specifier;
          cur_span.pos_indices.push_back(idx);
          cur_span.pos_bits = static_cast<std::uint8_t>(cur_span.pos_bits | spec_bit(op.specifier));
        } else if (active && op.specifier == *active) {
          cur_span.close_spec = op.specifier;
          cur_span.close_idx = idx;
          spans.push_back(std::move(cur_span));
          cur_span = ClosedSpan{};
          active.reset();
        }
      }
      if (spans.size() >= 2) mark_redundant_spans(export_ops, name, spans, drop);
    }
  }
  std::size_t write = 0;
  for (std::size_t read = 0; read < export_ops.size(); ++read) {
    if (drop[read]) continue;
    if (write != read) export_ops[write] = std::move(export_ops[read]);
    ++write;
  }
  export_ops.resize(write);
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
  const std::vector<BatchOpFate> fates = analyze_op_batch(batch);
  for (std::size_t index = 0; index < batch.size(); ++index) {
    const OpDef& def = batch[index];
    if (def.priority == 0) {
      append_zero_export(export_ops, def);
      continue;
    }
    if (fates[index].cleared) {
      if (const auto opp_index = find_surviving_opposite(export_ops, def.name, def.specifier)) {
        if (has_later_same_class_before_close(batch, index)) continue;
        std::vector<OpDef> span_ops;
        std::uint8_t remasked_bits = 0;
        const std::uint8_t span_bits = collect_cleared_span(batch, index, span_ops, remasked_bits);
        erase_specs_export(export_ops, def.name, def.specifier, span_bits, *opp_index, remasked_bits);
        const auto pos = find_surviving_opposite(export_ops, def.name, def.specifier);
        assert(pos.has_value());
        span_ops.push_back(OpDef{0, def.specifier, def.name});
        export_ops.insert(export_ops.begin() + static_cast<std::ptrdiff_t>(*pos), span_ops.begin(), span_ops.end());
        continue;
      }
    }
    erase_specs_export(export_ops, def.name, def.specifier, spec_bit(def.specifier), export_ops.size(), 0);
    export_ops.push_back(def);
  }
  dedup_closed_spans(export_ops);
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
