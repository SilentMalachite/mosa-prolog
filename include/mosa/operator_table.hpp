#pragma once

// キーは UTF-8 の文字列である。アトム表より先に置くため、アトム番号にはしない。

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mosa {

// 宣言順が、同じ優先度の lookup の並びである。
enum class Specifier { Xf, Yf, Xfx, Xfy, Yfx, Fx, Fy };

enum class OpResult {
  Ok, BadPriority, BadSpecifier, ModifyComma, CreateEmpty, InfixAndPostfix, CreateBar
};

struct OpDef {
  int priority = 0;
  Specifier specifier = Specifier::Xfx;
  std::string name;
};

struct BatchOpFate {
  bool cleared = false;
  std::optional<Specifier> surviving_other;
};

// 指定子が前置（fx / fy）か、また二つの指定子が同じ構文分類（前置・中置・後置）に属するか。
[[nodiscard]] bool is_prefix_specifier(Specifier specifier);
[[nodiscard]] bool same_op_class(Specifier left, Specifier right);
// 列全体の各要素について消去・最終置換の運命を 1 パス O(N) で計算する。
[[nodiscard]] std::vector<BatchOpFate> analyze_op_batch(std::span<const OpDef> ops);
// 同じ列の後続要素で同分類の正定義が op(0, ...) により消去される一時定義か。
[[nodiscard]] bool cleared_in_op_batch(std::span<const OpDef> ops, std::size_t index);
// 同じ列の後続要素で同分類の別指定子に最終的に置き換わるなら、その最終生存指定子を返す。
// 消去される場合や途中で同名の定義が失敗する場合、同じ指定子のまま残る場合は nullopt。
[[nodiscard]] std::optional<Specifier> surviving_batch_specifier(std::span<const OpDef> ops, std::size_t index);

class OperatorTable {
 public:
  [[nodiscard]] static OperatorTable iso_core();

  // 拒否は表を変えない。優先度 0 はその名前と指定子の組だけを消す。
  // 0 以外は、同じ類（前置、中置、後置）の古い指定子を置き換える。
  [[nodiscard]] OpResult define(int priority, Specifier specifier, std::string name);

  // バッチの 1 要素を適用する（列内自己整合 self 検査は呼び手が先に済ませておく）。
  // cleared が真かつ正定義の一時定義でも状態非依存の拒否検査は必ず行い、
  // 既存表に対する中置・後置の共存検査（InfixAndPostfix）だけを後回しにして同分類を上書きする。
  // priority <= 0 は常に define() へ渡し、完全一致削除と拒否検査を保つ。
  // index >= ops.size() の範囲外添字は表を変えず BadPriority を返す。
  [[nodiscard]] OpResult apply_batch_step(const OpDef& op, bool cleared);
  [[nodiscard]] OpResult apply_batch_step(std::span<const OpDef> ops, std::size_t index);

  // 演算子列を一括で適用する。列内で後から op(0, ...) により消去される一時定義は、
  // 既存表の反対分類との中間衝突を起こさず、最終状態でのみ共存を検査する。
  // 拒否時は表を変えず、failed_index があれば失敗した位置を書き込む。
  [[nodiscard]] OpResult define_batch(std::span<const OpDef> ops, std::size_t* failed_index = nullptr);

  // 優先度の昇順、同じ優先度では Specifier の宣言順。
  // define_local で使う固有層では優先度 0 の印も含む。見え方の取得には OperatorView を使う。
  [[nodiscard]] std::vector<OpDef> lookup(std::string_view name) const;

  // 表に入っている順。名前を決めない current_op/3 はこの順で返す。
  // define_local で使う固有層では優先度 0 の印も含む。見え方の取得には OperatorView を使う。
  [[nodiscard]] std::vector<OpDef> entries() const;

  // 固有層の定義（同じ類全体）または優先度 0 の印（同じ指定子）が、下の層の (name, specifier) を隠すか。
  [[nodiscard]] bool hides(std::string_view name, Specifier specifier) const;

  // モジュールの固有層に置く。優先度 0 はその指定子だけを消して印を残し、0 以外は同じ類全体を置き換える。
  // 基底表（user や退避中の表）を渡すと、そこに今ある同分類の異指定子にも優先度 0 の印を残し、
  // 後からこの指定子を 0 で消しても上書き済みの基底演算子が復活しないようにする。
  // 検査は呼び手が OperatorView::admits で済ませておく。
  void define_local(int priority, Specifier specifier, std::string name);
  void define_local(int priority, Specifier specifier, std::string name, const OperatorTable& base);
  void define_local(int priority, Specifier specifier, std::string name,
                    std::span<const OperatorTable* const> bases);
  // 公開演算子正規形（ExportOpSet）の適用時に、分類全体の正定義や明示的 op(0) 印だけを操作する。
  // 範囲外の指定子や ISO 変更禁止名（`,`, `[]`, `{}`）は無視し、表内部への string_view 参照でも安全。
  void wipe_class(std::string_view name, Specifier class_rep);
  void wipe_local_class(std::string_view name, Specifier class_rep,
                        std::span<const OperatorTable* const> bases);
  void erase_local_zero(std::string_view name, Specifier specifier);

 private:
  friend class OperatorView;

  std::vector<OpDef> ops_;
  // define_local(priority > 0) が上書きした基底の同分類異指定子に対する自動墓石（明示的な op(0, ...) と区別する）。
  std::vector<OpDef> shadow_masks_;
};

// 固有層、user 層（ISO の核を含む）の順に引く見え方（ADR 0006）。固有層の定義は同じ類を、優先度 0 の印は同じ指定子を隠す。
// 二つのポインタだけを持つ。使う間、元の表を動かさないこと。
class OperatorView {
 public:
  // user の表だけの見え方。暗黙の変換にして、これまでの呼び出しはそのまま通る。
  OperatorView(const OperatorTable& global) : global_(&global) {}
  OperatorView(const OperatorTable& global, const OperatorTable* local) : global_(&global), local_(local) {}

  [[nodiscard]] std::vector<OpDef> lookup(std::string_view name) const;
  [[nodiscard]] std::vector<OpDef> entries() const;
  // この見え方に define できるか。拒否の理由は OperatorTable::define と同じ。
  [[nodiscard]] OpResult admits(int priority, Specifier specifier, std::string_view name) const;

 private:
  [[nodiscard]] bool hidden(const OpDef& op) const;
  [[nodiscard]] bool has_kind(std::string_view name, bool (*kind)(Specifier)) const;

  const OperatorTable* global_;
  const OperatorTable* local_ = nullptr;
};

}
