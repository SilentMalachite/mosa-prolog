#pragma once

// 項はヒープ上の Cell だけ。別の構文木は作らない。優先度は ISO 6.3.4。

#include "mosa/heap.hpp"
#include "mosa/lexer.hpp"
#include "mosa/operator_table.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mosa {

enum class DoubleQuotes { Codes, Chars, Atom };

struct VarName {
  std::string name;
  Cell cell;
};

struct ReadTerm {
  Cell term{};
  std::vector<VarName> names;
  std::vector<VarName> singletons;
  // 匿名を含む、最初の出現順。`_` は出現のたびに別の要素。
  std::vector<Cell> variables;
  // 項の最初のトークンの位置。mosac の診断が Prolog の行で知らせる（計画 Task 5）。
  std::size_t line = 1;
  std::size_t column = 1;
};

struct ReadOutcome {
  std::optional<ReadTerm> term;
  bool eof = false;
  std::optional<SyntaxFailure> failure;
};

class Reader {
 public:
  Reader(std::string_view source, Heap& heap, OperatorView operators,
         DoubleQuotes quotes = DoubleQuotes::Codes, const CharConv* conv = nullptr);

  [[nodiscard]] ReadOutcome next();
  // 単一の問い合わせでは空入力と、終止符の後の別の項を許さない。
  [[nodiscard]] ReadOutcome single();
  [[nodiscard]] std::size_t consumed() const { return lexer_.offset(); }
  [[nodiscard]] bool unclosed_at_end() const { return lexer_.unclosed_at_end(); }
  void set_quotes(DoubleQuotes quotes) { quotes_ = quotes; }
  void set_fullwidth(bool on) { lexer_.set_fullwidth(on); }
  void set_skip_bom(bool on) { lexer_.set_skip_bom(on); }
  void set_conversion_end(std::size_t byte) { lexer_.set_conversion_end(byte); }
  // 真なら終止符なしで入力末尾（EOF）に達した項も受理する（term_to_atom/2 が合成の改行・終止符を足さずに読むため、L-7）。
  void set_allow_eof_end(bool on) { allow_eof_end_ = on; }
  // 読み込み中に module/2 で文脈が替わる。次の項から、その見え方で読む。
  void set_operators(OperatorView operators) { operators_ = operators; }

 private:
  struct Parsed {
    Cell term{};
    int priority = 0;
    std::optional<SyntaxFailure> failure;
    // 枠を積んで続きを待つ印。term はまだ無い。
    bool pushed = false;
  };

  // 入れ子 1 段を C++ の 1 フレームでなく枠 1 つで持つ。1 MiB のスタックでも深い項が読める（ADR 0011 改訂 4）。
  enum class FrameKind : std::uint8_t { Prefix, Infix, Args, List, ListTail, Paren, Curly };
  struct Frame {
    FrameKind kind;
    int outer_max;            // この枠の結果が満たす最大優先順位
    int want;                 // いま待つ被演算子の最大優先順位
    OpDef op{};               // Prefix, Infix
    Cell left{};              // Infix
    std::string functor;      // Args
    std::vector<Cell> items;  // Args, List, ListTail
  };

  struct VarRec {
    std::string name;
    Cell cell;
    int count = 0;
  };

  [[nodiscard]] Scan peek();
  Scan consume();
  [[nodiscard]] Parsed parse_expr(int max_priority);          // 入口。ループを回す
  [[nodiscard]] Parsed parse_primary(int want);               // 1 つの基本項。枠を積んだときは pushed を返す
  [[nodiscard]] Parsed follow(Parsed have, int current_max);  // 中置・後置。中置なら Infix を積んで pushed
  [[nodiscard]] Parsed reduce(Frame frame, Parsed have);      // 枠を 1 つ降ろして項を作る
  [[nodiscard]] static Parsed pushed_mark();
  [[nodiscard]] Parsed parse_literal();
  [[nodiscard]] Parsed parse_name(int max_priority);
  // 括弧は開きを消費して枠を積み、pushed を返す。閉じと区切りは中の項が読めてから reduce_* が見る。
  [[nodiscard]] Parsed parse_paren(int outer_max);
  [[nodiscard]] Parsed parse_list(int outer_max);
  // [|] の | は原子にしない。直後が項なら字句を戻して今の読みに任せる。
  [[nodiscard]] Parsed reject_headless_bar();
  // 槽の先頭のコンマは原子にしない。区切りのままでは項が無い。
  [[nodiscard]] Parsed reject_empty_comma();
  // 引数の槽の先頭。1024 個の後の槽は溢れ、先頭のコンマは項が無い。
  [[nodiscard]] Parsed open_argument(std::size_t filled);
  [[nodiscard]] Parsed take_bar_tail(Frame list);
  [[nodiscard]] Parsed parse_curly(int outer_max);
  [[nodiscard]] Parsed parse_arguments(std::string functor, int outer_max);
  [[nodiscard]] Parsed reduce_args(Frame frame, Parsed arg);
  [[nodiscard]] Parsed reduce_list(Frame frame, Parsed elem);
  [[nodiscard]] Parsed reduce_list_tail(Frame frame, Parsed rest);
  [[nodiscard]] Parsed reduce_paren(Parsed inner);
  [[nodiscard]] Parsed reduce_curly(Parsed inner);
  [[nodiscard]] Cell compound(std::string_view name, std::span<const Cell> args);
  [[nodiscard]] Parsed call_or_atom(std::string name, int outer_max);
  [[nodiscard]] Parsed atom_named(std::string_view name);
  [[nodiscard]] Cell intern_variable(std::string name);
  [[nodiscard]] Cell make_string(std::string_view text);
  [[nodiscard]] bool can_start(const Token& token, int max_priority) const;
  [[nodiscard]] bool semicolon_call(const Token& token);
  [[nodiscard]] std::optional<OpDef> find_prefix(std::string_view name, int max_priority) const;
  [[nodiscard]] std::optional<OpDef> find_follower(std::string_view name, int left_priority,
                                                   int max_priority) const;
  // 不正な項の終止符まで進める。確認の空白はトークンに含めない。
  void absorb_full_stop(const Scan& offending);
  [[nodiscard]] Parsed failure_of(const Scan& scan) const;
  [[nodiscard]] Parsed bad_token(const Token& token) const;
  [[nodiscard]] Parsed max_arity(const Token& token) const;
  [[nodiscard]] static bool is_closer(std::string_view text);

  Lexer lexer_;
  Heap& heap_;
  OperatorView operators_;
  DoubleQuotes quotes_;
  Scan pending_{};
  bool has_pending_ = false;
  std::vector<VarRec> vars_;
  // 名前から vars_ の添字を引く表。vars_ を線形に探すと、相異なる変数の多い項の読みが 2 乗になる
  // （全体レビュー推奨4）。vars_ と一緒に next() で空にする。
  std::unordered_map<std::string, std::size_t> var_index_;
  std::vector<Cell> occurrences_;
  std::vector<Frame> frames_;
  bool allow_eof_end_ = false;
};

}
