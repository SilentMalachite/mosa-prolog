// 公開演算子列（ExportOp）の生成・適用・統合・実効列抽出（SPEC 第5節、ADR 0006）。
// 圧縮本体は export_compact.cpp に分離。
// テスト: tests/pl/modules.pl、tests/cpp/module_ops_test.cpp、tests/cpp/operator_test.cpp
#include "module.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mosa {

namespace {

constexpr std::size_t kSpecCount = 7;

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

struct MergeCloseState {
  std::unordered_map<std::string_view, std::array<std::optional<Specifier>, 3>> active_end;
  std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, 3>> first_close;
  std::unordered_map<std::string_view, std::array<bool, 3>> opp_after_fc_before_pos;
};

MergeCloseState scan_batch_closures(
    std::size_t old_len,
    const std::unordered_map<std::string_view, std::array<std::optional<Specifier>, 3>>& active_old,
    std::span<const ExportOp> batch) {
  MergeCloseState state;
  state.active_end = active_old;
  std::unordered_map<std::string_view, std::array<bool, 3>> first_close_by_span;
  std::unordered_map<std::string_view, std::array<bool, 3>> batch_saw_pos;
  std::unordered_map<std::string_view, std::array<bool, 3>> fc_reopened;
  for (std::size_t b_idx = 0; b_idx < batch.size(); ++b_idx) {
    const OpDef& op = batch[b_idx].def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    const int opp = opposite_group(static_cast<int>(cls));
    if (opp >= 0) {
      const auto opp_u = static_cast<std::size_t>(opp);
      const auto fc_it = state.first_close.find(op.name);
      if (fc_it != state.first_close.end() && fc_it->second[opp_u] && !fc_reopened[op.name][opp_u]) {
        if (!first_close_by_span[op.name][opp_u] || op.priority > 0) {
          state.opp_after_fc_before_pos[op.name][opp_u] = true;
        }
      }
    }
    auto& slot = state.active_end[op.name][cls];
    if (op.priority > 0) {
      if (state.first_close[op.name][cls]) fc_reopened[op.name][cls] = true;
      batch_saw_pos[op.name][cls] = true;
      slot = op.specifier;
    } else if (slot && *slot == op.specifier) {
      const auto old_it = active_old.find(op.name);
      if (!state.first_close[op.name][cls] && old_it != active_old.end() && old_it->second[cls]) {
        state.first_close[op.name][cls] = old_len + b_idx;
        first_close_by_span[op.name][cls] = batch_saw_pos[op.name][cls];
      }
      slot.reset();
    }
  }
  return state;
}

std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, 3>> compute_last_opp_before_fc(
    std::span<const ExportOp> export_ops, std::span<const ExportOp> batch,
    const std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, 3>>& first_close) {
  std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, 3>> last_cls;
  std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, 3>> result;
  for (std::size_t idx = 0; idx < export_ops.size(); ++idx) {
    const OpDef& op = export_ops[idx].def;
    last_cls[op.name][static_cast<std::size_t>(class_group(op.specifier))] = idx;
  }
  for (std::size_t b_idx = 0; b_idx < batch.size(); ++b_idx) {
    const std::size_t idx = export_ops.size() + b_idx;
    const OpDef& op = batch[b_idx].def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    const auto fc_it = first_close.find(op.name);
    if (fc_it != first_close.end() && fc_it->second[cls] && *fc_it->second[cls] == idx) {
      const int opp = opposite_group(static_cast<int>(cls));
      if (opp >= 0) {
        const auto last_it = last_cls.find(op.name);
        if (last_it != last_cls.end()) result[op.name][cls] = last_it->second[static_cast<std::size_t>(opp)];
      }
    }
    last_cls[op.name][cls] = idx;
  }
  return result;
}

// insert による再確保で std::string_view キーが無効になる前に cleared 昇格をすべて終える。
void promote_cleared_on_merge(std::vector<ExportOp>& export_ops, std::span<const ExportOp> batch) {
  std::unordered_map<std::string_view, std::array<std::optional<Specifier>, 3>> active_old;
  std::unordered_map<std::string_view, std::array<std::vector<std::size_t>, 3>> open_old;
  for (std::size_t idx = 0; idx < export_ops.size(); ++idx) {
    const OpDef& op = export_ops[idx].def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    if (op.priority > 0) {
      open_old[op.name][cls].push_back(idx);
      active_old[op.name][cls] = op.specifier;
    } else if (active_old[op.name][cls] && *active_old[op.name][cls] == op.specifier) {
      open_old[op.name][cls].clear();
      active_old[op.name][cls].reset();
    }
  }
  const MergeCloseState state = scan_batch_closures(export_ops.size(), active_old, batch);
  for (ExportOp& eop : export_ops) {
    const OpDef& op = eop.def;
    if (op.priority <= 0) continue;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    const auto end_it = state.active_end.find(op.name);
    if (active_old[op.name][cls] && (end_it == state.active_end.end() || !end_it->second[cls])) {
      eop.cleared = true;
    }
  }
  const auto last_opp_map = compute_last_opp_before_fc(export_ops, batch, state.first_close);
  for (const auto& [name, fc_slots] : state.first_close) {
    const auto end_it = state.active_end.find(name);
    const auto opp_it = state.opp_after_fc_before_pos.find(name);
    if (end_it == state.active_end.end() || opp_it == state.opp_after_fc_before_pos.end()) continue;
    const auto last_it = last_opp_map.find(name);
    for (std::size_t cls = 0; cls < 3; ++cls) {
      if (!fc_slots[cls] || !end_it->second[cls] || !opp_it->second[cls]) continue;
      const std::optional<std::size_t> last_opp =
          last_it == last_opp_map.end() ? std::nullopt : last_it->second[cls];
      for (const std::size_t pos : open_old[name][cls]) {
        if (!last_opp || *last_opp <= pos) export_ops[pos].cleared = true;
      }
    }
  }
}

}  // namespace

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
  // batch が export_ops 自身またはその部分スパンと重なる場合、変更・再確保より先に複製する。
  std::vector<ExportOp> batch_copy;
  if (!export_ops.empty()) {
    const ExportOp* const dst_begin = export_ops.data();
    const ExportOp* const dst_end = dst_begin + export_ops.size();
    const ExportOp* const src_begin = batch.data();
    const ExportOp* const src_end = src_begin + batch.size();
    if (std::less<const ExportOp*>{}(src_begin, dst_end) && std::less<const ExportOp*>{}(dst_begin, src_end)) {
      batch_copy.assign(batch.begin(), batch.end());
      batch = batch_copy;
    }
  }
  promote_cleared_on_merge(export_ops, batch);
  export_ops.insert(export_ops.end(), batch.begin(), batch.end());
  compact_export_ops(export_ops);
  assert_valid_export_ops(export_ops);
}

std::vector<OpDef> visible_export_ops(std::span<const ExportOp> export_ops) {
  std::vector<bool> alive(export_ops.size(), true);
  std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, 3>> active_pos;
  std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, kSpecCount>> active_zero;
  for (std::size_t idx = 0; idx < export_ops.size(); ++idx) {
    const OpDef& def = export_ops[idx].def;
    const auto cls = static_cast<std::size_t>(class_group(def.specifier));
    const auto sp = static_cast<std::size_t>(def.specifier);
    auto& apos = active_pos[def.name][cls];
    auto& azero = active_zero[def.name][sp];
    if (def.priority > 0) {
      if (apos) alive[*apos] = false;
      if (azero) {
        alive[*azero] = false;
        azero.reset();
      }
      apos = idx;
    } else {
      if (apos && export_ops[*apos].def.specifier == def.specifier) {
        alive[*apos] = false;
        apos.reset();
      }
      if (azero) alive[*azero] = false;
      azero = idx;
    }
  }
  std::vector<OpDef> out;
  out.reserve(export_ops.size());
  for (std::size_t idx = 0; idx < export_ops.size(); ++idx) {
    if (alive[idx]) out.push_back(export_ops[idx].def);
  }
  return out;
}

}  // namespace mosa
