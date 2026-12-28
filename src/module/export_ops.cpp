// 公開演算子正規形（ExportOpSet）の生成・再公開衝突検査・統合（SPEC 第5節、ADR 0006）。
// 履歴ログ＋圧縮器を廃止し、visible と残余効果（wiped / unmask）の正規形で保持する。
// テスト: tests/pl/modules.pl、tests/cpp/export_ops_test.cpp、tests/cpp/module_ops_test.cpp、tests/cpp/operator_test.cpp
#include "module.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mosa {

namespace {

constexpr std::size_t kSpecCount = 7;
#ifndef NDEBUG
constexpr std::uint8_t kAllClassBits = 0x07U;
constexpr std::uint8_t kAllSpecBits = 0x7FU;
#endif

std::uint8_t spec_bit(Specifier specifier) {
  const auto rank = static_cast<unsigned>(specifier);
  assert(rank < kSpecCount);
  if (rank >= kSpecCount) return 0;
  return static_cast<std::uint8_t>(1U << rank);
}

int class_group(Specifier specifier) {
  if (is_prefix_specifier(specifier)) return 0;
  if (specifier == Specifier::Xf || specifier == Specifier::Yf) return 2;
  return 1;
}

std::uint8_t class_bit(int cls) {
  assert(cls >= 0 && cls < 3);
  return static_cast<std::uint8_t>(1U << static_cast<unsigned>(cls));
}

int opposite_group(int cls) {
  if (cls == 1) return 2;
  if (cls == 2) return 1;
  return -1;
}

struct NameBits {
  std::uint8_t active_cls = 0;
  std::uint8_t active_spec = 0;
  std::uint8_t zero = 0;
  std::uint8_t wiped = 0;
  std::uint8_t unmask = 0;
};

using NameBitMap = std::unordered_map<std::string_view, NameBits>;

NameBitMap build_name_bits(const ExportOpSet& set) {
  NameBitMap out;
  for (const OpDef& op : set.visible) {
    NameBits& bits = out[op.name];
    const std::uint8_t sbit = spec_bit(op.specifier);
    if (op.priority > 0) {
      const std::uint8_t cbit = class_bit(class_group(op.specifier));
      bits.active_cls = static_cast<std::uint8_t>(bits.active_cls | cbit);
      bits.active_spec = static_cast<std::uint8_t>(bits.active_spec | sbit);
      bits.wiped = static_cast<std::uint8_t>(bits.wiped | cbit);
      bits.unmask = static_cast<std::uint8_t>(bits.unmask | sbit);
    } else {
      bits.zero = static_cast<std::uint8_t>(bits.zero | sbit);
    }
  }
  for (const ExportOpEffect& eff : set.effects) {
    NameBits& bits = out[eff.name];
    bits.wiped = static_cast<std::uint8_t>(bits.wiped | eff.wiped);
    bits.unmask = static_cast<std::uint8_t>(bits.unmask | eff.unmask);
  }
  return out;
}

#ifndef NDEBUG
bool assert_valid_visible(std::span<const OpDef> visible, NameBitMap& active_map) {
  std::unordered_map<std::string_view, std::uint8_t> seen_spec;
  for (const OpDef& op : visible) {
    OperatorTable single;
    assert(single.define(op.priority, op.specifier, op.name) == OpResult::Ok);
    const std::uint8_t sbit = spec_bit(op.specifier);
    assert((seen_spec[op.name] & sbit) == 0);
    seen_spec[op.name] = static_cast<std::uint8_t>(seen_spec[op.name] | sbit);
    NameBits& bits = active_map[op.name];
    if (op.priority > 0) {
      const int cls = class_group(op.specifier);
      const std::uint8_t cbit = class_bit(cls);
      assert((bits.active_cls & cbit) == 0);
      const int opp = opposite_group(cls);
      if (opp >= 0) assert((bits.active_cls & class_bit(opp)) == 0);
      bits.active_cls = static_cast<std::uint8_t>(bits.active_cls | cbit);
      bits.active_spec = static_cast<std::uint8_t>(bits.active_spec | sbit);
    } else {
      bits.zero = static_cast<std::uint8_t>(bits.zero | sbit);
    }
  }
  return true;
}
#endif

void assert_valid_export_ops(const ExportOpSet& set) {
#ifndef NDEBUG
  assert(!set.visible.empty() || set.effects.empty());
  NameBitMap active_map;
  assert_valid_visible(set.visible, active_map);
  std::unordered_map<std::string_view, bool> seen_eff;
  for (const ExportOpEffect& eff : set.effects) {
    assert(!seen_eff[eff.name]);
    seen_eff[eff.name] = true;
    assert((eff.wiped & ~kAllClassBits) == 0);
    assert((eff.unmask & ~kAllSpecBits) == 0);
    assert(eff.wiped != 0 || eff.unmask != 0);
    const auto it = active_map.find(eff.name);
    const NameBits nb = it == active_map.end() ? NameBits{} : it->second;
    assert((eff.wiped & nb.active_cls) == 0);
    assert((eff.unmask & nb.active_spec) == 0);
    assert((eff.unmask & nb.zero) == 0);
    const auto all_wiped = static_cast<std::uint8_t>(eff.wiped | nb.active_cls);
    for (std::size_t sp = 0; sp < kSpecCount; ++sp) {
      if ((eff.unmask & (1U << sp)) == 0) continue;
      assert((all_wiped & class_bit(class_group(static_cast<Specifier>(sp)))) != 0);
    }
  }
#else
  (void)set;
#endif
}

struct BatchNameState {
  std::array<std::optional<std::size_t>, 3> active_pos;
  std::array<std::optional<std::size_t>, kSpecCount> active_zero;
  std::uint8_t wiped = 0;
  std::uint8_t unmask = 0;
};

bool survived_source(const OpDef& op, const NameBitMap& src_bits) {
  const auto it = src_bits.find(op.name);
  if (it == src_bits.end()) return true;
  const NameBits& sb = it->second;
  const std::uint8_t sbit = spec_bit(op.specifier);
  if (op.priority > 0) {
    const std::uint8_t cbit = class_bit(class_group(op.specifier));
    return (sb.wiped & cbit) == 0 && (sb.zero & sbit) == 0;
  }
  return (sb.unmask & sbit) == 0 && (sb.zero & sbit) == 0;
}

std::vector<ExportOpEffect> build_merged_effects(const std::vector<OpDef>& new_visible, const NameBitMap& tgt_bits,
                                                 const NameBitMap& src_bits) {
  std::vector<std::string_view> name_order;
  std::unordered_map<std::string_view, std::pair<std::uint8_t, std::uint8_t>> active_map;
  active_map.reserve(new_visible.size());
  for (const OpDef& op : new_visible) {
    auto [it, inserted] = active_map.try_emplace(op.name, std::uint8_t{0}, std::uint8_t{0});
    if (inserted) name_order.push_back(op.name);
    if (op.priority > 0) {
      it->second.first = static_cast<std::uint8_t>(it->second.first | class_bit(class_group(op.specifier)));
      it->second.second = static_cast<std::uint8_t>(it->second.second | spec_bit(op.specifier));
    }
  }
  std::vector<ExportOpEffect> effects;
  for (const std::string_view name : name_order) {
    const auto tit = tgt_bits.find(name);
    const auto sit = src_bits.find(name);
    const NameBits tb = tit == tgt_bits.end() ? NameBits{} : tit->second;
    const NameBits sb = sit == src_bits.end() ? NameBits{} : sit->second;
    const auto [active_cls, active_spec] = active_map.at(name);
    const auto wiped = static_cast<std::uint8_t>(tb.wiped | sb.wiped);
    const auto unmask = static_cast<std::uint8_t>((tb.unmask & ~sb.zero) | sb.unmask);
    const auto res_wiped = static_cast<std::uint8_t>(wiped & ~active_cls);
    const auto res_unmask = static_cast<std::uint8_t>(unmask & ~active_spec);
    if (res_wiped != 0 || res_unmask != 0) effects.push_back(ExportOpEffect{std::string{name}, res_wiped, res_unmask});
  }
  return effects;
}

std::vector<ExportOpEffect> build_batch_effects(
    std::span<const OpDef> batch, std::span<const std::string_view> name_order,
    const std::unordered_map<std::string_view, BatchNameState>& states) {
  std::vector<ExportOpEffect> effects;
  for (const std::string_view name : name_order) {
    const BatchNameState& st = states.at(name);
    std::uint8_t active_cls = 0;
    std::uint8_t active_spec = 0;
    for (std::size_t cls = 0; cls < 3; ++cls) {
      if (!st.active_pos[cls]) continue;
      active_cls = static_cast<std::uint8_t>(active_cls | class_bit(static_cast<int>(cls)));
      active_spec = static_cast<std::uint8_t>(active_spec | spec_bit(batch[*st.active_pos[cls]].specifier));
    }
    const auto res_wiped = static_cast<std::uint8_t>(st.wiped & ~active_cls);
    const auto res_unmask = static_cast<std::uint8_t>(st.unmask & ~active_spec);
    if (res_wiped != 0 || res_unmask != 0) effects.push_back(ExportOpEffect{std::string{name}, res_wiped, res_unmask});
  }
  return effects;
}

}  // namespace

ExportOpSet make_export_ops(std::span<const OpDef> batch) {
  ExportOpSet out;
  if (batch.empty()) return out;
  std::vector<bool> alive(batch.size(), true);
  std::vector<std::string_view> name_order;
  std::unordered_map<std::string_view, BatchNameState> states;
  states.reserve(batch.size());
  const OperatorTable empty;
  const OperatorView stateless{empty};
  for (std::size_t idx = 0; idx < batch.size(); ++idx) {
    const OpDef& def = batch[idx];
    if (stateless.admits(def.priority, def.specifier, def.name) != OpResult::Ok) return {};
    auto [it, inserted] = states.try_emplace(def.name);
    if (inserted) name_order.push_back(def.name);
    BatchNameState& st = it->second;
    const int cls_i = class_group(def.specifier);
    const int opp = opposite_group(cls_i);
    if (def.priority > 0 && opp >= 0 && st.active_pos[static_cast<std::size_t>(opp)]) return {};
    const auto cls = static_cast<std::size_t>(cls_i);
    const auto sp = static_cast<std::size_t>(def.specifier);
    const std::uint8_t sbit = spec_bit(def.specifier);
    if (def.priority > 0) {
      if (st.active_pos[cls]) alive[*st.active_pos[cls]] = false;
      if (st.active_zero[sp]) {
        alive[*st.active_zero[sp]] = false;
        st.active_zero[sp].reset();
      }
      st.active_pos[cls] = idx;
      st.wiped = static_cast<std::uint8_t>(st.wiped | class_bit(static_cast<int>(cls)));
      st.unmask = static_cast<std::uint8_t>(st.unmask | sbit);
    } else {
      if (st.active_pos[cls] && batch[*st.active_pos[cls]].specifier == def.specifier) {
        alive[*st.active_pos[cls]] = false;
        st.active_pos[cls].reset();
      }
      if (st.active_zero[sp]) alive[*st.active_zero[sp]] = false;
      st.active_zero[sp] = idx;
      st.unmask = static_cast<std::uint8_t>(st.unmask & ~sbit);
    }
  }
  out.visible.reserve(batch.size());
  for (std::size_t idx = 0; idx < batch.size(); ++idx) {
    if (alive[idx]) out.visible.push_back(batch[idx]);
  }
  out.effects = build_batch_effects(batch, name_order, states);
  assert_valid_export_ops(out);
  return out;
}

OpResult check_reexport_ops(const ExportOpSet& target, const ExportOpSet& source, std::size_t* failed_index) {
  if (target.visible.empty() || source.visible.empty() || &target == &source) return OpResult::Ok;
  const NameBitMap src_bits = build_name_bits(source);
  std::unordered_map<std::string_view, std::uint8_t> surviving_cls;
  for (const OpDef& op : target.visible) {
    if (op.priority == 0 || !survived_source(op, src_bits)) continue;
    surviving_cls[op.name] =
        static_cast<std::uint8_t>(surviving_cls[op.name] | class_bit(class_group(op.specifier)));
  }
  for (std::size_t idx = 0; idx < source.visible.size(); ++idx) {
    const OpDef& op = source.visible[idx];
    if (op.priority == 0 || is_prefix_specifier(op.specifier)) continue;
    const int opp = opposite_group(class_group(op.specifier));
    const auto it = surviving_cls.find(op.name);
    if (it != surviving_cls.end() && (it->second & class_bit(opp)) != 0) {
      if (failed_index != nullptr) *failed_index = idx;
      return OpResult::InfixAndPostfix;
    }
  }
  return OpResult::Ok;
}

void merge_export_ops(ExportOpSet& target, const ExportOpSet& source) {
  if (source.empty() || &target == &source) return;
  if (target.empty()) {
    target = source;
    assert_valid_export_ops(target);
    return;
  }
  const NameBitMap tgt_bits = build_name_bits(target);
  const NameBitMap src_bits = build_name_bits(source);
  std::vector<OpDef> new_visible;
  new_visible.reserve(target.visible.size() + source.visible.size());
  for (const OpDef& op : target.visible) {
    if (survived_source(op, src_bits)) new_visible.push_back(op);
  }
  new_visible.insert(new_visible.end(), source.visible.begin(), source.visible.end());
  std::vector<ExportOpEffect> new_effects = build_merged_effects(new_visible, tgt_bits, src_bits);
  target.visible = std::move(new_visible);
  target.effects = std::move(new_effects);
  assert_valid_export_ops(target);
}

}  // namespace mosa
