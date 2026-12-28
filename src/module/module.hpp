#pragma once

#include "mosa/machine.hpp"
#include "mosa/operator_table.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mosa {

struct Predicate;

// meta_predicate/1 の引数 1 つ。Goal は 0〜9 で、extra は閉包に足す引数の数。
// None は限定しない引数で、mode に +、-、?、* のアトムを残す。性質 meta_predicate(Head) で書き戻すため。
struct MetaArg {
  enum class Kind { None, Goal, Colon, Caret, Dcg };
  Kind kind = Kind::None;
  std::uint8_t extra = 0;
  std::uint32_t mode = 0;
};

struct PredKey {
  std::uint32_t module = 0;
  std::uint32_t name = 0;
  std::uint16_t arity = 0;
};

// 公開の一覧の 1 項目（ADR 0026）。name は公開した名前、from と from_name は定義したモジュールとそこでの名前。
// 自分の述語は from が自分、from_name が name。reexport は定義したモジュールを指す項目を足すので、取り込んだ側は
// 再公開を何段重ねても定義したモジュールから取り込む。
struct Export {
  std::uint32_t name = 0;
  std::uint16_t arity = 0;
  std::uint32_t from = 0;
  std::uint32_t from_name = 0;
};

// alias は as の別名。別名が無いときは name と同じ値を入れる。表の取り込みでは、name と from は定義したモジュールと
// そこでの名前である。
struct Import {
  std::uint32_t name = 0;
  std::uint16_t arity = 0;
  std::uint32_t alias = 0;
  std::uint32_t from = 0;
  // 組込の定義元は常に system。別名の imported_from/1 は、その名前を取り込んだ公開元を返す。
  std::uint32_t source = 0;
};

// 手続きがまだ無い名前への meta_predicate/1。宣言は手続きを作らないので、節が来るまでモジュールに置く。
struct PendingMeta {
  std::uint32_t name = 0;
  std::uint16_t arity = 0;
  std::vector<MetaArg> args;
};

// 公開演算子の残余効果（visible の正定義・op(0) だけでは表現できない分類消去と明示マスク解除）。
// wiped のビット 0/1/2 は Prefix/Infix/Postfix、unmask のビットは Specifier の値に対応する。
struct ExportOpEffect {
  std::string name;
  std::uint8_t wiped = 0;
  std::uint8_t unmask = 0;
};

// 公開演算子の正規形（visible と残余効果 effects のモノイド）。
// module_property/2 の exported_operators(L) は visible をそのまま返す。
struct ExportOpSet {
  std::vector<OpDef> visible;
  std::vector<ExportOpEffect> effects;
  [[nodiscard]] bool empty() const { return visible.empty() && effects.empty(); }
};

struct Module {
  std::uint32_t name = 0;
  std::uint32_t default_import = 0;
  std::vector<Export> exports;
  std::vector<Import> imports;
  // imports に as の別名（alias が name と違う項目）があれば必ず真。偽なら別名は無い。デバッガの leap が、名前の合わない
  // 呼び出しのたびに imports をなめないために見る（レビュー H-14）。足す add_import が立て、空にする declare_module が
  // 落とす。apply_imports が失敗で取り込みを巻き戻すときは、imports と一緒に前の値へ戻す。
  bool aliased = false;
  // 正規化したパス。use_module がファイルからモジュールを引く。ファイルでないテキストは空。
  std::string file;
  // library(Name) を解決して読んだモジュール。デバッガはこの中から出る呼び出しを見せない（ADR 0028）。
  bool library = false;
  std::vector<PendingMeta> pending_meta;
  // 固有層の演算子。優先度 0 は下の層を隠す印。
  OperatorTable ops;
  // 公開リストと reexport の op(P, T, N) を正規形で保持する。merge_export_ops が維持し、
  // module_property/2 の exported_operators(L) へは visible をそのまま返す。
  ExportOpSet export_ops;
};

// user と system を作る。system の既定の取り込み元は自分自身で、引く連鎖をそこで止める。
void install_modules(Machine::Impl& machine);
[[nodiscard]] const Module* find_module(const Machine::Impl& machine, std::uint32_t name);
[[nodiscard]] Module* find_module(Machine::Impl& machine, std::uint32_t name);
// module/2 や export/1 に書いた取り込み名も、reexport と同じく定義元の名前に直す。
[[nodiscard]] PredKey export_target(const Module& module, const Export& exported);
[[nodiscard]] Predicate* find_pred(Machine::Impl& machine, PredKey key);
[[nodiscard]] const Predicate* find_pred(const Machine::Impl& machine, PredKey key);
// 述語表の末尾に足し、次の Predicate::serial を振る。表に述語を足すのはここだけ。defined_by_goal は呼び手が入れる。
Predicate& add_predicate(Machine::Impl& machine, Predicate made);
// 表にある枠で新しい定義を始める（ADR 0017）。abolish 済みの枠を使い直すときと、開いた走査の下の abolish で呼ぶ。
void begin_definition(Machine::Impl& machine, Predicate& predicate, bool by_goal);
// serial の述語。消した述語なら nullptr。
[[nodiscard]] const Predicate* pred_by_serial(const Machine::Impl& machine, std::size_t serial);
// 組み込みには述語表の枠が無い。別名で取り込んだ場合も、未定義と区別して本来の名前を返す。
struct ResolvedPred {
  Predicate* predicate = nullptr;
  std::optional<std::uint32_t> builtin;
};
[[nodiscard]] ResolvedPred resolve_pred(Machine::Impl& machine, std::uint32_t context, std::uint32_t name,
                                        std::uint16_t arity);
// 実行時は run_builtin が system を先に引いたので、自分の述語と取り込みから調べる。
[[nodiscard]] ResolvedPred resolve_user(Machine::Impl& machine, std::uint32_t context, std::uint32_t name,
                                        std::uint16_t arity);

// 読み込みの指令 module/2 と export/1。nullopt は成功で、値は読み込みの診断にする Formal である。
// first が偽なら、引数が正しくても permission_error(create, module, M) にする。
[[nodiscard]] std::optional<Cell> declare_module(Machine::Impl& machine, Cell name, Cell exports, bool first,
                                                 std::string_view file);
[[nodiscard]] std::optional<Cell> add_exports(Machine::Impl& machine, Cell indicators);
[[nodiscard]] std::optional<Cell> read_indicator(Machine::Impl& machine, Cell cell, PredKey& key);
// 述語指示子の形を見分ける。Name/Arity なら 0、Name//Arity（文法規則の非終端記号、ADR 0024 改訂 3）なら 2、
// どちらでもなければ値なし。cell は deref 済みでなければならない。読み込みの表と指令が同じ読み方を
// するよう、1 か所に置く。
[[nodiscard]] std::optional<int> indicator_arity_shift(const Machine::Impl& machine, Cell cell);

// use_module/2 の第 2 引数。All は use_module/1、Only は [PI, PI as Alias]、Except は except([PI])。
struct ImportSpec {
  enum class Kind { All, Only, Except };
  Kind kind = Kind::All;
  std::vector<Import> only;
  std::vector<PredKey> except;
};

[[nodiscard]] std::optional<Cell> parse_imports(Machine::Impl& machine, Cell imports, ImportSpec& spec);
// from の公開述語を spec のとおり into から見えるようにする。衝突と未公開は読み込みの診断にする Formal を返す。
[[nodiscard]] std::optional<Cell> apply_imports(Machine::Impl& machine, std::uint32_t from, std::uint32_t into,
                                                const ImportSpec& spec);
[[nodiscard]] std::optional<Cell> import_exports(Machine::Impl& machine, std::uint32_t from, std::uint32_t into);
// reexport/1,2。apply_imports が取り込んだのと同じ項目を into の公開に足す（同じ名前と項数の項目は置き換える）。
// All と Except では from の公開の演算子も into の公開に足す（重ねない）。into が user なら何もしない。
[[nodiscard]] std::optional<Cell> add_reexports(Machine::Impl& machine, std::uint32_t from, std::uint32_t into,
                                                const ImportSpec& spec);
// 局所の述語を作る前に呼ぶ。system なら refuse_system の誤り、同じ名前を取り込み済みなら
// permission_error(import_into, ...) を返す。
[[nodiscard]] std::optional<Cell> check_local(Machine::Impl& machine, std::uint32_t module, std::uint32_t name,
                                              std::uint16_t arity);
// system には利用者の述語を作らない。作るなら permission_error(modify, static_procedure, system:Name/Arity) を返す。
[[nodiscard]] std::optional<Cell> refuse_system(Machine::Impl& machine, std::uint32_t module, std::uint32_t name,
                                                std::uint16_t arity);

// 層（M:、bagof/setof の先頭の ^、葉の中のゴール）を外側からたどるときの巡回の見張り（iso-notes 7.3.3）。次の層は今の層だけで
// 決まるので、前に見た層に戻れば巡回で、巡回しない連なりでは戻らない。見張る層を 1、2、4、… 歩みごとに先へ移す
// Brent の方法で、何も割り当てずに、巡回の前の層の数と周期の数倍の歩みで見つける（式の評価の CycleWatch と同じ考え）。
class LayerWatch {
 public:
  explicit LayerWatch(Cell first) : watched_(first) {}
  // 次の層 cell へ進んだ。見張っている層に戻ったら真。
  [[nodiscard]] bool returned_to(Cell cell) {
    if (cell.raw() == watched_.raw()) return true;
    if (++steps_ == window_) {
      watched_ = cell;
      steps_ = 0;
      window_ *= 2;
    }
    return false;
  }

 private:
  Cell watched_;
  std::size_t steps_ = 0;
  std::size_t window_ = 1;
};

// 節操作の M:Term。term と module を内側の値に置き換える。M: が無ければどちらも変えない。
// 連なりが巡回すれば resource_error(cyclic_term)。各層の検査が先で、無いモジュールの層はその誤りになる。
[[nodiscard]] std::optional<Cell> strip_module(Machine::Impl& machine, Cell& term, std::uint32_t& module);
// M:(H :- B) と (M:H :- B) の両方を、修飾の無い節とそのモジュールにする。
[[nodiscard]] std::optional<Cell> strip_clause(Machine::Impl& machine, Cell& term, std::uint32_t& module);
// 検査済みの項の M: を外す。やり直しで引数を読み直すときに使う。
[[nodiscard]] Cell skip_module(const Machine::Impl& machine, Cell term);
// 節操作が触る述語。自分の述語、次に明示の取り込み。既定の取り込み元は見ない。
// 取り込みに当たれば module と name を取り込み元の値にする。nullptr でも、作る先はその値である。
[[nodiscard]] Predicate* owned_pred(Machine::Impl& machine, std::uint32_t& module, std::uint32_t& name,
                                    std::uint16_t arity);
// 頭を name の名前で作り直す。節 H :- B は頭だけを作り直し、名前が同じなら同じ項を返す。
// as で別名を付けて取り込んだ述語の節は、owned_pred が返す取り込み元の名前の頭で持ち、その頭で照合する。
[[nodiscard]] Cell named_head(Machine::Impl& machine, Cell term, std::uint32_t name);
// meta_predicate/1 の宣言 1 つ（M: は外した後）。誤りは読み込みの診断にする Formal を返す。
[[nodiscard]] std::optional<Cell> read_meta_spec(Machine::Impl& machine, Cell head, std::vector<MetaArg>& args);
// 呼び出しの index 番目の引数。限定する引数で M: が無ければ context:actual にする。
[[nodiscard]] Cell meta_argument(Machine::Impl& machine, const Predicate& predicate, std::uint32_t context,
                                 std::size_t index, Cell actual);
// 限定そのもの。生成コード（rt::qualify）は頭部で限定する引数を知っているので、述語を見ずにこれを呼ぶ。
[[nodiscard]] Cell qualify_goal(Machine::Impl& machine, std::uint32_t context, Cell actual);
// ^ の引数の限定（レビュー H-13）。先頭の ^ の鎖の内側のゴールを qualify_goal で包む。生成コードは rt::qualify_caret。
[[nodiscard]] Cell qualify_caret(Machine::Impl& machine, std::uint32_t context, Cell actual);
// index 番目の引数を限定するなら真。限定の前の実引数では頭部の鍵を引けない。
[[nodiscard]] bool wraps_arg(const Predicate& predicate, std::size_t index);
// 第1引数を限定するなら真。節の第1引数の索引は、限定の前の値では引けない。
[[nodiscard]] bool wraps_first(const Predicate& predicate);
// 述語を作った直後に呼ぶ。保留の宣言があれば述語へ移す。
void adopt_meta(Machine::Impl& machine, Predicate& predicate);
// 性質 meta_predicate(Head) の Head。宣言の無い述語は nullopt。組込は表から作る。
[[nodiscard]] std::optional<Cell> meta_head(Machine::Impl& machine, const Predicate& predicate);
[[nodiscard]] std::optional<Cell> builtin_meta_head(Machine::Impl& machine, std::uint32_t name, std::uint16_t arity);

// 文脈モジュールから見える演算子。user と無いモジュールは user の表だけ。使う間、モジュール表を動かさないこと。
[[nodiscard]] OperatorView op_view(const Machine::Impl& machine, std::uint32_t module);
// モジュールの固有層 local へ 1 つ定義する。退避中の表（set_aside_ops）も含めて拒否を確かめる（ADR 0006 改訂 1）。
[[nodiscard]] OpResult define_local_op(const Machine::Impl& machine, OperatorTable& local, int priority,
                                       Specifier specifier, std::string name);
// module の層に定義する。user なら全体の表。拒否は表を変えない。
[[nodiscard]] OpResult define_op(Machine::Impl& machine, std::uint32_t module, int priority, Specifier specifier,
                                 std::string name);
// from の公開の演算子を into の層へ入れる。use_module/1、except、consult の取り込みで呼ぶ。
[[nodiscard]] std::optional<Cell> import_ops(Machine::Impl& machine, std::uint32_t from, std::uint32_t into);

// user の表へ ops を順に入れる。library(...) を読む間は、退けた利用者の表にも入れる（ADR 0006 の改訂 1）。
// どれかの表が拒否すれば、どの表も変えずに、拒否した ops の位置と理由を返す。
struct UserOpFailure {
  std::size_t index = 0;
  OpResult result = OpResult::Ok;
};
[[nodiscard]] std::optional<UserOpFailure> define_user_ops(Machine::Impl& machine, std::span<const OpDef> ops);
// モジュールの固有層 local へ ops を一括で入れる。列内で op(0, ...) により消去される一時定義は中間衝突させない。
[[nodiscard]] std::optional<UserOpFailure> define_local_ops(const Machine::Impl& machine, OperatorTable& local,
                                                            std::span<const OpDef> ops);
// 単一モジュールの ISO 8.14.3 検証済み公開演算子バッチを正規形 ExportOpSet へ変換する。
// 未検証の無効要素やバッチ内中置・後置衝突を含む場合は安全側へ倒し空の ExportOpSet を返す。
[[nodiscard]] ExportOpSet make_export_ops(std::span<const OpDef> batch);
// reexport 統合時に target 上へ source を適用した際の中置・後置衝突を検査する。
// 衝突時は failed_index に source.visible 側の添字を書き込む。
[[nodiscard]] OpResult check_reexport_ops(const ExportOpSet& target, const ExportOpSet& source,
                                          std::size_t* failed_index = nullptr);
// 検査済みの公開演算子正規形 source を target へ結合する。
void merge_export_ops(ExportOpSet& target, const ExportOpSet& source);
// 演算子の許可エラー Formal 項を作る（ModifyComma は modify、ほかは create）。
[[nodiscard]] Cell op_permission_formal(Machine::Impl& machine, OpResult result, std::string_view name);

// library(...) のファイルを読む間、全体の表（user の層）を退けて ISO の核を置く（ADR 0006 の改訂 1）。退けた表は
// set_aside_ops に積まれ、その間の user の op/3 も受ける。finish() はそれを全体の表に戻す。finish() を呼ばずに
// 抜けると（読み込みの失敗、C++ の例外）、表も退けた表の並びも入る前の形に戻す。
class CoreOperatorScope {
 public:
  explicit CoreOperatorScope(Machine::Impl& machine);
  ~CoreOperatorScope();
  CoreOperatorScope(const CoreOperatorScope&) = delete;
  CoreOperatorScope& operator=(const CoreOperatorScope&) = delete;
  void finish();

 private:
  Machine::Impl& machine_;
  std::vector<OperatorTable> saved_aside_;
  OperatorTable saved_ops_;
  bool restored_ = false;
};

// user の述語は N/A、ほかは M:N/A（iso-notes 第5節の決定 A）。
[[nodiscard]] Cell module_indicator(Machine::Impl& machine, std::uint32_t module, std::uint32_t name,
                                    std::uint16_t arity);

}
