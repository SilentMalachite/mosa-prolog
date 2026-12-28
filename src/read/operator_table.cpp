#include "mosa/operator_table.hpp"

#include <algorithm>
#include <array>
#include <cassert>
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

struct CoreOp {
  int priority;
  Specifier specifier;
  std::string_view name;
};

// 13211-1 の表7。`div` は Cor.2 の追加として残す。`|` `xor` は入れない。
// `:` は SPEC 第5節の限定ゴール、`as` は use_module/2 の別名に要る。表7からの逸脱である
// （iso-notes「Section 5 Operator :」と「Section 5 Operators meta_predicate and as」）。
// `*->` は組込の制御が既にある。書き出しに `->` と同じ中置が要る。
constexpr std::array<CoreOp, 45> k_iso_core{{
    {1200, Specifier::Xfx, ":-"},  {1200, Specifier::Xfx, "-->"}, {1200, Specifier::Fx, ":-"},
    {1200, Specifier::Fx, "?-"},   {1100, Specifier::Xfy, ";"},   {1050, Specifier::Xfy, "->"},
    {1050, Specifier::Xfy, "*->"}, {1150, Specifier::Fx, "meta_predicate"},
    {1000, Specifier::Xfy, ","},   {600, Specifier::Xfy, ":"},   {900, Specifier::Fy, "\\+"},   {700, Specifier::Xfx, "="},    {700, Specifier::Xfx, "as"},
    {700, Specifier::Xfx, "\\="},  {700, Specifier::Xfx, "=="},   {700, Specifier::Xfx, "\\=="},
    {700, Specifier::Xfx, "@<"},   {700, Specifier::Xfx, "@=<"},  {700, Specifier::Xfx, "@>"},
    {700, Specifier::Xfx, "@>="},  {700, Specifier::Xfx, "=.."},  {700, Specifier::Xfx, "is"},
    {700, Specifier::Xfx, "=:="},  {700, Specifier::Xfx, "=\\="}, {700, Specifier::Xfx, "<"},
    {700, Specifier::Xfx, "=<"},   {700, Specifier::Xfx, ">"},    {700, Specifier::Xfx, ">="},
    {500, Specifier::Yfx, "+"},    {500, Specifier::Yfx, "-"},    {500, Specifier::Yfx, "/\\"},
    {500, Specifier::Yfx, "\\/"},  {400, Specifier::Yfx, "*"},    {400, Specifier::Yfx, "/"},
    {400, Specifier::Yfx, "//"},   {400, Specifier::Yfx, "rem"},  {400, Specifier::Yfx, "mod"},
    {400, Specifier::Yfx, "<<"},   {400, Specifier::Yfx, ">>"},   {400, Specifier::Yfx, "div"},
    {200, Specifier::Xfx, "**"},   {200, Specifier::Xfy, "^"},    {200, Specifier::Fy, "+"},
    {200, Specifier::Fy, "-"},     {200, Specifier::Fy, "\\"},
}};

// 列挙子は Xf から Fy まで隙間なく並ぶ。この範囲外は BadSpecifier にする。
bool known_specifier(Specifier specifier) {
  const auto rank = static_cast<int>(specifier);
  return rank >= static_cast<int>(Specifier::Xf) && rank <= static_cast<int>(Specifier::Fy);
}

bool immutable_op_name(std::string_view name) {
  return name == "," || name == "[]" || name == "{}";
}

// 列挙の値が宣言順である。同優先度の lookup はこの順に依存する。
int specifier_rank(Specifier specifier) { return static_cast<int>(specifier); }

bool is_postfix(Specifier specifier) {
  return specifier == Specifier::Xf || specifier == Specifier::Yf;
}

bool is_infix(Specifier specifier) {
  return specifier == Specifier::Xfx || specifier == Specifier::Xfy || specifier == Specifier::Yfx;
}

bool is_prefix(Specifier specifier) {
  return specifier == Specifier::Fx || specifier == Specifier::Fy;
}

// 優先度の昇順、同じ優先度では Specifier の宣言順。
void sort_lookup(std::vector<OpDef>& found) {
  std::sort(found.begin(), found.end(), [](const OpDef& left, const OpDef& right) {
    if (left.priority != right.priority) return left.priority < right.priority;
    return specifier_rank(left.specifier) < specifier_rank(right.specifier);
  });
}

bool named_kind(const std::vector<OpDef>& ops, std::string_view name, bool (*kind)(Specifier)) {
  for (const OpDef& op : ops) {
    if (op.name == name && op.priority > 0 && kind(op.specifier)) return true;
  }
  return false;
}

// 変更より先に拒否を決める。優先度 0 でもコンマと [] と {} は消さない。
// | の優先度 0 は削除なので拒否しない。中置の 1..1000 と前置と後置だけ拒否する。
// 中置と後置の併存は足すときだけ見る。優先度 0 は無い組を消しても Ok。
std::optional<OpResult> rejection(const std::vector<OpDef>& ops, int priority, Specifier specifier,
                                  std::string_view name) {
  if (priority < 0 || priority > 1200) return OpResult::BadPriority;
  if (!known_specifier(specifier)) return OpResult::BadSpecifier;
  if (name == ",") return OpResult::ModifyComma;
  if (name == "[]" || name == "{}") return OpResult::CreateEmpty;
  if (name == "|" && priority != 0 &&
      (is_prefix(specifier) || is_postfix(specifier) || priority <= 1000)) {
    return OpResult::CreateBar;
  }
  if (priority != 0 &&
      ((is_infix(specifier) && named_kind(ops, name, is_postfix)) ||
       (is_postfix(specifier) && named_kind(ops, name, is_infix)))) {
    return OpResult::InfixAndPostfix;
  }
  return std::nullopt;
}

void erase_pair(std::vector<OpDef>& ops, std::string_view name, Specifier specifier) {
  std::erase_if(ops, [&](const OpDef& op) { return op.name == name && op.specifier == specifier; });
}

bool same_class(Specifier left, Specifier right) {
  if (is_prefix(left)) return is_prefix(right);
  if (is_infix(left)) return is_infix(right);
  return is_postfix(left) && is_postfix(right);
}

// 一つの名前は前置、中置、後置をそれぞれ一つだけ持つ。
void erase_class(std::vector<OpDef>& ops, std::string_view name, Specifier specifier) {
  std::erase_if(ops, [&](const OpDef& op) {
    return op.name == name && same_class(op.specifier, specifier);
  });
}

void upsert(std::vector<OpDef>& ops, int priority, Specifier specifier, std::string name) {
  for (OpDef& op : ops) {
    if (op.name == name && op.specifier == specifier) {
      op.priority = priority;
      return;
    }
  }
  ops.push_back(OpDef{priority, specifier, std::move(name)});
}

int op_class_index(Specifier specifier) {
  if (is_prefix(specifier)) return 0;
  if (is_infix(specifier)) return 1;
  return 2;
}

std::uint8_t op_spec_bit(Specifier specifier) {
  return static_cast<std::uint8_t>(1U << static_cast<unsigned>(specifier));
}

std::uint8_t op_class_bits(Specifier specifier) {
  if (is_prefix(specifier)) {
    return static_cast<std::uint8_t>(op_spec_bit(Specifier::Fx) | op_spec_bit(Specifier::Fy));
  }
  if (is_postfix(specifier)) {
    return static_cast<std::uint8_t>(op_spec_bit(Specifier::Xf) | op_spec_bit(Specifier::Yf));
  }
  return static_cast<std::uint8_t>(op_spec_bit(Specifier::Xfx) | op_spec_bit(Specifier::Xfy) |
                                   op_spec_bit(Specifier::Yfx));
}

struct NameFateState {
  bool failed = false;
  std::array<std::optional<Specifier>, 3> active;
  std::array<std::vector<std::size_t>, 3> open_indices;
};

// 1 名前分の自己整合と消去を O(1) で進める。途中で失敗した名前は以降と未閉鎖区間をすべて打ち切る。
void step_name_fate(NameFateState& state, std::size_t index, const OpDef& op, std::vector<BatchOpFate>& fates) {
  if (state.failed) return;
  if (rejection({}, op.priority, op.specifier, op.name)) {
    state.failed = true;
    for (auto& open : state.open_indices) open.clear();
    return;
  }
  const int cls = op_class_index(op.specifier);
  if (op.priority > 0) {
    if ((cls == 1 && state.active[2]) || (cls == 2 && state.active[1])) {
      state.failed = true;
      for (auto& open : state.open_indices) open.clear();
      return;
    }
    state.active[cls] = op.specifier;
    state.open_indices[cls].push_back(index);
    return;
  }
  if (state.active[cls] == op.specifier) {
    for (const std::size_t open_index : state.open_indices[cls]) fates[open_index].cleared = true;
    state.open_indices[cls].clear();
    state.active[cls].reset();
  }
}

void finish_name_fate(const NameFateState& state, std::span<const OpDef> ops, std::vector<BatchOpFate>& fates) {
  if (state.failed) return;
  for (int cls = 0; cls < 3; ++cls) {
    if (!state.active[cls]) continue;
    for (const std::size_t open_index : state.open_indices[cls]) {
      if (ops[open_index].specifier != *state.active[cls]) fates[open_index].surviving_other = state.active[cls];
    }
  }
}

// 単一添字の運命を O(1) 空間（ヒープ確保なし）で判定する。analyze_op_batch(ops)[index] と同値。
BatchOpFate analyze_single_op(std::span<const OpDef> ops, std::size_t index) {
  if (index >= ops.size() || ops[index].priority <= 0) return {};
  const std::string_view name = ops[index].name;
  const int target_cls = op_class_index(ops[index].specifier);
  std::array<std::optional<Specifier>, 3> active;
  bool tracking = false;
  for (std::size_t i = 0; i < ops.size(); ++i) {
    if (ops[i].name != name) continue;
    const OpDef& op = ops[i];
    if (rejection({}, op.priority, op.specifier, op.name)) return {};
    const int cls = op_class_index(op.specifier);
    if (op.priority > 0) {
      if ((cls == 1 && active[2]) || (cls == 2 && active[1])) return {};
      active[cls] = op.specifier;
      if (i == index) tracking = true;
    } else if (active[cls] == op.specifier) {
      active[cls].reset();
      if (tracking && cls == target_cls) return BatchOpFate{true, std::nullopt};
    }
  }
  if (tracking && active[target_cls] && *active[target_cls] != ops[index].specifier) {
    return BatchOpFate{false, active[target_cls]};
  }
  return {};
}

}

bool is_prefix_specifier(Specifier specifier) { return is_prefix(specifier); }

bool same_op_class(Specifier left, Specifier right) { return same_class(left, right); }

std::vector<BatchOpFate> analyze_op_batch(std::span<const OpDef> ops) {
  std::vector<BatchOpFate> fates(ops.size());
  if (ops.empty()) return fates;
  std::unordered_map<std::string_view, NameFateState> by_name;
  by_name.reserve(ops.size());
  for (std::size_t index = 0; index < ops.size(); ++index) {
    step_name_fate(by_name[ops[index].name], index, ops[index], fates);
  }
  for (const auto& [name, state] : by_name) finish_name_fate(state, ops, fates);
  return fates;
}

bool cleared_in_op_batch(std::span<const OpDef> ops, std::size_t index) {
  return analyze_single_op(ops, index).cleared;
}

std::optional<Specifier> surviving_batch_specifier(std::span<const OpDef> ops, std::size_t index) {
  return analyze_single_op(ops, index).surviving_other;
}

OperatorTable OperatorTable::iso_core() {
  OperatorTable table;
  table.ops_.reserve(k_iso_core.size());
  for (const CoreOp& op : k_iso_core) {
    table.ops_.push_back(OpDef{op.priority, op.specifier, std::string(op.name)});
  }
  return table;
}

OpResult OperatorTable::define(int priority, Specifier specifier, std::string name) {
  if (const std::optional<OpResult> rejected = rejection(ops_, priority, specifier, name)) {
    return *rejected;
  }
  if (priority == 0) {
    erase_pair(ops_, name, specifier);
    return OpResult::Ok;
  }
  erase_class(ops_, name, specifier);
  upsert(ops_, priority, specifier, std::move(name));
  return OpResult::Ok;
}

OpResult OperatorTable::apply_batch_step(const OpDef& op, bool cleared) {
  if (cleared && op.priority > 0) {
    // 列単体検査を通さず直接呼ばれても、状態非依存の ISO 8.14.3 拒否は必ず効かせ、
    // 既存表との中置・後置共存検査だけを後回しにする。
    if (const std::optional<OpResult> rejected = rejection({}, op.priority, op.specifier, op.name)) {
      return *rejected;
    }
    erase_class(ops_, op.name, op.specifier);
    upsert(ops_, op.priority, op.specifier, op.name);
    return OpResult::Ok;
  }
  return define(op.priority, op.specifier, op.name);
}

OpResult OperatorTable::apply_batch_step(std::span<const OpDef> ops, std::size_t index) {
  if (index >= ops.size()) return OpResult::BadPriority;
  return apply_batch_step(ops[index], cleared_in_op_batch(ops, index));
}

OpResult OperatorTable::define_batch(std::span<const OpDef> ops, std::size_t* failed_index) {
  if (ops.empty()) return OpResult::Ok;
  // 1 パス O(N) で消去運命を前計算し、左から右の評価順で最初の失敗添字を返す。
  const std::vector<BatchOpFate> fates = analyze_op_batch(ops);
  OperatorTable self;
  OperatorTable trial = *this;
  for (std::size_t index = 0; index < ops.size(); ++index) {
    OpResult result = self.define(ops[index].priority, ops[index].specifier, ops[index].name);
    if (result == OpResult::Ok) result = trial.apply_batch_step(ops[index], fates[index].cleared);
    if (result != OpResult::Ok) {
      if (failed_index != nullptr) *failed_index = index;
      return result;
    }
  }
  *this = std::move(trial);
  return OpResult::Ok;
}

std::vector<OpDef> OperatorTable::entries() const { return ops_; }

bool OperatorTable::hides(std::string_view name, Specifier specifier) const {
  for (const OpDef& op : ops_) {
    if (op.name != name) continue;
    if (op.priority > 0 ? same_class(op.specifier, specifier) : op.specifier == specifier) return true;
  }
  for (const OpDef& op : shadow_masks_) {
    if (op.name == name && op.specifier == specifier) return true;
  }
  return false;
}

std::vector<OpDef> OperatorTable::lookup(std::string_view name) const {
  std::vector<OpDef> found;
  for (const OpDef& op : ops_) {
    if (op.name == name) found.push_back(op);
  }
  sort_lookup(found);
  return found;
}

void OperatorTable::define_local(int priority, Specifier specifier, std::string name) {
  define_local(priority, specifier, std::move(name), std::span<const OperatorTable* const>{});
}

void OperatorTable::define_local(int priority, Specifier specifier, std::string name, const OperatorTable& base) {
  const std::array<const OperatorTable*, 1> bases{&base};
  define_local(priority, specifier, std::move(name), bases);
}

void OperatorTable::define_local(int priority, Specifier specifier, std::string name,
                                 std::span<const OperatorTable* const> bases) {
  assert(priority >= 0 && priority <= 1200 && known_specifier(specifier));
  if (priority == 0) {
    // 明示的な op(0, ...) は ops_ に記録し、同じ組の自動墓石があれば取り除く。
    erase_pair(shadow_masks_, name, specifier);
    upsert(ops_, 0, specifier, std::move(name));
    return;
  }
  // 同分類の正の定義と、今回上書きする指定子自身の明示マスクだけを消す（他指定子の明示マスクは残す）。
  std::erase_if(ops_, [&](const OpDef& op) {
    if (op.name != name) return false;
    if (op.priority > 0) return same_class(op.specifier, specifier);
    return op.specifier == specifier;
  });
  // 自動墓石は今回の定義時点の基底スナップショットで張り直す。基底削除・再定義後に古い自動墓石を残さない。
  erase_class(shadow_masks_, name, specifier);
  for (const OperatorTable* base : bases) {
    if (base == nullptr) continue;
    for (const OpDef& op : base->ops_) {
      if (op.name == name && op.priority > 0 && op.specifier != specifier &&
          same_class(op.specifier, specifier)) {
        upsert(shadow_masks_, 0, op.specifier, name);
      }
    }
  }
  ops_.push_back(OpDef{priority, specifier, std::move(name)});
}

void OperatorTable::wipe_class(std::string_view name, Specifier class_rep) {
  if (!known_specifier(class_rep) || immutable_op_name(name)) return;
  const std::string key{name};
  erase_class(ops_, key, class_rep);
}

void OperatorTable::wipe_local_class(std::string_view name, Specifier class_rep,
                                     std::span<const OperatorTable* const> bases) {
  if (!known_specifier(class_rep) || immutable_op_name(name)) return;
  const std::string key{name};
  // 正定義だけを消し、明示的 op(0, ...) の印は残す。自動墓石は現在の基底スナップショットで張り直す。
  std::erase_if(ops_, [&](const OpDef& op) {
    return op.name == key && op.priority > 0 && same_class(op.specifier, class_rep);
  });
  erase_class(shadow_masks_, key, class_rep);
  for (const OperatorTable* base : bases) {
    if (base == nullptr) continue;
    for (const OpDef& op : base->ops_) {
      if (op.name == key && op.priority > 0 && same_class(op.specifier, class_rep)) {
        upsert(shadow_masks_, 0, op.specifier, key);
      }
    }
  }
}

void OperatorTable::erase_local_zero(std::string_view name, Specifier specifier) {
  if (!known_specifier(specifier) || immutable_op_name(name)) return;
  const std::string key{name};
  std::erase_if(ops_, [&](const OpDef& op) {
    return op.name == key && op.priority == 0 && op.specifier == specifier;
  });
}

bool OperatorView::hidden(const OpDef& op) const {
  return local_ != nullptr && local_->hides(op.name, op.specifier);
}

std::vector<OpDef> OperatorView::lookup(std::string_view name) const {
  std::vector<OpDef> found;
  for (const OpDef& op : global_->lookup(name)) {
    if (op.priority > 0 && !hidden(op)) found.push_back(op);
  }
  if (local_ != nullptr) {
    for (const OpDef& op : local_->lookup(name)) {
      if (op.priority > 0) found.push_back(op);
    }
  }
  sort_lookup(found);
  return found;
}

std::vector<OpDef> OperatorView::entries() const {
  std::vector<OpDef> found;
  for (const OpDef& op : global_->entries()) {
    if (op.priority > 0 && !hidden(op)) found.push_back(op);
  }
  if (local_ != nullptr) {
    for (const OpDef& op : local_->entries()) {
      if (op.priority > 0) found.push_back(op);
    }
  }
  return found;
}

// name だけを対象に local_ の隠蔽ビットを集め、O(|G| + |L|)・ゼロ確保で可視な分類の有無を調べる。
bool OperatorView::has_kind(std::string_view name, bool (*kind)(Specifier)) const {
  std::uint8_t hidden_mask = 0;
  if (local_ != nullptr) {
    for (const OpDef& op : local_->ops_) {
      if (op.name != name) continue;
      if (op.priority > 0) {
        if (kind(op.specifier)) return true;
        hidden_mask = static_cast<std::uint8_t>(hidden_mask | op_class_bits(op.specifier));
      } else {
        hidden_mask = static_cast<std::uint8_t>(hidden_mask | op_spec_bit(op.specifier));
      }
    }
    for (const OpDef& op : local_->shadow_masks_) {
      if (op.name == name) hidden_mask = static_cast<std::uint8_t>(hidden_mask | op_spec_bit(op.specifier));
    }
  }
  for (const OpDef& op : global_->ops_) {
    if (op.name == name && op.priority > 0 && kind(op.specifier) && (hidden_mask & op_spec_bit(op.specifier)) == 0) {
      return true;
    }
  }
  return false;
}

OpResult OperatorView::admits(int priority, Specifier specifier, std::string_view name) const {
  if (const std::optional<OpResult> rejected = rejection({}, priority, specifier, name)) return *rejected;
  if (priority != 0 &&
      ((is_infix(specifier) && has_kind(name, is_postfix)) ||
       (is_postfix(specifier) && has_kind(name, is_infix)))) {
    return OpResult::InfixAndPostfix;
  }
  return OpResult::Ok;
}

}
