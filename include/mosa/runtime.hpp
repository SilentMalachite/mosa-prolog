#pragma once

// 生成コードが include する唯一のヘッダ（ADR 0009）。Machine::Impl は中身を見せない。
// セルを読む関数と項を書く put_* はここで inline に展開し、libmosa の外の呼び出しは下の宣言だけにする。
// 宣言の形は計画 Task 3 の Interfaces が正で、翻訳器（Task 4）はこの名前をそのまま出す。

#include "mosa/cell.hpp"
#include "mosa/goal_word.hpp"
#include "mosa/machine.hpp"

// array は生成コードが引数とセルの並びに使う。生成コードは標準ヘッダもこのヘッダからだけ得る。
#include <array>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace mosa::rt {

struct Regs;
// トランポリン 1 歩の間だけ単一の Impl::native_regs と非ルートのレジスタ状態を占有する。
// 生成コードは install_unit / load_program / consult / query へ直接再入せず call_goal でゴールを積む（query / next 再入は常に禁止）。
// 節入口（state == kCall）の手書きテスト専用フックで install_unit / load_program / consult へ再入する場合に限り、再入前に
// frame_cont 等を退避して RootScope で保護し、再入後は regs と frame を一切読まず proceed / fail のみで抜ける条件で許容する。
using NativeProc = void (*)(Machine::Impl& machine, Regs& regs, std::uint64_t frame, std::uint32_t state);
struct UnitTag { char unused = 0; };  // 翻訳単位ごとに constinit で 1 つ置く。番地だけを使う
struct UnitState;                     // Machine ごとの単位の表。internal.hpp で定義する
struct NativeEntry { std::string_view module; std::string_view name; std::uint16_t arity;
                     std::uint64_t fingerprint; NativeProc proc; };
struct NativeCallee { std::string_view module; std::string_view name; std::uint16_t arity; };
enum class DispatchKind : std::uint8_t { Atom, Int, Big, Float, List, Fun };
struct DispatchSpec {
  DispatchKind kind;
  std::uint16_t arity;
  std::uint32_t atom_slot;
  std::uint64_t bits;
  std::span<const std::uint32_t> states;
  std::uint16_t key_arg = 0;

  constexpr DispatchSpec(DispatchKind spec_kind, std::uint16_t spec_arity, std::uint32_t spec_atom_slot,
                         std::uint64_t spec_bits, std::span<const std::uint32_t> spec_states,
                         std::uint16_t spec_key_arg = 0)
      : kind(spec_kind), arity(spec_arity), atom_slot(spec_atom_slot), bits(spec_bits), states(spec_states),
        key_arg(spec_key_arg) {}
};
struct NativeUnit {
  std::string_view name{};
  std::string_view source{};
  const UnitTag* tag = nullptr;
  std::span<const NativeEntry> entries{};      // 添字 = interpret_clause の entry
  std::span<const std::string_view> atoms{};   // 添字 = regs.atoms の添字
  std::span<const NativeCallee> calls{};       // 添字 = call_goal の number
  std::span<const std::span<const DispatchSpec>> dispatches{};

  constexpr NativeUnit() = default;
  constexpr NativeUnit(std::string_view unit_name, std::string_view unit_source, const UnitTag* unit_tag,
                       std::span<const NativeEntry> unit_entries, std::span<const std::string_view> unit_atoms,
                       std::span<const NativeCallee> unit_calls)
      : name(unit_name), source(unit_source), tag(unit_tag), entries(unit_entries), atoms(unit_atoms),
        calls(unit_calls) {}
  constexpr NativeUnit(std::string_view unit_name, std::string_view unit_source, const UnitTag* unit_tag,
                       std::span<const NativeEntry> unit_entries, std::span<const std::string_view> unit_atoms,
                       std::span<const NativeCallee> unit_calls,
                       std::span<const std::span<const DispatchSpec>> unit_dispatches)
      : name(unit_name), source(unit_source), tag(unit_tag), entries(unit_entries), atoms(unit_atoms),
        calls(unit_calls), dispatches(unit_dispatches) {}
};
inline constexpr std::size_t kMaxRegArgs = 16;
inline constexpr std::uint32_t kTailLoopBudget = 64;
inline constexpr std::uint64_t kRegFrame = ~std::uint64_t{0} - 1;  // kNoFrame (UINT64_MAX) と異なるレジスタ枠番兵
struct Regs {
  const std::uint64_t* words;
  const std::uint32_t* atoms;
  const UnitState* unit;
  std::size_t cut;
  Cell* reg_args;
  std::uint64_t* reg_cont;
  std::uint32_t* reg_module;
  std::uint32_t tail_budget = 0;
  bool tail_loop = false;
};

inline constexpr std::size_t kFrameHead = 4;    // ゴール枠の頭。引数は frame + 4 + i
inline constexpr std::size_t kNativeVars = 5;   // Ctrl::Native の変数は frame + 5 + i
inline constexpr std::uint64_t kNativeBit = std::uint64_t{1} << 63;
inline constexpr std::uint64_t kNativeCountMask = 0x1FFFFFU;  // Ctrl::Native 語 1 の変数個数欄（bits 32..52）
inline constexpr unsigned kNativeUnitShift = 53;              // Ctrl::Native 語 1 の単位スロット欄（bits 53..62）
inline constexpr std::uint32_t kNativeUnitUnknown = 0x3FFU;
inline constexpr std::uint32_t kCall = 0;

// 節は 1 から数える。goal 0 は節の頭部に入る状態なので、状態 0（呼び出し）と重ならない。
[[nodiscard]] constexpr std::uint32_t state_of(std::uint32_t clause, std::uint32_t goal) {
  return (clause << 16) | goal;
}

// inline（libmosa を呼ばない）
[[nodiscard]] inline const std::uint64_t* cell_words(Cell cell) {
  return std::bit_cast<const std::uint64_t*>(cell.raw() & ~std::uint64_t{7});
}

[[nodiscard]] inline Cell deref(Cell cell) {
  while (cell.tag() == Tag::Ref) {
    const Cell next{*cell_words(cell)};
    if (next.raw() == cell.raw()) return cell;
    cell = next;
  }
  return cell;
}

[[nodiscard]] inline bool unbound(Cell cell) { return cell.tag() == Tag::Ref && *cell_words(cell) == cell.raw(); }
[[nodiscard]] inline Cell head(Cell list) { return Cell{cell_words(list)[0]}; }
[[nodiscard]] inline Cell tail(Cell list) { return Cell{cell_words(list)[1]}; }

// pack_functor と比べる。アトムの番号は単位の atoms から引いた値を使う。
[[nodiscard]] inline std::uint64_t functor_word(Cell structure) { return cell_words(structure)[0]; }
[[nodiscard]] inline Cell struct_arg(Cell structure, std::size_t index) {
  return Cell{cell_words(structure)[index + 1]};
}

[[nodiscard]] inline Cell atom_cell(std::uint32_t atom) {
  return Cell{(static_cast<std::uint64_t>(atom) << 3) | static_cast<std::uint64_t>(Tag::Atom)};
}

// 61 ビット即値整数（Tag::Int）の範囲とオーバーフロー検査付きの constexpr 補助（ADR 0009 改訂）。
// 呼び手は Tag::Int から取り出した値（[-2^60, 2^60 - 1]）だけを渡す前提で、符号付き 64 ビット UB を起こさない。
inline constexpr std::int64_t kSmallMin = -(std::int64_t{1} << 60);
inline constexpr std::int64_t kSmallMax = (std::int64_t{1} << 60) - 1;

[[nodiscard]] constexpr bool is_small_int(std::int64_t value) {
  return value >= kSmallMin && value <= kSmallMax;
}

[[nodiscard]] constexpr bool small_neg(std::int64_t a, std::int64_t& out) {
  out = -a;  // |a| <= 2^60 のため int64_t では溢れない。-kSmallMin == 2^60 のみ false
  return is_small_int(out);
}

[[nodiscard]] constexpr bool small_add(std::int64_t a, std::int64_t b, std::int64_t& out) {
  out = a + b;  // |a + b| <= 2^61 < 2^63 - 1 のため UB なし
  return is_small_int(out);
}

[[nodiscard]] constexpr bool small_sub(std::int64_t a, std::int64_t b, std::int64_t& out) {
  out = a - b;  // |a - b| <= 2^61 < 2^63 - 1 のため UB なし
  return is_small_int(out);
}

[[nodiscard]] constexpr bool small_mul(std::int64_t a, std::int64_t b, std::int64_t& out) {
  const std::uint64_t ua =
      a < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(a) : static_cast<std::uint64_t>(a);
  const std::uint64_t ub =
      b < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(b) : static_cast<std::uint64_t>(b);
  if ((ua | ub) < (std::uint64_t{1} << 30)) {
    out = a * b;  // |a * b| < 2^60 のため符号付き乗算でも溢れない
    return true;
  }
  if (ua == 0 || ub == 0) {
    out = 0;
    return true;
  }
  const bool neg = (a < 0) != (b < 0);
  const std::uint64_t limit = neg ? (std::uint64_t{1} << 60) : ((std::uint64_t{1} << 60) - 1);
  if (ua > limit / ub) return false;
  const std::uint64_t prod = ua * ub;
  out = neg ? static_cast<std::int64_t>(std::uint64_t{0} - prod) : static_cast<std::int64_t>(prod);
  return true;
}

[[nodiscard]] constexpr bool small_quot(std::int64_t a, std::int64_t b, std::int64_t& out) {
  if (b == 0) return false;
  out = a / b;  // C++20 の 0 方向丸め（ISO // と一致）。kSmallMin / -1 == 2^60 は is_small_int で false
  return is_small_int(out);
}

[[nodiscard]] constexpr bool small_mod(std::int64_t a, std::int64_t b, std::int64_t& out) {
  if (b == 0) return false;
  std::int64_t r = a % b;
  if (r != 0 && ((r < 0) != (b < 0))) r += b;  // ISO 床剰余（結果は常に 61bit 範囲内）
  out = r;
  return true;
}

[[nodiscard]] constexpr bool small_rem(std::int64_t a, std::int64_t b, std::int64_t& out) {
  if (b == 0) return false;
  out = a % b;  // C++20 剰余（ISO rem と一致、結果は常に 61bit 範囲内）
  return true;
}

// 即値の範囲だけ。外は put_int_box。Heap::integer と同じ境界で、翻訳器が値で振り分ける。
[[nodiscard]] inline Cell small_int(std::int64_t value) {
  return Cell{(static_cast<std::uint64_t>(value) << 3) | static_cast<std::uint64_t>(Tag::Int)};
}

// mosac --debug の生成コードと Release 版 libmosa では NDEBUG の有無が異なる。
// assert を含むアクセサは翻訳単位ごとに定義し、展開結果の違いによる単一定義規則違反を防ぐ。
[[nodiscard]] static inline Cell arg(const Regs& regs, std::uint64_t frame, std::size_t index) {
  if (frame == kRegFrame) {
    assert(index < kMaxRegArgs);
    return regs.reg_args[index];
  }
  assert(frame != ~std::uint64_t{0} && regs.words[frame] != 0 && index < goal_word_arity(regs.words[frame + 1]));
  return Cell{regs.words[frame + kFrameHead + index]};
}
static inline void set_reg_arg(const Regs& regs, std::size_t index, Cell value) {
  assert(index < kMaxRegArgs);
  regs.reg_args[index] = value;
}
[[nodiscard]] static inline Cell var(const Regs& regs, std::uint64_t frame, std::size_t index) {
  assert(frame != kRegFrame && frame != ~std::uint64_t{0} && regs.words[frame] == 0 &&
         (regs.words[frame + 1] & kNativeBit) != 0 &&
         index < static_cast<std::size_t>((regs.words[frame + 1] >> 32) & kNativeCountMask));
  return Cell{regs.words[frame + kNativeVars + index]};
}
// Ctrl::Native 再開枠（語 0 == 0 かつ語 1 に kNativeBit）に保存された述語自身のカット境界を読む。節入口（kCall）は regs.cut を使う。
[[nodiscard]] static inline std::uint64_t frame_cut(const Regs& regs, std::uint64_t frame) {
  assert(frame != kRegFrame && frame != ~std::uint64_t{0} && regs.words[frame] == 0 &&
         (regs.words[frame + 1] & kNativeBit) != 0);
  return regs.words[frame + 2];
}
// ヒープ上の枠（Ctrl::Native 再開枠など、kRegFrame になり得ない枠）の継続を分岐なしで読む。
[[nodiscard]] static inline std::uint64_t heap_cont(const Regs& regs, std::uint64_t frame) {
  assert(frame != kRegFrame && frame != ~std::uint64_t{0});
  return regs.words[frame + 3];
}
[[nodiscard]] static inline std::uint64_t frame_cont(const Regs& regs, std::uint64_t frame) {
  if (frame == kRegFrame) return *regs.reg_cont;
  assert(frame != ~std::uint64_t{0});
  return regs.words[frame + 3];
}
static inline void set_reg_cont(const Regs& regs, std::uint64_t cont) {
  assert(cont != kRegFrame);
  *regs.reg_cont = cont;
}
// 呼び手の文脈モジュール（ADR 0006・0031）。kRegFrame はレジスタから、ヒープ上のゴール枠は語 1 から読む。
[[nodiscard]] static inline std::uint32_t frame_module(const Regs& regs, std::uint64_t frame) {
  if (frame == kRegFrame) return *regs.reg_module;
  assert(frame != ~std::uint64_t{0} && regs.words[frame] != 0);
  return goal_word_module(regs.words[frame + 1]);
}

// small_int の逆。制御構文は選択点の高さを継続枠の変数（整数セル）で運ぶ。符号付きの右シフトは C++20 で算術。
[[nodiscard]] inline std::int64_t small_value(Cell cell) { return static_cast<std::int64_t>(cell.raw()) >> 3; }

// alloc で取った塊に項を書く。番地はヒープの語そのもので、未束縛の変数は自分を指す。
[[nodiscard]] inline Cell put_ref(std::uint64_t* slot) {
  const auto address = std::bit_cast<std::uint64_t>(slot);
  *slot = address;
  return Cell{address};
}
[[nodiscard]] inline Cell put_list(std::uint64_t* slot, Cell first, Cell rest) {
  slot[0] = first.raw();
  slot[1] = rest.raw();
  return Cell{std::bit_cast<std::uint64_t>(slot) | static_cast<std::uint64_t>(Tag::Lis)};
}
[[nodiscard]] inline Cell put_struct(std::uint64_t* slot, std::uint32_t atom, std::span<const Cell> args) {
  // Heap::structure と同じく、項数欄を超えたら黙って詰めずに止める（全体レビュー推奨4）。
  if (args.size() > kMaxFunctorArity) throw ResourceLimit("heap_limit");
  slot[0] = pack_functor(atom, static_cast<std::uint16_t>(args.size()));
  for (std::size_t index = 0; index < args.size(); ++index) slot[index + 1] = args[index].raw();
  return Cell{std::bit_cast<std::uint64_t>(slot) | static_cast<std::uint64_t>(Tag::Str)};
}
[[nodiscard]] inline Cell put_int_box(std::uint64_t* slot, std::int64_t value) {
  *slot = std::bit_cast<std::uint64_t>(value);
  return Cell{std::bit_cast<std::uint64_t>(slot) | static_cast<std::uint64_t>(Tag::IntBox)};
}
[[nodiscard]] inline Cell put_float(std::uint64_t* slot, double value) {
  *slot = std::bit_cast<std::uint64_t>(value);
  return Cell{std::bit_cast<std::uint64_t>(slot) | static_cast<std::uint64_t>(Tag::Float)};
}
// int64 に入らない整数（ADR 0025）。slot から 1 + magnitude.size() 語を使う。Heap::big と同じ形に書くので、翻訳器は
// 正規形（int64 に入る値は Big にしない、最上位の語は 0 でない）の IR の定数だけを渡す。
[[nodiscard]] inline Cell put_big(std::uint64_t* slot, bool negative, std::span<const std::uint64_t> magnitude) {
  slot[0] = big_header(magnitude.size(), negative);
  for (std::size_t index = 0; index < magnitude.size(); ++index) slot[index + 1] = magnitude[index];
  return Cell{std::bit_cast<std::uint64_t>(slot) | static_cast<std::uint64_t>(Tag::Big)};
}

// libmosa の外の呼び出しはこれだけ
[[nodiscard]] bool install_unit(Machine& machine, const NativeUnit& unit);  // source を読み、読み終えたら表を作って付ける
// 根でない単位（ADR 0027）。単位のファイルが埋め込みにあり、起動時の読み込みがまだ読んでいなければ、読まず、付けず、真。
// それ以外は install_unit と同じ。条件の分岐がビルド時と違っても、mosa が読まないファイルを実行ファイルも読まない。
[[nodiscard]] bool install_loaded_unit(Machine& machine, const NativeUnit& unit);
[[nodiscard]] Regs regs(Machine::Impl& machine, const UnitTag& unit);       // 手書きコード・テスト用。tag の番地で単位を引く
[[nodiscard]] std::uint64_t* alloc(Machine::Impl& machine, std::size_t count);  // 節ごとに 1 塊
void bind(Machine::Impl& machine, Cell variable, Cell value);                 // 最新の選択点より古ければトレイル
[[nodiscard]] bool unify(Machine::Impl& machine, Cell left, Cell right);     // 変数と同じセルの近道のあと do_unify
void call_goal(Machine::Impl& machine, const Regs& regs, std::uint32_t number, std::span<const Cell> args,
               std::uint64_t cont, std::size_t cut);
// 自己末尾ループの継続可否（残り予算 > 0、GC 閾値未満、halt/abort/pending_cleanups/デバッガ無し、同一関数・同一単位でアタッチ中かつ !prefers_heap）を判定し、
// 真なら残り予算を 1 減らして native_name/module/arity/pred/cut と regs.cut・regs.tail_loop を更新して返す。
[[nodiscard]] bool can_tail_loop(Machine::Impl& machine, Regs& regs, NativeProc self, std::uint32_t callee);
[[nodiscard]] std::uint64_t resume_frame(Machine::Impl& machine, const Regs& regs, NativeProc proc,
                                         std::uint32_t state, std::size_t cut, std::uint64_t cont,
                                         std::span<const Cell> vars);
[[nodiscard]] std::uint64_t push_alternative(Machine::Impl& machine, const Regs& regs, std::uint64_t frame,
                                             NativeProc proc, std::span<const std::uint32_t> states,
                                             std::span<const std::uint32_t> other = {});  // cut = regs.cut
[[nodiscard]] std::span<const std::uint32_t> lookup_dispatch(const Machine::Impl& machine, const Regs& regs,
                                                             std::uint32_t table, Cell first);
// UnitState::dispatches[table] に記録された判別引数 key_arg を frame から読んで状態列を引く（ADR 0032）。
[[nodiscard]] std::span<const std::uint32_t> dispatch_first(const Machine::Impl& machine, const Regs& regs,
                                                            std::uint64_t frame, std::uint32_t table);
void cut_to(Machine::Impl& machine, std::size_t barrier);
// cut_to が setup_call_cleanup/3 の後始末を外して積んだか。積んだら生成コードは続きを次の歩みへ回す（ADR 0016）。
[[nodiscard]] bool cleanup_pending(const Machine::Impl& machine);
// Big のセルの索引の鍵（節の鍵と同じ big_key、ADR 0025）。生成コードの第1引数の選び方が、タグを確かめてから呼ぶ
[[nodiscard]] std::uint64_t big_key_of(Cell cell);
void proceed(Machine::Impl& machine, std::uint64_t cont);
void fail(Machine::Impl& machine);
void interpret_clause(Machine::Impl& machine, const Regs& regs, std::uint32_t entry, std::uint64_t frame,
                      std::uint32_t clause);

// 制御構文（計画 Task 7）。枠は resume_frame で作った継続枠で、その状態から生成関数を呼び直す。
[[nodiscard]] std::size_t choice_mark(Machine::Impl& machine);  // 選択点の高さ。条件のカット境界と、切り戻す先
void push_branch(Machine::Impl& machine, std::uint64_t frame, std::size_t cut);  // (A ; B) の B。やり直しで枠の状態へ
[[nodiscard]] std::size_t push_soft(Machine::Impl& machine, std::uint64_t frame, std::size_t cut);  // (A *-> B ; C) の C。印の番号を返す
void soft_commit(Machine::Impl& machine, std::size_t soft_id);  // 条件の成功。else が一番上なら外し、そうでなければ印を付けてやり直しで飛ばす
void push_negation(Machine::Impl& machine, std::uint64_t cont);  // \+ A の床。A が失敗してここへ戻れば cont へ
void throw_term(Machine::Impl& machine, Cell ball);  // throw/1。捕まえる catch まで巻き戻す（C++ の例外は使わない）
// catch/3。recovery は回復ゴールの継続枠。ボールが pattern と単一化できればそこへ進む
void push_catch(Machine::Impl& machine, Cell pattern, std::uint64_t recovery, std::size_t cut);
void catch_exit(Machine::Impl& machine, std::size_t index);  // ゴールを抜けた。index の Catch が一番上なら外し、そうでなければ無効にする
// meta_predicate で限定する引数。M: が無ければ context:actual にする（enter_clause の meta_argument）
[[nodiscard]] Cell qualify(Machine::Impl& machine, Cell actual, std::uint32_t context);
// meta_predicate の ^ の引数。先頭の ^ の鎖の内側を包む（meta_argument と同じ、レビュー H-13）
[[nodiscard]] Cell qualify_caret(Machine::Impl& machine, Cell actual, std::uint32_t context);

// is/2 と算術比較（8.6.1、8.7.1）。生成コードが call_goal を通さず直に呼び、true なら同じ関数で続きを進める。
// 失敗と例外は機械に記してあるので、false なら生成コードは戻るだけでよい。name は誤りの文脈（context(is/2, _) など）に
// 書く述語のアトムで、単位の表 regs.atoms から渡す。呼び出しのたびに名前を引かないため。
enum class Compare : std::uint8_t { Eq, Ne, Lt, Le, Gt, Ge };
[[nodiscard]] bool arith_is(Machine::Impl& machine, std::uint32_t name, Cell left, Cell right);
[[nodiscard]] bool arith_compare(Machine::Impl& machine, Compare op, std::uint32_t name, Cell left, Cell right);

// 生成する main の最初の 1 行。環境変数 MOSA_HEAP_MAX（MiB。解釈できなければ既定）の上限で Machine を作る。
// 上限の予約を OS に断られたら、予約できなかったという文面（鍵 heap_reserve）を標準エラーに出して終了コード 2 で終わる（戻らない）。
[[nodiscard]] std::unique_ptr<Machine> create_machine();

// mosac の main.cpp（計画 Task 5）。start で引数を入れ、embed で原文を置き、install_unit で読んで付け、finish で返す。
// 単位の name が embed したパスなら、install_unit はそのファイルとして読む（読み済みなら付けるだけ）。根の単位だけを
// install_unit で読み、残りは install_loaded_unit で、根の読み込みが読んだファイルの単位だけを付ける。
void start(Machine& machine, int argc, char** argv);  // コンソールを UTF-8 にし、argv[1] 以降を旗 argv にする
void embed(Machine& machine, std::string_view path, std::string_view source);  // include/1 などがファイルより先に引く
// 同じ綴りでも library(N)、.pl を補う指令、補わない consult(N) は別の原文を選びうる（R04）。
enum class SourceKind { File, Library, Consult };
void embed_link(Machine& machine, std::string_view parent, SourceKind kind, std::string_view name,
                std::string_view target);
// 同梱ライブラリ（計画 Task 10）。use_module(library(Name)) は SPEC 第5節の探索（$MOSA_LIB、実行ファイルの横の lib/）
// より先にこの一覧を引く。一覧はプロセスで 1 つで、文面のために作る新しいマシンも同じカタログを読む。
// unit は mosac が lib/Name.pl から出した単位で、原文とメタデータ表（name/entries/atoms/calls/dispatches と全文字列）は
// プロセス一覧側へ所有コピーされる（UnitTag のみ呼び出し元の識別子番地を保持する）。原文だけなら IR のまま動く。
void bundle_library(std::string_view name, std::string_view source);
void bundle_library(std::string_view name, const NativeUnit& unit);
// 記号リンクを経由した library(Name) も、実体と同じ原文・単位を一度だけ読む。
void bundle_library_alias(std::string_view name, std::string_view target);
[[nodiscard]] int finish(Machine& machine, bool loaded);  // 読めなければ診断を出して 1。main は Task 2 の終了コード
// mosac build --interactive（計画 Task 14）。finish と同じ読み込みの後始末のあと、mosa と同じ REPL（run_prepared_session）
// を標準入力から動かす。initialization(main, main) は動かさない。終了コードは halt/1 の値、なければ 0。
[[nodiscard]] int finish_interactive(Machine& machine, bool loaded);
// mosac build --debug の節の追跡（計画 Task 9）。生成コードは kTrace が真のときだけ、節に入るたびに呼ぶ
void trace_clause(std::string_view text);  // text と改行を標準エラーに書く

// mosatest --diff の実行ファイル（計画 Task 11）。mosac emit --units が main.cpp にこの表を出し、diff_main が同じ原文を
// インタプリタ（IR）と翻訳（install_unit）で読んで、試験のゴールごとの出力を比べる。原文は MSVC の字面の上限のために
// 切った断片で、diff_main がつなぐ。files[0] が試験のファイルで、unit が空なら翻訳の単位は無い（組み立てられなかった）。
struct DiffFile { std::string_view key; std::span<const std::string_view> source; NativeUnit (*unit)(std::string_view); };
struct DiffEntry { std::span<const DiffFile> files; std::size_t predicates; std::size_t translated; };
struct DiffLibrary { std::string_view name; std::span<const std::string_view> source; };  // 原文だけを同梱する
[[nodiscard]] int diff_main(int argc, char** argv, std::span<const DiffLibrary> libraries,
                            std::span<const DiffEntry> entries);
}
