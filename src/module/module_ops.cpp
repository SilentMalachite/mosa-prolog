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
#include <unordered_set>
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

int opposite_group(int cls) {
  if (cls == 1) return 2;
  if (cls == 2) return 1;
  return -1;
}

std::uint8_t all_class_bits(int cls) {
  if (cls == 0) return static_cast<std::uint8_t>(spec_bit(Specifier::Fx) | spec_bit(Specifier::Fy));
  if (cls == 1) {
    return static_cast<std::uint8_t>(spec_bit(Specifier::Xfx) | spec_bit(Specifier::Xfy) | spec_bit(Specifier::Yfx));
  }
  return static_cast<std::uint8_t>(spec_bit(Specifier::Xf) | spec_bit(Specifier::Yf));
}

bool is_unchecked_conflict_pos(const ExportOp& eop) {
  return eop.def.priority > 0 && !eop.cleared && !is_prefix_specifier(eop.def.specifier);
}

void apply_drop(std::vector<ExportOp>& seq, const std::vector<bool>& drop) {
  std::size_t write = 0;
  for (std::size_t read = 0; read < seq.size(); ++read) {
    if (drop[read]) continue;
    if (write != read) seq[write] = std::move(seq[read]);
    ++write;
  }
  seq.resize(write);
}

struct ClearedSpan {
  std::string_view name;
  int cls = 0;
  std::vector<std::size_t> pos_indices;
  std::uint8_t pos_bits = 0;
  Specifier close_spec = Specifier::Xfx;
  std::size_t close_idx = 0;
};

// cleared な正定義群が対応する op(0, ...) で閉じられた区間だけを抽出する。
std::vector<ClearedSpan> find_cleared_spans(std::span<const ExportOp> seq) {
  std::vector<ClearedSpan> spans;
  std::unordered_map<std::string_view, std::array<std::vector<std::size_t>, 3>> open_pos;
  std::unordered_map<std::string_view, std::array<std::optional<Specifier>, 3>> active;
  for (std::size_t idx = 0; idx < seq.size(); ++idx) {
    const OpDef& op = seq[idx].def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    auto& active_slot = active[op.name][cls];
    auto& open_slot = open_pos[op.name][cls];
    if (op.priority > 0) {
      if (seq[idx].cleared) {
        open_slot.push_back(idx);
      } else {
        open_slot.clear();
      }
      active_slot = op.specifier;
    } else if (active_slot && *active_slot == op.specifier) {
      if (!open_slot.empty()) {
        std::uint8_t bits = 0;
        for (const std::size_t pos : open_slot) bits = static_cast<std::uint8_t>(bits | spec_bit(seq[pos].def.specifier));
        spans.push_back(ClearedSpan{op.name, static_cast<int>(cls), std::move(open_slot), bits, op.specifier, idx});
        open_slot.clear();
      }
      active_slot.reset();
    }
  }
  return spans;
}

std::vector<bool> closing_zero_mask(std::span<const ExportOp> seq) {
  std::vector<bool> closing(seq.size(), false);
  std::unordered_map<std::string_view, std::array<std::optional<Specifier>, 3>> active;
  for (std::size_t idx = 0; idx < seq.size(); ++idx) {
    const OpDef& op = seq[idx].def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    auto& active_slot = active[op.name][cls];
    if (op.priority > 0) {
      active_slot = op.specifier;
    } else if (active_slot && *active_slot == op.specifier) {
      closing[idx] = true;
      active_slot.reset();
    }
  }
  return closing;
}

// limit より手前で target_cls に効いている消去・マスク集合を返す。正定義があれば同分類全体を覆う。
std::uint8_t opp_guard_mask_before(std::span<const ExportOp> seq, std::size_t limit, std::string_view name,
                                   int target_cls, const std::vector<bool>* drop = nullptr) {
  std::uint8_t mask = 0;
  for (std::size_t i = 0; i < limit; ++i) {
    if (drop != nullptr && (*drop)[i]) continue;
    const OpDef& op = seq[i].def;
    if (op.name != name || class_group(op.specifier) != target_cls) continue;
    if (op.priority > 0) return all_class_bits(target_cls);
    mask = static_cast<std::uint8_t>(mask | spec_bit(op.specifier));
  }
  return mask;
}

bool has_unchecked_opp_between(std::span<const ExportOp> seq, std::size_t start, std::size_t end,
                               std::string_view name, int opp_cls) {
  if (opp_cls < 0) return false;
  for (std::size_t k = start; k < end; ++k) {
    const OpDef& op = seq[k].def;
    if (op.name == name && class_group(op.specifier) == opp_cls && op.priority > 0 && !seq[k].cleared) return true;
  }
  return false;
}

// Pass 0: 前置の閉鎖定義や、既に同指定子の未消去正定義が先行している閉鎖定義を cleared=true へ昇格する。
bool promote_subsumed_closed_ops(std::vector<ExportOp>& seq) {
  std::unordered_map<std::string_view, std::array<std::vector<std::size_t>, 3>> open_pos;
  std::unordered_map<std::string_view, std::array<std::optional<Specifier>, 3>> active;
  std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, 7>> first_unc;
  std::vector<std::vector<std::size_t>> closed_spans;
  for (std::size_t idx = 0; idx < seq.size(); ++idx) {
    const OpDef& op = seq[idx].def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    auto& active_slot = active[op.name][cls];
    auto& open_slot = open_pos[op.name][cls];
    if (op.priority > 0) {
      if (!seq[idx].cleared) {
        auto& first = first_unc[op.name][static_cast<std::size_t>(op.specifier)];
        if (!first) first = idx;
      }
      open_slot.push_back(idx);
      active_slot = op.specifier;
    } else if (active_slot && *active_slot == op.specifier) {
      closed_spans.push_back(std::move(open_slot));
      open_slot.clear();
      active_slot.reset();
    }
  }
  bool changed = false;
  for (const auto& pos_indices : closed_spans) {
    for (const std::size_t pos : pos_indices) {
      if (seq[pos].cleared) continue;
      const OpDef& op = seq[pos].def;
      const auto first = first_unc[op.name][static_cast<std::size_t>(op.specifier)];
      if (is_prefix_specifier(op.specifier) || (first && *first < pos)) {
        seq[pos].cleared = true;
        changed = true;
      }
    }
  }
  return changed;
}

// Pass 1: 閉鎖 cleared スパン内で、閉鎖より前に上書き・マスク済みの古い正定義を落とす。
bool compact_inside_cleared_spans(std::vector<ExportOp>& seq) {
  const std::vector<ClearedSpan> spans = find_cleared_spans(seq);
  std::vector<bool> drop(seq.size(), false);
  bool changed = false;
  for (const ClearedSpan& span : spans) {
    std::uint8_t seen_after = 0;
    const std::size_t first_pos = span.pos_indices.front();
    const std::size_t last_pos = span.pos_indices.back();
    for (std::size_t k = span.close_idx; k > first_pos; --k) {
      const std::size_t idx = k - 1;
      const OpDef& op = seq[idx].def;
      if (op.name != span.name || class_group(op.specifier) != span.cls) continue;
      const std::uint8_t bit = spec_bit(op.specifier);
      if (std::binary_search(span.pos_indices.begin(), span.pos_indices.end(), idx)) {
        if (idx != last_pos && (seen_after & bit) != 0) {
          drop[idx] = true;
          changed = true;
        }
        seen_after = static_cast<std::uint8_t>(seen_after | bit);
      } else if (op.priority == 0) {
        seen_after = static_cast<std::uint8_t>(seen_after | bit);
      }
    }
  }
  if (changed) apply_drop(seq, drop);
  return changed;
}

// Pass 2a: 後続の同分類操作に吸収される閉鎖 cleared スパンを丸ごと除く（未消去の反対分類より先は越えない）。
bool drop_absorbed_cleared_spans(std::vector<ExportOp>& seq) {
  const std::vector<ClearedSpan> spans = find_cleared_spans(seq);
  std::vector<bool> drop(seq.size(), false);
  bool changed = false;
  for (const ClearedSpan& span : spans) {
    const int opp_cls = opposite_group(span.cls);
    bool wiped_before = false;
    std::optional<Specifier> active_before;
    for (std::size_t prev = 0; prev < span.pos_indices.front(); ++prev) {
      if (drop[prev]) continue;
      const OpDef& pop = seq[prev].def;
      if (pop.name != span.name || class_group(pop.specifier) != span.cls) continue;
      if (pop.priority > 0) {
        wiped_before = true;
        active_before = pop.specifier;
      } else if (active_before && *active_before == pop.specifier) {
        active_before.reset();
      }
    }
    std::size_t limit = seq.size();
    if (opp_cls >= 0 && (!wiped_before || active_before.has_value())) {
      for (std::size_t k = span.close_idx + 1; k < seq.size(); ++k) {
        const OpDef& kop = seq[k].def;
        if (kop.name == span.name && class_group(kop.specifier) == opp_cls && kop.priority > 0 && !seq[k].cleared) {
          limit = k;
          break;
        }
      }
    }
    bool has_later_pos = false;
    std::uint8_t touched_bits = 0;
    for (std::size_t k = span.close_idx + 1; k < limit; ++k) {
      const OpDef& kop = seq[k].def;
      if (kop.name != span.name || class_group(kop.specifier) != span.cls) continue;
      if (kop.priority > 0) has_later_pos = true;
      touched_bits = static_cast<std::uint8_t>(touched_bits | spec_bit(kop.specifier));
    }
    if (has_later_pos && (span.pos_bits & ~touched_bits) == 0) {
      for (const std::size_t pos : span.pos_indices) drop[pos] = true;
      drop[span.close_idx] = true;
      changed = true;
    }
  }
  if (changed) apply_drop(seq, drop);
  return changed;
}

// Pass 2b: 先行操作で既に必要な解除状態が成立している閉鎖 cleared スパンは、正定義群だけ削って末尾 0 を残す。
bool simplify_redundant_cleared_spans(std::vector<ExportOp>& seq) {
  const std::vector<ClearedSpan> spans = find_cleared_spans(seq);
  std::vector<bool> drop(seq.size(), false);
  bool changed = false;
  for (const ClearedSpan& span : spans) {
    const auto need_unmask = static_cast<std::uint8_t>(span.pos_bits & ~spec_bit(span.close_spec));
    bool wiped = false;
    std::uint8_t unmasked = 0;
    std::optional<Specifier> active_before;
    for (std::size_t k = 0; k < span.pos_indices.front(); ++k) {
      if (drop[k]) continue;
      const OpDef& kop = seq[k].def;
      if (kop.name != span.name || class_group(kop.specifier) != span.cls) continue;
      const std::uint8_t bit = spec_bit(kop.specifier);
      if (kop.priority > 0) {
        wiped = true;
        unmasked = static_cast<std::uint8_t>(unmasked | bit);
        active_before = kop.specifier;
      } else {
        unmasked = static_cast<std::uint8_t>(unmasked & ~bit);
        if (active_before && *active_before == kop.specifier) active_before.reset();
      }
    }
    if (!wiped || (need_unmask & ~unmasked) != 0) continue;
    bool safe_active = !active_before.has_value() || *active_before == span.close_spec;
    if (!safe_active) {
      const int opp_cls = opposite_group(span.cls);
      for (std::size_t k = span.close_idx + 1; k < seq.size(); ++k) {
        const OpDef& kop = seq[k].def;
        if (kop.name == span.name && class_group(kop.specifier) == span.cls && kop.priority > 0) {
          safe_active = !has_unchecked_opp_between(seq, span.close_idx + 1, k, span.name, opp_cls);
          break;
        }
      }
    }
    if (safe_active) {
      for (const std::size_t pos : span.pos_indices) drop[pos] = true;
      changed = true;
    }
  }
  if (changed) apply_drop(seq, drop);
  return changed;
}

// Pass 3: 閉鎖役でなく後続の反対分類衝突も守っていない重複 op(0, ...) を落とす。
bool drop_redundant_zeros(std::vector<ExportOp>& seq) {
  const std::vector<bool> closing = closing_zero_mask(seq);
  std::vector<bool> drop(seq.size(), false);
  bool changed = false;
  for (std::size_t idx = 0; idx < seq.size(); ++idx) {
    const OpDef& op = seq[idx].def;
    if (op.priority != 0 || closing[idx]) continue;
    const int cls = class_group(op.specifier);
    const int opp_cls = opposite_group(cls);
    std::optional<std::size_t> nxt_same;
    for (std::size_t k = idx + 1; k < seq.size(); ++k) {
      if (seq[k].def.name == op.name && seq[k].def.specifier == op.specifier) {
        nxt_same = k;
        break;
      }
    }
    if (!nxt_same) continue;
    bool guards = false;
    if (opp_cls >= 0 && (opp_guard_mask_before(seq, idx, op.name, cls, &drop) & spec_bit(op.specifier)) == 0) {
      guards = has_unchecked_opp_between(seq, idx + 1, *nxt_same, op.name, opp_cls);
    }
    if (!guards) {
      drop[idx] = true;
      changed = true;
    }
  }
  if (changed) apply_drop(seq, drop);
  return changed;
}

// Pass 4 補助: 非閉鎖正定義 idx を衝突意味・culprit 順を崩さず除去できるか判定する。
bool can_drop_positive(std::span<const ExportOp> seq, std::size_t idx, std::size_t later_same_class_pos,
                       const std::vector<bool>& drop) {
  const OpDef& op = seq[idx].def;
  const int cls = class_group(op.specifier);
  const int opp_cls = opposite_group(cls);
  if (opp_cls < 0) return true;
  if (seq[idx].cleared) {
    for (std::size_t p = 0; p < idx; ++p) {
      if (!drop[p] && seq[p].def.name == op.name && class_group(seq[p].def.specifier) == cls &&
          seq[p].def.priority > 0) {
        return true;
      }
    }
    return !has_unchecked_opp_between(seq, idx + 1, later_same_class_pos, op.name, opp_cls);
  }
  for (std::size_t p = 0; p < idx; ++p) {
    if (!drop[p] && seq[p].def.name == op.name && seq[p].def.specifier == op.specifier &&
        seq[p].def.priority > 0 && !seq[p].cleared) {
      return true;
    }
  }
  std::optional<std::size_t> nxt_unc;
  for (std::size_t k = idx + 1; k < seq.size(); ++k) {
    const OpDef& kop = seq[k].def;
    if (kop.name == op.name && kop.specifier == op.specifier && kop.priority > 0 && !seq[k].cleared) {
      nxt_unc = k;
      break;
    }
  }
  if (!nxt_unc) return false;
  if (opp_guard_mask_before(seq, idx, op.name, opp_cls, &drop) !=
      opp_guard_mask_before(seq, *nxt_unc, op.name, opp_cls, &drop)) {
    return false;
  }
  for (std::size_t k = idx + 1; k < *nxt_unc; ++k) {
    if (!drop[k] && seq[k].def.name != op.name && is_unchecked_conflict_pos(seq[k])) return false;
  }
  return true;
}

// Pass 4: 名前ごとに 1 周 1 件ずつ、非閉鎖で後続に上書き・参照される冗長な正定義を落とす。
bool drop_redundant_positives(std::vector<ExportOp>& seq) {
  const std::vector<bool> closing = closing_zero_mask(seq);
  std::vector<bool> drop(seq.size(), false);
  std::unordered_set<std::string_view> touched_names;
  bool changed = false;
  for (std::size_t idx = 0; idx < seq.size(); ++idx) {
    const OpDef& op = seq[idx].def;
    if (op.priority <= 0 || touched_names.contains(op.name)) continue;
    const int cls = class_group(op.specifier);
    bool closed_by_zero = false;
    std::optional<std::size_t> later_same_class_pos;
    std::optional<std::size_t> later_same_spec;
    for (std::size_t k = idx + 1; k < seq.size(); ++k) {
      const OpDef& kop = seq[k].def;
      if (kop.name != op.name || class_group(kop.specifier) != cls) continue;
      if (!later_same_class_pos && kop.priority > 0) later_same_class_pos = k;
      if (!later_same_spec && kop.specifier == op.specifier) later_same_spec = k;
      if (!later_same_class_pos && closing[k]) {
        closed_by_zero = true;
        break;
      }
    }
    if (closed_by_zero || !later_same_class_pos || !later_same_spec) continue;
    if (can_drop_positive(seq, idx, *later_same_class_pos, drop)) {
      drop[idx] = true;
      touched_names.insert(op.name);
      changed = true;
    }
  }
  if (changed) apply_drop(seq, drop);
  return changed;
}

// Pass 0 は cleared 数を単調増加させ、Pass 1〜4 は要素数を単調減少させるため有限回で必ず不動点に達する。
void compact_export_ops(std::vector<ExportOp>& seq) {
  bool changed = true;
  while (changed) {
    changed = promote_subsumed_closed_ops(seq);
    if (compact_inside_cleared_spans(seq)) {
      changed = true;
      continue;
    }
    if (drop_absorbed_cleared_spans(seq)) {
      changed = true;
      continue;
    }
    if (simplify_redundant_cleared_spans(seq)) {
      changed = true;
      continue;
    }
    if (drop_redundant_zeros(seq)) {
      changed = true;
      continue;
    }
    if (drop_redundant_positives(seq)) changed = true;
  }
}

void assert_valid_export_ops(std::span<const ExportOp> export_ops) {
#ifndef NDEBUG
  OperatorTable check;
  assert(apply_export_ops(check, export_ops) == OpResult::Ok);
  std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, 3>> active_idx;
  for (std::size_t idx = 0; idx < export_ops.size(); ++idx) {
    const OpDef& op = export_ops[idx].def;
    auto& slot = active_idx[op.name][static_cast<std::size_t>(class_group(op.specifier))];
    if (op.priority > 0) {
      slot = idx;
    } else if (slot && export_ops[*slot].def.specifier == op.specifier) {
      slot.reset();
    }
  }
  for (const auto& [name, slots] : active_idx) {
    (void)name;
    for (const auto slot : slots) {
      if (slot) assert(!export_ops[*slot].cleared);
    }
  }
#else
  (void)export_ops;
#endif
}

std::optional<UserOpFailure> define_local_export_ops(const Impl& machine, OperatorTable& local,
                                                     std::span<const ExportOp> ops) {
  if (ops.empty()) return std::nullopt;
  std::vector<const OperatorTable*> bases;
  bases.reserve(machine.set_aside_ops.size() + 1);
  bases.push_back(&machine.operators);
  for (const OperatorTable& aside : machine.set_aside_ops) bases.push_back(&aside);
  OperatorTable trial = local;
  for (std::size_t index = 0; index < ops.size(); ++index) {
    const OpDef& op = ops[index].def;
    if (!ops[index].cleared) {
      for (const OperatorTable* base : bases) {
        const OpResult result = OperatorView{*base, &trial}.admits(op.priority, op.specifier, op.name);
        if (result != OpResult::Ok) return UserOpFailure{index, result};
      }
    }
    trial.define_local(op.priority, op.specifier, op.name, bases);
  }
  local = std::move(trial);
  return std::nullopt;
}

std::unordered_map<std::string_view, std::array<std::optional<Specifier>, 3>> final_surviving_specifiers(
    std::span<const ExportOp> ops) {
  std::unordered_map<std::string_view, std::array<std::optional<Specifier>, 3>> active;
  for (const ExportOp& eop : ops) {
    const OpDef& op = eop.def;
    auto& slot = active[op.name][static_cast<std::size_t>(class_group(op.specifier))];
    if (op.priority > 0) {
      slot = op.specifier;
    } else if (slot && *slot == op.specifier) {
      slot.reset();
    }
  }
  return active;
}

std::optional<UserOpFailure> define_user_export_ops(Impl& machine, std::span<const ExportOp> ops) {
  if (ops.empty()) return std::nullopt;
  std::vector<OperatorTable> trials;
  trials.reserve(machine.set_aside_ops.size() + 1);
  trials.push_back(machine.operators);
  trials.insert(trials.end(), machine.set_aside_ops.begin(), machine.set_aside_ops.end());
  const OperatorTable& user_trial = machine.set_aside_ops.empty() ? trials[0] : trials[1];
  const auto surviving_map = final_surviving_specifiers(ops);
  for (std::size_t index = 0; index < ops.size(); ++index) {
    const OpDef& op = ops[index].def;
    for (OperatorTable& trial : trials) {
      const OpResult result = trial.apply_batch_step(op, ops[index].cleared);
      if (result != OpResult::Ok) return UserOpFailure{index, result};
    }
    if (op.priority == 0 || is_prefix_specifier(op.specifier) || ops[index].cleared) continue;
    const auto it = surviving_map.find(op.name);
    const std::optional<Specifier> surviving =
        it == surviving_map.end() ? std::nullopt : it->second[static_cast<std::size_t>(class_group(op.specifier))];
    for (const Module& module : machine.modules) {
      if (module.name == machine.user_module) continue;
      if (!infix_and_postfix(OperatorView{user_trial, &module.ops}, op.name)) continue;
      if (surviving && *surviving != op.specifier && module.ops.hides(op.name, *surviving)) continue;
      return UserOpFailure{index, OpResult::InfixAndPostfix};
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

std::vector<ExportOp> make_export_ops(std::span<const OpDef> batch) {
  const std::vector<BatchOpFate> fates = analyze_op_batch(batch);
  std::vector<ExportOp> out;
  out.reserve(batch.size());
  for (std::size_t i = 0; i < batch.size(); ++i) out.push_back(ExportOp{batch[i], fates[i].cleared});
  return out;
}

OpResult apply_export_ops(OperatorTable& table, std::span<const ExportOp> ops, std::size_t* failed_index) {
  OperatorTable trial = table;
  for (std::size_t i = 0; i < ops.size(); ++i) {
    const OpResult result = trial.apply_batch_step(ops[i].def, ops[i].cleared);
    if (result != OpResult::Ok) {
      if (failed_index != nullptr) *failed_index = i;
      return result;
    }
  }
  table = std::move(trial);
  return OpResult::Ok;
}

void merge_export_ops(std::vector<ExportOp>& export_ops, std::span<const ExportOp> batch) {
  if (batch.empty()) return;
  std::unordered_map<std::string_view, std::array<std::optional<Specifier>, 3>> active_old;
  for (const ExportOp& eop : export_ops) {
    auto& slot = active_old[eop.def.name][static_cast<std::size_t>(class_group(eop.def.specifier))];
    if (eop.def.priority > 0) {
      slot = eop.def.specifier;
    } else if (slot && *slot == eop.def.specifier) {
      slot.reset();
    }
  }
  auto active_end = active_old;
  for (const ExportOp& eop : batch) {
    auto& slot = active_end[eop.def.name][static_cast<std::size_t>(class_group(eop.def.specifier))];
    if (eop.def.priority > 0) {
      slot = eop.def.specifier;
    } else if (slot && *slot == eop.def.specifier) {
      slot.reset();
    }
  }
  // insert による再確保で std::string_view キーが無効になる前に cleared 昇格を終える。
  for (ExportOp& eop : export_ops) {
    const OpDef& op = eop.def;
    if (op.priority <= 0) continue;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    if (active_old[op.name][cls].has_value() && !active_end[op.name][cls].has_value()) eop.cleared = true;
  }
  export_ops.insert(export_ops.end(), batch.begin(), batch.end());
  compact_export_ops(export_ops);
  assert_valid_export_ops(export_ops);
}

std::vector<OpDef> visible_export_ops(std::span<const ExportOp> export_ops) {
  std::vector<OpDef> out;
  out.reserve(export_ops.size());
  for (const ExportOp& eop : export_ops) {
    const OpDef& def = eop.def;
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
  const std::vector<ExportOp> ops = source->export_ops;
  Module* target = into == machine.user_module ? nullptr : find_module(machine, into);
  if (target == nullptr) {
    // user への取り込みは一括で define_user_export_ops に渡し、公開列途中の仮状態での自己衝突や部分適用を防ぐ。
    if (const auto failure = define_user_export_ops(machine, ops)) {
      return op_permission_formal(machine, failure->result, ops[failure->index].def.name);
    }
    return std::nullopt;
  }
  if (const auto failure = define_local_export_ops(machine, target->ops, ops)) {
    return op_permission_formal(machine, failure->result, ops[failure->index].def.name);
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
