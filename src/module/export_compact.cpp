// 公開演算子列（ExportOp）の有界不動点圧縮（Pass 0〜4、SPEC 第5節、ADR 0006）。
// export_ops.cpp から分離。各パスは名前インデックスを用いて O(N) で走査する。
// テスト: tests/pl/modules.pl、tests/cpp/export_ops_test.cpp、tests/cpp/module_ops_test.cpp、tests/cpp/operator_test.cpp
#include "module.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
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

std::uint8_t class_spec_start(int cls) {
  if (cls == 2) return 0;
  if (cls == 1) return 2;
  return 5;
}

std::uint8_t class_spec_end(int cls) {
  if (cls == 2) return 2;
  if (cls == 1) return 5;
  return 7;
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

using NameIndex = std::unordered_map<std::string_view, std::vector<std::size_t>>;

NameIndex build_name_index(std::span<const ExportOp> seq) {
  NameIndex by_name;
  for (std::size_t idx = 0; idx < seq.size(); ++idx) by_name[seq[idx].def.name].push_back(idx);
  return by_name;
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

std::vector<std::size_t> build_total_unc(std::span<const ExportOp> seq) {
  std::vector<std::size_t> total(seq.size() + 1, 0);
  for (std::size_t i = 0; i < seq.size(); ++i) {
    total[i + 1] = total[i] + (is_unchecked_conflict_pos(seq[i]) ? 1U : 0U);
  }
  return total;
}

std::vector<std::size_t> build_name_unc(std::span<const ExportOp> seq, std::span<const std::size_t> pos_list) {
  std::vector<std::size_t> name_unc(pos_list.size() + 1, 0);
  for (std::size_t loc = 0; loc < pos_list.size(); ++loc) {
    name_unc[loc + 1] = name_unc[loc] + (is_unchecked_conflict_pos(seq[pos_list[loc]]) ? 1U : 0U);
  }
  return name_unc;
}

std::array<std::optional<Specifier>, 3> compute_end_active(std::span<const ExportOp> seq,
                                                           std::span<const std::size_t> pos_list) {
  std::array<std::optional<Specifier>, 3> active;
  for (const std::size_t idx : pos_list) {
    const OpDef& op = seq[idx].def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    if (op.priority > 0) {
      active[cls] = op.specifier;
    } else if (active[cls] && *active[cls] == op.specifier) {
      active[cls].reset();
    }
  }
  return active;
}

struct NameSpan {
  int cls = 0;
  std::vector<std::size_t> locs;
  std::uint8_t pos_bits = 0;
  Specifier close_spec = Specifier::Xfx;
  std::size_t close_loc = 0;
};

// 単一名の pos_list 上で、cleared な正定義群が対応する op(0, ...) で閉じられた区間だけを抽出する。
std::vector<NameSpan> find_spans_for_name(std::span<const ExportOp> seq, std::span<const std::size_t> pos_list) {
  std::vector<NameSpan> spans;
  std::array<std::vector<std::size_t>, 3> open_pos;
  std::array<std::optional<Specifier>, 3> active;
  for (std::size_t loc = 0; loc < pos_list.size(); ++loc) {
    const ExportOp& eop = seq[pos_list[loc]];
    const OpDef& op = eop.def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    if (op.priority > 0) {
      if (eop.cleared) {
        open_pos[cls].push_back(loc);
      } else {
        open_pos[cls].clear();
      }
      active[cls] = op.specifier;
    } else if (active[cls] && *active[cls] == op.specifier) {
      if (!open_pos[cls].empty()) {
        std::uint8_t bits = 0;
        for (const std::size_t p : open_pos[cls]) {
          bits = static_cast<std::uint8_t>(bits | spec_bit(seq[pos_list[p]].def.specifier));
        }
        spans.push_back(NameSpan{static_cast<int>(cls), std::move(open_pos[cls]), bits, op.specifier, loc});
        open_pos[cls].clear();
      }
      active[cls].reset();
    }
  }
  return spans;
}

// Pass 0: 前置の閉鎖定義や、既に同指定子の未消去正定義が先行している閉鎖定義を cleared=true へ昇格する。
bool promote_subsumed_closed_ops(std::vector<ExportOp>& seq) {
  std::unordered_map<std::string_view, std::array<std::vector<std::size_t>, 3>> open_pos;
  std::unordered_map<std::string_view, std::array<std::optional<Specifier>, 3>> active;
  std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, kSpecCount>> first_unc;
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
bool compact_inside_cleared_spans(std::vector<ExportOp>& seq, const NameIndex& by_name) {
  std::vector<bool> drop(seq.size(), false);
  bool changed = false;
  for (const auto& [name, pos_list] : by_name) {
    (void)name;
    for (const NameSpan& span : find_spans_for_name(seq, pos_list)) {
      std::uint8_t seen_after = 0;
      const std::size_t first_loc = span.locs.front();
      const std::size_t last_loc = span.locs.back();
      std::size_t p_ptr = span.locs.size();
      for (std::size_t k = span.close_loc; k > first_loc; --k) {
        const std::size_t loc = k - 1;
        const OpDef& op = seq[pos_list[loc]].def;
        if (class_group(op.specifier) != span.cls) continue;
        const std::uint8_t bit = spec_bit(op.specifier);
        if (p_ptr > 0 && span.locs[p_ptr - 1] == loc) {
          if (loc != last_loc && (seen_after & bit) != 0) {
            drop[pos_list[loc]] = true;
            changed = true;
          }
          seen_after = static_cast<std::uint8_t>(seen_after | bit);
          --p_ptr;
        } else if (op.priority == 0) {
          seen_after = static_cast<std::uint8_t>(seen_after | bit);
        }
      }
    }
  }
  if (changed) apply_drop(seq, drop);
  return changed;
}

struct Pass2aBack {
  std::vector<std::array<bool, 3>> lp_unc;
  std::vector<std::array<std::uint8_t, 3>> tb_unc;
  std::vector<std::array<bool, 3>> lp_any;
  std::vector<std::array<std::uint8_t, 3>> tb_any;
};

Pass2aBack build_pass2a_back(std::span<const ExportOp> seq, std::span<const std::size_t> pos_list) {
  const std::size_t m = pos_list.size();
  Pass2aBack out{std::vector<std::array<bool, 3>>(m), std::vector<std::array<std::uint8_t, 3>>(m),
                 std::vector<std::array<bool, 3>>(m), std::vector<std::array<std::uint8_t, 3>>(m)};
  std::array<bool, 3> cur_lp_u{};
  std::array<std::uint8_t, 3> cur_tb_u{};
  std::array<bool, 3> cur_lp_a{};
  std::array<std::uint8_t, 3> cur_tb_a{};
  for (std::size_t k = m; k > 0; --k) {
    const std::size_t loc = k - 1;
    out.lp_unc[loc] = cur_lp_u;
    out.tb_unc[loc] = cur_tb_u;
    out.lp_any[loc] = cur_lp_a;
    out.tb_any[loc] = cur_tb_a;
    const ExportOp& eop = seq[pos_list[loc]];
    const OpDef& op = eop.def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    const std::uint8_t bit = spec_bit(op.specifier);
    const int opp = opposite_group(static_cast<int>(cls));
    if (opp >= 0 && op.priority > 0 && !eop.cleared) {
      const auto opp_u = static_cast<std::size_t>(opp);
      cur_lp_u[opp_u] = false;
      cur_tb_u[opp_u] = 0;
    }
    if (op.priority > 0) {
      cur_lp_u[cls] = true;
      cur_lp_a[cls] = true;
    }
    cur_tb_u[cls] = static_cast<std::uint8_t>(cur_tb_u[cls] | bit);
    cur_tb_a[cls] = static_cast<std::uint8_t>(cur_tb_a[cls] | bit);
  }
  return out;
}

bool pass2a_drop_name(std::span<const ExportOp> seq, std::span<const std::size_t> pos_list,
                      std::vector<bool>& drop) {
  const std::vector<NameSpan> spans = find_spans_for_name(seq, pos_list);
  if (spans.empty()) return false;
  const auto end_active = compute_end_active(seq, pos_list);
  const Pass2aBack back = build_pass2a_back(seq, pos_list);
  std::vector<std::optional<std::size_t>> span_at(pos_list.size());
  for (std::size_t si = 0; si < spans.size(); ++si) span_at[spans[si].locs.front()] = si;
  std::array<bool, 3> wiped{};
  std::array<std::optional<Specifier>, 3> active;
  bool changed = false;
  for (std::size_t loc = 0; loc < pos_list.size(); ++loc) {
    if (span_at[loc]) {
      const NameSpan& span = spans[*span_at[loc]];
      const auto cls = static_cast<std::size_t>(span.cls);
      const bool has_opp = opposite_group(span.cls) >= 0;
      // 合同性のため、開終端の非前置クラスにおける先頭閉鎖スパンは残す（左からの再公開前段を閉じうるため）。
      const bool lead_open = has_opp && !wiped[cls] && end_active[cls].has_value();
      if (!lead_open) {
        const bool stop_unc = has_opp && (!wiped[cls] || active[cls].has_value());
        const bool has_later_pos = stop_unc ? back.lp_unc[span.close_loc][cls] : back.lp_any[span.close_loc][cls];
        const std::uint8_t touched = stop_unc ? back.tb_unc[span.close_loc][cls] : back.tb_any[span.close_loc][cls];
        if (has_later_pos && (span.pos_bits & ~touched) == 0) {
          for (const std::size_t p : span.locs) drop[pos_list[p]] = true;
          drop[pos_list[span.close_loc]] = true;
          changed = true;
        }
      }
    }
    if (drop[pos_list[loc]]) continue;
    const OpDef& op = seq[pos_list[loc]].def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    if (op.priority > 0) {
      wiped[cls] = true;
      active[cls] = op.specifier;
    } else if (active[cls] && *active[cls] == op.specifier) {
      active[cls].reset();
    }
  }
  return changed;
}

// Pass 2a: 後続の同分類操作に吸収される閉鎖 cleared スパンを丸ごと除く。
bool drop_absorbed_cleared_spans(std::vector<ExportOp>& seq, const NameIndex& by_name) {
  std::vector<bool> drop(seq.size(), false);
  bool changed = false;
  for (const auto& [name, pos_list] : by_name) {
    (void)name;
    if (pass2a_drop_name(seq, pos_list, drop)) changed = true;
  }
  if (changed) apply_drop(seq, drop);
  return changed;
}

std::vector<std::array<bool, 3>> build_pass2b_safe_after(std::span<const ExportOp> seq,
                                                         std::span<const std::size_t> pos_list) {
  const std::size_t m = pos_list.size();
  std::vector<std::array<bool, 3>> safe_after(m);
  std::array<bool, 3> cur_safe{};
  for (std::size_t k = m; k > 0; --k) {
    const std::size_t loc = k - 1;
    safe_after[loc] = cur_safe;
    const ExportOp& eop = seq[pos_list[loc]];
    const OpDef& op = eop.def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    if (op.priority > 0) {
      cur_safe[cls] = true;
      const int opp = opposite_group(static_cast<int>(cls));
      if (opp >= 0 && !eop.cleared) cur_safe[static_cast<std::size_t>(opp)] = false;
    }
  }
  return safe_after;
}

// Pass 2b: 先行操作で既に必要な解除状態が成立している閉鎖 cleared スパンは、正定義群だけ削って末尾 0 を残す。
bool simplify_redundant_cleared_spans(std::vector<ExportOp>& seq, const NameIndex& by_name) {
  std::vector<bool> drop(seq.size(), false);
  bool changed = false;
  for (const auto& [name, pos_list] : by_name) {
    (void)name;
    const std::vector<NameSpan> spans = find_spans_for_name(seq, pos_list);
    if (spans.empty()) continue;
    const auto safe_after = build_pass2b_safe_after(seq, pos_list);
    std::vector<std::optional<std::size_t>> span_at(pos_list.size());
    for (std::size_t si = 0; si < spans.size(); ++si) span_at[spans[si].locs.front()] = si;
    std::array<bool, 3> wiped{};
    std::array<std::uint8_t, 3> unmasked{};
    std::array<std::optional<Specifier>, 3> active;
    for (std::size_t loc = 0; loc < pos_list.size(); ++loc) {
      if (span_at[loc]) {
        const NameSpan& span = spans[*span_at[loc]];
        const auto cls = static_cast<std::size_t>(span.cls);
        const auto need = static_cast<std::uint8_t>(span.pos_bits & ~spec_bit(span.close_spec));
        if (wiped[cls] && (need & ~unmasked[cls]) == 0) {
          const bool safe = !active[cls] || *active[cls] == span.close_spec || safe_after[span.close_loc][cls];
          if (safe) {
            for (const std::size_t p : span.locs) drop[pos_list[p]] = true;
            changed = true;
          }
        }
      }
      if (drop[pos_list[loc]]) continue;
      const OpDef& op = seq[pos_list[loc]].def;
      const auto cls = static_cast<std::size_t>(class_group(op.specifier));
      const std::uint8_t bit = spec_bit(op.specifier);
      if (op.priority > 0) {
        wiped[cls] = true;
        unmasked[cls] = static_cast<std::uint8_t>(unmasked[cls] | bit);
        active[cls] = op.specifier;
      } else {
        unmasked[cls] = static_cast<std::uint8_t>(unmasked[cls] & ~bit);
        if (active[cls] && *active[cls] == op.specifier) active[cls].reset();
      }
    }
  }
  if (changed) apply_drop(seq, drop);
  return changed;
}

// visible_export_ops で最終生存する要素の累積和を O(N) で構築し、重複末尾 op(0) 削除時の順保全判定に使う。
std::vector<std::size_t> build_visible_alive_prefix(std::span<const ExportOp> seq) {
  std::vector<bool> alive(seq.size(), true);
  std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, 3>> active_pos;
  std::unordered_map<std::string_view, std::array<std::optional<std::size_t>, kSpecCount>> active_zero;
  for (std::size_t idx = 0; idx < seq.size(); ++idx) {
    const OpDef& def = seq[idx].def;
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
      if (apos && seq[*apos].def.specifier == def.specifier) {
        alive[*apos] = false;
        apos.reset();
      }
      if (azero) alive[*azero] = false;
      azero = idx;
    }
  }
  std::vector<std::size_t> prefix(seq.size() + 1, 0);
  for (std::size_t i = 0; i < seq.size(); ++i) prefix[i + 1] = prefix[i] + (alive[i] ? 1U : 0U);
  return prefix;
}

struct Pass3Back {
  std::vector<bool> nxt_exists;
  std::vector<bool> opp_between;
};

Pass3Back build_pass3_back(std::span<const ExportOp> seq, std::span<const std::size_t> pos_list) {
  const std::size_t m = pos_list.size();
  Pass3Back out{std::vector<bool>(m, false), std::vector<bool>(m, false)};
  std::array<bool, kSpecCount> seen_spec{};
  std::array<bool, kSpecCount> opp_since{};
  for (std::size_t k = m; k > 0; --k) {
    const std::size_t loc = k - 1;
    const OpDef& op = seq[pos_list[loc]].def;
    const auto sp = static_cast<std::size_t>(op.specifier);
    const int opp = opposite_group(class_group(op.specifier));
    out.nxt_exists[loc] = seen_spec[sp];
    out.opp_between[loc] = opp_since[sp];
    seen_spec[sp] = true;
    opp_since[sp] = false;
    if (opp >= 0) {
      for (std::uint8_t t = class_spec_start(opp); t < class_spec_end(opp); ++t) opp_since[t] = true;
    }
  }
  return out;
}

bool drop_name_zeros(std::span<const ExportOp> seq, std::span<const std::size_t> pos_list,
                     const std::vector<bool>& closing, const std::vector<std::size_t>& vis_prefix,
                     std::vector<bool>& drop) {
  const auto end_active = compute_end_active(seq, pos_list);
  const Pass3Back back = build_pass3_back(seq, pos_list);
  std::array<std::uint8_t, 3> guard_mask{};
  std::array<std::optional<std::size_t>, kSpecCount> last_zero_idx;
  bool changed = false;
  for (std::size_t loc = 0; loc < pos_list.size(); ++loc) {
    const std::size_t idx = pos_list[loc];
    const OpDef& op = seq[idx].def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    const auto sp = static_cast<std::size_t>(op.specifier);
    const std::uint8_t bit = spec_bit(op.specifier);
    const int opp = opposite_group(static_cast<int>(cls));
    if (op.priority == 0 && !closing[idx]) {
      if (back.nxt_exists[loc]) {
        // 合同性のため、開終端の非前置クラスにおける未ガード先頭 op(0) は残す。
        const bool guards = opp >= 0 && (guard_mask[cls] & bit) == 0 &&
                            (back.opp_between[loc] || end_active[cls].has_value());
        if (!guards) {
          drop[idx] = true;
          changed = true;
        }
      } else if (last_zero_idx[sp] && (vis_prefix[idx] - vis_prefix[*last_zero_idx[sp] + 1]) == 0) {
        // 間に同指定子の正定義も visible 生存要素も無い重複末尾 op(0) は no-op なので落とす。
        drop[idx] = true;
        changed = true;
      }
    }
    if (!drop[idx]) {
      guard_mask[cls] = op.priority > 0 ? all_class_bits(static_cast<int>(cls))
                                        : static_cast<std::uint8_t>(guard_mask[cls] | bit);
      if (op.priority > 0) {
        last_zero_idx[sp].reset();
      } else {
        last_zero_idx[sp] = idx;
      }
    }
  }
  return changed;
}

// Pass 3: 閉鎖役でなく反対分類や合同閉鎖を守っていない重複 op(0, ...) を落とす。
bool drop_redundant_zeros(std::vector<ExportOp>& seq, const NameIndex& by_name) {
  const std::vector<bool> closing = closing_zero_mask(seq);
  const std::vector<std::size_t> vis_prefix = build_visible_alive_prefix(seq);
  std::vector<bool> drop(seq.size(), false);
  bool changed = false;
  for (const auto& [name, pos_list] : by_name) {
    (void)name;
    if (drop_name_zeros(seq, pos_list, closing, vis_prefix, drop)) changed = true;
  }
  if (changed) apply_drop(seq, drop);
  return changed;
}

struct Pass4Back {
  std::vector<bool> closed_by_zero;
  std::vector<bool> has_later_pos;
  std::vector<bool> has_later_spec;
  std::vector<bool> unc_opp_to_pos;
  std::vector<bool> has_zero_to_pos;
  std::vector<std::optional<std::size_t>> nxt_unc_loc;
  std::vector<std::uint8_t> opp_mask_to_unc;
};

struct Pass4Cursor {
  std::array<bool, 3> later_pos{};
  std::array<bool, 3> closed{};
  std::array<bool, 3> unc_opp{};
  std::array<bool, 3> zero{};
  std::array<bool, kSpecCount> later_spec{};
  std::array<std::optional<std::size_t>, kSpecCount> nxt_unc;
  std::array<std::uint8_t, kSpecCount> opp_mask{};
};

void or_opp_spec_bits(std::array<std::uint8_t, kSpecCount>& opp_mask, int opp, std::uint8_t add_bits) {
  if (opp < 0) return;
  for (std::uint8_t t = class_spec_start(opp); t < class_spec_end(opp); ++t) {
    opp_mask[t] = static_cast<std::uint8_t>(opp_mask[t] | add_bits);
  }
}

void advance_pass4_cursor(Pass4Cursor& cur, const ExportOp& eop, std::size_t loc, bool is_closing) {
  const OpDef& op = eop.def;
  const auto cls = static_cast<std::size_t>(class_group(op.specifier));
  const auto sp = static_cast<std::size_t>(op.specifier);
  const int opp = opposite_group(static_cast<int>(cls));
  cur.later_spec[sp] = true;
  if (op.priority > 0) {
    cur.later_pos[cls] = true;
    cur.closed[cls] = false;
    cur.unc_opp[cls] = false;
    cur.zero[cls] = false;
    if (!eop.cleared) {
      cur.nxt_unc[sp] = loc;
      cur.opp_mask[sp] = 0;
      if (opp >= 0) cur.unc_opp[static_cast<std::size_t>(opp)] = true;
    }
    or_opp_spec_bits(cur.opp_mask, opp, all_class_bits(static_cast<int>(cls)));
    return;
  }
  cur.zero[cls] = true;
  if (is_closing) cur.closed[cls] = true;
  or_opp_spec_bits(cur.opp_mask, opp, spec_bit(op.specifier));
}

Pass4Back build_pass4_back(std::span<const ExportOp> seq, std::span<const std::size_t> pos_list,
                           const std::vector<bool>& closing) {
  const std::size_t m = pos_list.size();
  Pass4Back out{std::vector<bool>(m),          std::vector<bool>(m),
                std::vector<bool>(m),          std::vector<bool>(m),
                std::vector<bool>(m),          std::vector<std::optional<std::size_t>>(m),
                std::vector<std::uint8_t>(m)};
  Pass4Cursor cur;
  for (std::size_t k = m; k > 0; --k) {
    const std::size_t loc = k - 1;
    const std::size_t idx = pos_list[loc];
    const ExportOp& eop = seq[idx];
    const auto cls = static_cast<std::size_t>(class_group(eop.def.specifier));
    const auto sp = static_cast<std::size_t>(eop.def.specifier);
    out.closed_by_zero[loc] = cur.closed[cls];
    out.has_later_pos[loc] = cur.later_pos[cls];
    out.has_later_spec[loc] = cur.later_spec[sp];
    out.unc_opp_to_pos[loc] = cur.unc_opp[cls];
    out.has_zero_to_pos[loc] = cur.zero[cls];
    out.nxt_unc_loc[loc] = cur.nxt_unc[sp];
    out.opp_mask_to_unc[loc] = cur.opp_mask[sp];
    advance_pass4_cursor(cur, eop, loc, closing[idx]);
  }
  return out;
}

bool drop_name_positives(std::span<const ExportOp> seq, std::span<const std::size_t> pos_list,
                         const std::vector<bool>& closing, const std::vector<std::size_t>& total_unc,
                         std::vector<bool>& drop) {
  const std::vector<std::size_t> name_unc = build_name_unc(seq, pos_list);
  const Pass4Back back = build_pass4_back(seq, pos_list, closing);
  std::array<bool, 3> seen_kept_pos{};
  std::array<bool, kSpecCount> seen_kept_unc_spec{};
  std::array<std::uint8_t, 3> guard_mask{};
  std::array<std::optional<Specifier>, 3> active_kept;
  bool changed = false;
  for (std::size_t loc = 0; loc < pos_list.size(); ++loc) {
    const std::size_t idx = pos_list[loc];
    const ExportOp& eop = seq[idx];
    const OpDef& op = eop.def;
    const auto cls = static_cast<std::size_t>(class_group(op.specifier));
    const auto sp = static_cast<std::size_t>(op.specifier);
    const std::uint8_t bit = spec_bit(op.specifier);
    const int opp = opposite_group(static_cast<int>(cls));
    bool can_drop = false;
    if (op.priority > 0 && !back.closed_by_zero[loc] && back.has_later_pos[loc] && back.has_later_spec[loc]) {
      if (opp < 0) {
        can_drop = true;
      } else if (!seen_kept_pos[cls] && back.has_zero_to_pos[loc]) {
        // 先頭正定義の直後に同分類の op(0) があるとき、これを落とすと左からの再公開前段を誤閉鎖しうる。
        can_drop = false;
      } else if (eop.cleared) {
        can_drop = seen_kept_pos[cls] || !back.unc_opp_to_pos[loc];
      } else if (seen_kept_unc_spec[sp]) {
        can_drop = true;
      } else if (back.nxt_unc_loc[loc]) {
        const std::size_t j_nxt = *back.nxt_unc_loc[loc];
        const std::size_t nxt_idx = pos_list[j_nxt];
        const auto opp_u = static_cast<std::size_t>(opp);
        const bool mask_same = (guard_mask[opp_u] | back.opp_mask_to_unc[loc]) == guard_mask[opp_u];
        const bool other_between = (total_unc[nxt_idx] - total_unc[idx + 1]) > (name_unc[j_nxt] - name_unc[loc + 1]);
        can_drop = mask_same && !other_between;
      }
    }
    if (can_drop) {
      drop[idx] = true;
      changed = true;
      // 後続に同分類の op(0) がある中で active_kept が変わりうる場合だけ、次周回で closing を作り直す。
      if (active_kept[cls] && *active_kept[cls] != op.specifier && back.has_zero_to_pos[loc]) break;
      continue;
    }
    if (op.priority > 0) {
      seen_kept_pos[cls] = true;
      if (!eop.cleared) seen_kept_unc_spec[sp] = true;
      guard_mask[cls] = all_class_bits(static_cast<int>(cls));
      active_kept[cls] = op.specifier;
    } else {
      guard_mask[cls] = static_cast<std::uint8_t>(guard_mask[cls] | bit);
      if (active_kept[cls] && *active_kept[cls] == op.specifier) active_kept[cls].reset();
    }
  }
  return changed;
}

// Pass 4: 非閉鎖で後続に上書き・参照される冗長な正定義を名前単位で O(N) 一括削除する。
bool drop_redundant_positives(std::vector<ExportOp>& seq, const NameIndex& by_name) {
  const std::vector<bool> closing = closing_zero_mask(seq);
  const std::vector<std::size_t> total_unc = build_total_unc(seq);
  std::vector<bool> drop(seq.size(), false);
  bool changed = false;
  for (const auto& [name, pos_list] : by_name) {
    (void)name;
    if (drop_name_positives(seq, pos_list, closing, total_unc, drop)) changed = true;
  }
  if (changed) apply_drop(seq, drop);
  return changed;
}

}  // namespace

// Pass 0 は cleared 数を単調増加させ、Pass 1〜4 は要素数を単調減少させるため有限回で必ず不動点に達する。
void compact_export_ops(std::vector<ExportOp>& seq) {
  bool changed = true;
  while (changed) {
    changed = promote_subsumed_closed_ops(seq);
    const NameIndex by_name = build_name_index(seq);
    if (compact_inside_cleared_spans(seq, by_name)) {
      changed = true;
      continue;
    }
    if (drop_absorbed_cleared_spans(seq, by_name)) {
      changed = true;
      continue;
    }
    if (simplify_redundant_cleared_spans(seq, by_name)) {
      changed = true;
      continue;
    }
    if (drop_redundant_zeros(seq, by_name)) {
      changed = true;
      continue;
    }
    if (drop_redundant_positives(seq, by_name)) changed = true;
  }
}

}  // namespace mosa
