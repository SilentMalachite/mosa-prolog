// 公開演算子列（ExportOp）の生成・適用・統合・実効列抽出（SPEC 第5節、ADR 0006）。
// 圧縮本体は export_compact.cpp に分離。
// テスト: tests/pl/modules.pl、tests/cpp/export_ops_test.cpp、tests/cpp/module_ops_test.cpp、tests/cpp/operator_test.cpp
#include "module.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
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

std::uint8_t spec_bit(Specifier specifier) {
  const auto rank = static_cast<unsigned>(specifier);
  assert(rank < kSpecCount);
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

struct OldOpenState {
  std::unordered_map<std::string_view, std::array<std::optional<Specifier>, 3>> active_old;
  std::unordered_map<std::string_view, std::array<std::vector<std::size_t>, 3>> open_old;
  std::unordered_map<std::string_view, std::array<std::uint8_t, 3>> opp_mask_end;
  std::vector<std::uint8_t> opp_mask_at;
};

// 左列の各位置での反対分類ガードマスクと末尾の未閉鎖区間を集める。
// 既存の重複 op(0) ではなく実際にマスクが増えた場合だけ R8 M2-B の途中閉鎖昇格を抑止する。
OldOpenState scan_old_open_state(std::span<const ExportOp> export_ops) {
  OldOpenState out;
  out.opp_mask_at.assign(export_ops.size(), 0);
  for (std::size_t idx = 0; idx < export_ops.size(); ++idx) {
    const OpDef& op = export_ops[idx].def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    const int opp = opposite_group(static_cast<int>(cls));
    auto& masks = out.opp_mask_end[op.name];
    if (opp >= 0) out.opp_mask_at[idx] = masks[static_cast<std::size_t>(opp)];
    auto& slot = out.active_old[op.name][cls];
    auto& opens = out.open_old[op.name][cls];
    if (op.priority > 0) {
      opens.push_back(idx);
      slot = op.specifier;
      masks[cls] = all_class_bits(static_cast<int>(cls));
    } else {
      masks[cls] = static_cast<std::uint8_t>(masks[cls] | spec_bit(op.specifier));
      if (slot && *slot == op.specifier) {
        opens.clear();
        slot.reset();
      }
    }
  }
  return out;
}

// insert による再確保で std::string_view キーが無効になる前に cleared 昇格をすべて終える。
// 右列で末尾閉鎖した場合は全正定義を昇格し、最初の未消去正定義より前に途中閉鎖した場合は
// 左列内で後続の反対分類マスク増加が無い未閉鎖正定義だけを昇格する（Pass 2a/3/4 の合同条件と双対）。
void promote_cleared_on_merge(std::vector<ExportOp>& export_ops, std::span<const ExportOp> batch) {
  const OldOpenState old = scan_old_open_state(export_ops);
  auto active_end = old.active_old;
  std::unordered_map<std::string_view, std::array<bool, 3>> seen_unc_pos;
  std::unordered_map<std::string_view, std::array<bool, 3>> closed_before_unc;
  for (const ExportOp& eop : batch) {
    const OpDef& op = eop.def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    auto& slot = active_end[op.name][cls];
    auto& s_unc = seen_unc_pos[op.name][cls];
    if (op.priority > 0) {
      if (!eop.cleared) s_unc = true;
      slot = op.specifier;
    } else if (slot && *slot == op.specifier) {
      const auto old_it = old.active_old.find(op.name);
      if (!s_unc && old_it != old.active_old.end() && old_it->second[cls]) {
        closed_before_unc[op.name][cls] = true;
      }
      slot.reset();
    }
  }
  for (ExportOp& eop : export_ops) {
    const OpDef& op = eop.def;
    if (op.priority <= 0) continue;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    const auto old_it = old.active_old.find(op.name);
    const auto end_it = active_end.find(op.name);
    if (old_it != old.active_old.end() && old_it->second[cls] &&
        (end_it == active_end.end() || !end_it->second[cls])) {
      eop.cleared = true;
    }
  }
  for (const auto& [name, closed_flags] : closed_before_unc) {
    const auto end_it = active_end.find(name);
    const auto mask_it = old.opp_mask_end.find(name);
    const auto open_it = old.open_old.find(name);
    if (end_it == active_end.end() || mask_it == old.opp_mask_end.end() || open_it == old.open_old.end()) continue;
    for (std::size_t cls = 0; cls < 3; ++cls) {
      if (!closed_flags[cls] || !end_it->second[cls]) continue;
      const int opp = opposite_group(static_cast<int>(cls));
      for (const std::size_t pos : open_it->second[cls]) {
        if (opp < 0 || old.opp_mask_at[pos] == mask_it->second[static_cast<std::size_t>(opp)]) {
          export_ops[pos].cleared = true;
        }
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
