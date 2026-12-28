// 計画 Task 4、ADR 0009。モジュールの静的述語から翻訳単位の C++ を組み立てる。
// 述語ごとに、節の関数（emit_head.cpp、emit_body.cpp、emit_inline.cpp、emit_control.cpp）、判別引数で節を選ぶ関数（emit_dispatch.cpp）、状態の switch、
// 生成関数 p_名前_アリティを出し、最後にアトムと呼び先と NativeEntry の表と unit() を置く。
// 生成関数を出す述語は install_unit と同じ native_eligible で選び、指紋も同じ clause_fingerprint で出す。

#include "codegen.hpp"
#include "emit_state.hpp"

#include "mosa/writer.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa::codegen {
namespace {

// 生成コードの補助。どの述語も first_of を使い、same_float は浮動小数の鍵があるときだけ使う。
constexpr std::string_view kHelpers = R"(// 候補の残りを選択点に積んでから先頭の節に入る。push_alternative はこの時点のヒープとトレイルの高さを
// 取るので、節の束縛より先に呼ぶ（enter_user と同じ順）。2 本の span は節の番号の昇順で遅延マージする。
void first_of(Machine::Impl& m, rt::Regs& r, std::uint64_t frame, rt::NativeProc proc, rt::NativeProc run,
              std::span<const std::uint32_t> states, std::span<const std::uint32_t> other = {}) {
  if (states.empty() && other.empty()) return rt::fail(m);
  const bool from_states = other.empty() || (!states.empty() && states.front() <= other.front());
  const std::uint32_t first = from_states ? states.front() : other.front();
  const auto next_states = from_states ? states.subspan(1) : states;
  const auto next_other = from_states ? other : other.subspan(1);
  if (!next_states.empty() || !next_other.empty()) {
    frame = rt::push_alternative(m, r, frame, proc, next_states, next_other);
  }
  run(m, r, frame, first);
}

// 判別引数の浮動小数比較は key_selects（index.cpp）と同じ。NaN どうしは等しく、0.0 と -0.0 は別の鍵（iso-notes 7.2.2）。
[[maybe_unused]] bool same_float(Cell cell, double value) {
  const double actual = std::bit_cast<double>(*rt::cell_words(cell));
  if (actual != actual || value != value) return actual != actual && value != value;
  return std::bit_cast<std::uint64_t>(actual) == std::bit_cast<std::uint64_t>(value);
}

)";

constexpr std::string_view kUsings = "using mosa::Cell;\nusing mosa::Machine;\nusing mosa::Tag;\nnamespace rt = mosa::rt;\n\n";

}  // namespace

// 単位とモジュールの名前は引用したアトムなら改行を含みうる。1 行のコメントを壊さない。縦タブと改頁も、
// // のコメントの中では後ろに空白しか置けない（[lex.comment]）ので、制御文字はまとめて空白にする。
// 行末の \ は次の行をコメントにつなぎ（[lex.phases] の 2）、生成コードが黙って消える。\ の後に空白を置いても
// GCC と Clang はつなぐので、空白でない . を足す。どこに置いても行末になりうるよう、断片ごとにここで直す。
// 行末の ??/ も 3 文字表記なら \ になり、C++20 の GCC は -Wtrigraphs で警告する（MOSA_WERROR では誤り。レビュー L9）。
// 行の中の ??/ と 3 文字表記の他の形は、// のコメントの中では GCC も Clang も警告しない。
std::string comment_safe(std::string_view text) {
  std::string out{text};
  for (char& unit : out) {
    const auto byte = static_cast<unsigned char>(unit);
    if (byte < 0x20 || byte == 0x7F) unit = ' ';
  }
  const auto last = out.find_last_not_of(' ');
  if (last == std::string::npos) return out;
  if (out[last] == '\\' || std::string_view{out}.substr(0, last + 1).ends_with("?\?/")) out += '.';
  return out;
}

namespace {

std::size_t node_count(const IrTerm& term) {
  std::size_t count = 0;
  walk_term(term, [&](const IrTerm&, int) {
    count += 1;
    return true;
  });
  return count;
}

void count_uses(const IrTerm& term, std::vector<int>& uses) {
  walk_term(term, [&](const IrTerm& sub, int) {
    if (sub.tag == IrTag::Var && sub.slot < uses.size()) uses[sub.slot] += 1;
    return true;
  });
}

// コメント用に節を writeq の形で書く。IR を項に戻すのは clause/2 と同じ ir_to_term で、
// 書くヒープは元の Machine を変えないよう写したアトムの表を持つ別の Impl に置く。
class ClauseText {
 public:
  ClauseText(const Impl& source, std::uint32_t module, std::size_t limit)
      : source_(source), module_(module), scratch_(std::make_unique<Impl>(limit)) {
    // 同じ初期化順で組まれるため組み込み表の ID は一致し、scratch_ も項の書き出し専用でゴールを実行しない。
    scratch_->atoms = source.atoms;
  }

  // 節を writeq の形で書いた文（終わりの . を含む）。コメントと --debug の追跡が同じ文を使う。
  [[nodiscard]] std::string text(const Clause& clause) {
    const auto mark = scratch_->heap.size();
    std::vector<Cell> slots;
    const Cell head = ir_to_term(*scratch_, clause.head, slots, false, shared_terms(clause));
    const Cell body = ir_to_term(*scratch_, *clause.body, slots, true, shared_terms(clause));
    const std::vector<VarName> names = var_names(clause, slots);
    WriteOptions options;
    options.numbervars = true;
    options.space_args = true;
    const OperatorView operators = op_view(source_, module_);
    std::string text = write_term(scratch_->heap, operators, head, options, names);
    if (clause.body->tag != IrTag::True) text += " :- " + write_term(scratch_->heap, operators, body, options, names);
    scratch_->heap.truncate(mark);
    return text + full_stop_after(text);
  }

 private:
  // 原文の名前を使う。名前の無い変数（原文の _）は 1 回だけなら _、2 回以上なら _スロット。
  static std::vector<VarName> var_names(const Clause& clause, const std::vector<Cell>& slots) {
    std::vector<int> uses(slots.size(), 0);
    count_uses(clause.head, uses);
    count_uses(*clause.body, uses);
    std::vector<VarName> names;
    for (std::size_t slot = 0; slot < slots.size(); ++slot) {
      if (slots[slot].raw() == 0) continue;
      std::string name = slot < clause.names.size() ? clause.names[slot] : std::string{};
      if (name.empty()) name = uses[slot] <= 1 ? "_" : "_" + std::to_string(slot);
      names.push_back(VarName{std::move(name), slots[slot]});
    }
    return names;
  }

  const Impl& source_;
  std::uint32_t module_;
  std::unique_ptr<Impl> scratch_;
};

bool translatable(const Predicate& predicate, std::uint32_t module) {
  return predicate.module == module && !predicate.dynamic && !predicate.abolished && !predicate.clauses.empty();
}

std::size_t scratch_limit(const Impl& machine, std::uint32_t module) {
  std::size_t nodes = 0;
  for (const Predicate& predicate : machine.predicates) {
    if (!translatable(predicate, module)) continue;
    for (const Clause& clause : predicate.clauses) {
      nodes = std::max(nodes, node_count(clause.head) + node_count(*clause.body));
    }
  }
  // 巨大な節でも乗算があふれず、かつ元マシンの上限を超えて予約しないよう丸める（BUG-10C）。
  const std::size_t limit = machine.heap.limit();
  const std::size_t wanted = nodes > (std::numeric_limits<std::size_t>::max() - 64) / 4
                                 ? std::numeric_limits<std::size_t>::max()
                                 : std::max(std::size_t{1} << 14, nodes * 4 + 64);
  return std::min(wanted, limit);
}

std::string proc_signature(const std::string& proc) {
  return "void " + proc + "(mosa::Machine::Impl& m, mosa::rt::Regs& r, std::uint64_t frame, std::uint32_t state)";
}

std::string proc_text(const std::string& fn_name, const std::string& proc,
                      const std::vector<std::pair<std::uint32_t, std::string>>& cases) {
  std::string out = proc_signature(fn_name) + " {\n";
  out += "  switch (state) {\n    case rt::kCall: return " + proc + "_call(m, r, frame);\n";
  for (const auto& [state, statement] : cases) {
    out += "    case " + state_text(state >> 16, state & 0xFFFFU) + ": " + statement + "\n";
  }
  return out + "    default: return rt::fail(m);\n  }\n}\n\n";
}

// 自己末尾再帰述語の公開エントリ。kTailLoopBudget 周まで run_loop に戻らず内部 1 ステップ関数を繰り返す。
std::string tail_loop_proc_text(const std::string& proc) {
  std::string out = proc_signature(proc) + " {\n";
  out += "  r.tail_budget = rt::kTailLoopBudget;\n";
  out += "  while (true) {\n";
  out += "    " + proc + "_step(m, r, frame, state);\n";
  out += "    if (!r.tail_loop) return;\n";
  out += "    r.tail_loop = false;\n";
  out += "    frame = rt::kRegFrame;\n";
  out += "    state = rt::kCall;\n";
  out += "  }\n}\n\n";
  return out;
}

// 1 つの字面に入れるバイトの上限。MSVC は 1 つの字面に長さの上限があり、隣の字面とつないだ後も 64 KiB を超えると
// Clang が -Woverlength-strings を出す。8 進のエスケープでも 4 倍の 8,192 文字に収まる。
constexpr std::size_t kLiteralChunk = 2048;

// 追跡の文の式。長い文は切った字面を実行時につなぐ（2 万要素のリストの節で 128 KB になった）。
std::string trace_text(std::string_view text) {
  if (text.size() <= kLiteralChunk) return string_literal(text);
  std::string out = "std::string{" + string_literal(text.substr(0, kLiteralChunk)) + "}";
  for (std::size_t at = kLiteralChunk; at < text.size(); at += kLiteralChunk) {
    out += ".append(" + string_literal(text.substr(at, kLiteralChunk)) + ")";
  }
  return out;
}

// 長い名前の置き場（レビュー H-31）。アトムと呼び先と NativeEntry の表は constexpr の string_view なので、追跡の文の
// ように実行時につなげず、隣の字面に分けても 1 つの字面になる。kLiteralChunk を超える名前は char の配列にし、表は
// その配列を指す。同じ名前は 1 つの配列を使う（呼び先の名前はアリティごとの行に出る）。
struct TextPool {
  std::vector<std::string> texts;

  [[nodiscard]] std::string view(std::string_view text) {
    if (text.size() <= kLiteralChunk) return string_literal(text);
    std::size_t index = 0;
    while (index < texts.size() && texts[index] != text) ++index;
    if (index == texts.size()) texts.emplace_back(text);
    return "std::string_view{kText" + std::to_string(index) + ".data(), " + std::to_string(text.size()) + "}";
  }
};

// string_literal と同じく、表示できる ASCII のほかは 3 桁の 8 進にする。字面ではないので ? はそのまま置ける。
std::string char_literal(char unit) {
  const auto byte = static_cast<unsigned char>(unit);
  if (unit == '\'' || unit == '\\') return std::string{"'\\"} + unit + "'";
  if (byte >= 0x20 && byte < 0x7F) return std::string{"'"} + unit + "'";
  return std::string{"'\\"} + static_cast<char>('0' + (byte >> 6)) + static_cast<char>('0' + ((byte >> 3) & 7)) +
         static_cast<char>('0' + (byte & 7)) + "'";
}

std::string pool_text(const TextPool& pool) {
  std::string out;
  for (std::size_t index = 0; index < pool.texts.size(); ++index) {
    const std::string& text = pool.texts[index];
    out += "constexpr std::array<char, " + std::to_string(text.size()) + "> kText" + std::to_string(index) + "{";
    for (std::size_t at = 0; at < text.size(); ++at) out += (at == 0 ? "" : ", ") + char_literal(text[at]);
    out += "};\n";
  }
  return out.empty() ? out : out + "\n";
}

// 節に入る状態（goal 0）の case の前に追跡を置く。kTrace は単位の constexpr bool で、偽なら if constexpr が
// 文字列ごと捨てる。追跡の文はコメントと同じ文にする（生成コードを読む人が対応を目で引ける）。
void add_trace(std::vector<std::pair<std::uint32_t, std::string>>& cases, const std::vector<std::string>& texts) {
  for (auto& [state, statement] : cases) {
    const std::uint32_t clause = state >> 16;
    if ((state & 0xFFFFU) != 0 || clause == 0 || clause > texts.size()) continue;
    statement = "if constexpr (kTrace) rt::trace_clause(" + trace_text(texts[clause - 1]) + "); " + statement;
  }
}

// 単位の中の文面。helpers は無名の名前空間、procs はその外に置く。
struct UnitText {
  std::string forward;
  std::string helpers;
  std::string procs;
  std::string entries;
  std::size_t entry_count = 0;
  TextPool texts;
};

std::string pred_label(const Impl& machine, const Predicate& predicate) {
  return comment_safe(machine.atoms.name(predicate.name)) + "/" + std::to_string(predicate.arity);
}

std::pair<std::uint32_t, std::string> interpreted_case(std::uint32_t clause, const std::string& entry) {
  return {rt::state_of(clause, 0),
          "return rt::interpret_clause(m, r, " + entry + ", frame, " + std::to_string(clause) + ");"};
}

// 訳した述語の定義、入口の宣言、入口の表の行を出す。emit_predicate から分けた（60 行を超えたため、レビュー R-L12）。
void publish_predicate(const Impl& machine, UnitTables& tables, const Predicate& predicate, const std::string& proc,
                       std::vector<std::pair<std::uint32_t, std::string>>& cases, const std::vector<std::string>& texts,
                       bool has_tail_loop, UnitText& text) {
  add_trace(cases, texts);
  if (has_tail_loop) text.helpers += proc_signature(proc + "_step") + ";\n\n";
  text.helpers += dispatch_text(tables, predicate, proc, has_tail_loop);
  text.forward += proc_signature(proc) + ";\n";
  if (has_tail_loop) {
    text.helpers += proc_text(proc + "_step", proc, cases);
    text.procs += tail_loop_proc_text(proc);
  } else {
    text.procs += proc_text(proc, proc, cases);
  }
  // 2 つの view は別の文で呼ぶ。+ の被演算子の評価の順は決まっておらず、配列の番号がコンパイラで変わる（GCC で見た）。
  const std::string module_text = text.texts.view(machine.atoms.name(predicate.module));
  const std::string name_text = text.texts.view(machine.atoms.name(predicate.name));
  text.entries += "    rt::NativeEntry{" + module_text + ", " + name_text + ", " + std::to_string(predicate.arity) +
                  ", std::uint64_t{" + hex64(clause_fingerprint(machine.atoms, predicate)) + "}, &" + proc + "},\n";
}

// 生成関数を 1 つ出す。どの節も IR のままなら出さない（出しても interpret_clause を呼ぶだけになる）。
void emit_predicate(const Impl& machine, UnitTables& tables, ClauseText& writer, const Predicate& predicate,
                    UnitText& text, EmitResult& result, bool trace) {
  std::vector<std::string> texts;
  std::string comments;
  for (const Clause& clause : predicate.clauses) {
    texts.push_back(writer.text(clause));
    comments += "// % " + comment_safe(texts.back()) + "\n";
  }
  const std::string label = pred_label(machine, predicate);
  if (!native_eligible(machine, predicate)) {
    result.interpreted += live_count(predicate);
    text.helpers += "// " + label + " は install_unit が付けない述語なので IR のまま動かす。\n" + comments + "\n";
    return;
  }
  std::vector<bool> plans;
  std::size_t native = 0;
  // 節の番号が 16 ビットに入らない述語は、丸ごと IR のまま動かす。今の関数の中に出す入れ子が kInlineDepth 段を超える
  // 節も IR のまま動かす。発出がその深さで C++ の呼び出しを重ねるからで、IR は深さによらず動く（ADR 0011 の改訂 5）。
  const bool fits = predicate.clauses.size() <= kStateField;
  for (const Clause& clause : predicate.clauses) {
    plans.push_back(fits && translatable_body(machine, *clause.body) && inline_nesting_fits(machine, *clause.body));
    native += plans.back() ? 1 : 0;
  }
  if (native == 0) {
    result.interpreted += predicate.clauses.size();
    text.helpers += "// " + label + " はどの節も IR のまま動かす。\n" + comments + "\n";
    return;
  }
  const std::string proc = "p" + mangle(machine.atoms.name(predicate.name)) + "_" + std::to_string(predicate.arity);
  const std::string entry = std::to_string(text.entry_count++);
  std::vector<std::pair<std::uint32_t, std::string>> cases;
  // always_pushes_choice は全節を走査しうるため、末尾呼び出しごとに繰り返さない。
  const bool allow_tail_loop = !trace && predicate.arity <= rt::kMaxRegArgs && !always_pushes_choice(predicate);
  bool has_tail_loop = false;
  text.helpers += comments;
  for (std::uint32_t index = 0; index < predicate.clauses.size(); ++index) {
    const std::uint32_t clause = index + 1;
    if (!plans[index]) {
      cases.push_back(interpreted_case(clause, entry));
      continue;
    }
    ClauseCode code = emit_clause(machine, tables, predicate, ClauseName{proc, clause}, allow_tail_loop);
    // 再開点の番号が 16 ビットに入らない節と、継続枠の変数が kFrameCells を超えた節は、生成コードを捨てて IR のまま動かす。
    if (code.oversized) {
      native -= 1;
      cases.push_back(interpreted_case(clause, entry));
      continue;
    }
    has_tail_loop = has_tail_loop || code.has_tail_loop;
    text.helpers += code.functions;
    for (auto& item : code.cases) cases.push_back(std::move(item));
  }
  // 生成コードを捨てた節は IR の数へ入れる。どれも捨てた述語の関数は interpret_clause を呼ぶだけで、訳した数に入れない。
  result.translated += native > 0 ? 1 : 0;
  result.interpreted += predicate.clauses.size() - native;
  publish_predicate(machine, tables, predicate, proc, cases, texts, has_tail_loop, text);
}

std::string table_text(std::string_view type, std::string_view name, std::size_t count, const std::string& items) {
  return "constexpr std::array<" + std::string{type} + ", " + std::to_string(count) + "> " + std::string{name} +
         "{\n" + items + "};\n";
}

// 長い名前の配列は表より前に置く。pool には述語の行（emit_predicate）の名前がもう入っている。
std::string dispatch_tables(const UnitTables& tables) {
  std::string out;
  std::string items;
  for (std::size_t index = 0; index < tables.dispatches.size(); ++index) {
    out += "namespace d" + std::to_string(index) + " {\n" + tables.dispatches[index] + "}  // namespace d" +
           std::to_string(index) + "\n";
    items += "    d" + std::to_string(index) + "::kSpecs,\n";
  }
  return out + table_text("std::span<const rt::DispatchSpec>", "kDispatches", tables.dispatches.size(), items);
}

std::string unit_tables(const Impl& machine, const UnitTables& tables, TextPool& pool) {
  std::string atoms;
  for (const std::uint32_t atom : tables.atoms) atoms += "    " + pool.view(machine.atoms.name(atom)) + ",\n";
  std::string calls;
  for (const CalleeRef& key : tables.calls) {
    const std::string module_text = pool.view(machine.atoms.name(key.module));
    const std::string name_text = pool.view(key.name);
    calls += "    rt::NativeCallee{" + module_text + ", " + name_text + ", " + std::to_string(key.arity) + "},\n";
  }
  return pool_text(pool) + "constinit rt::UnitTag kUnit{};\n" +
         table_text("std::string_view", "kAtoms", tables.atoms.size(), atoms) +
         table_text("rt::NativeCallee", "kCalls", tables.calls.size(), calls) + dispatch_tables(tables) + "\n";
}

std::string banner(const Impl& machine, std::uint32_t module, std::string_view unit_name) {
  return "// mosac が単位 " + comment_safe(unit_name) + " のモジュール " + comment_safe(machine.atoms.name(module)) +
         " から出した（ADR 0009）。手で直さない。\n";
}

// 名前空間。既定は翻訳済みの同梱ライブラリのモジュールから。プログラムの単位は位置から付けた名前を渡す（ADR 0030）。
std::string unit_space(const Impl& machine, std::uint32_t module, std::string_view space) {
  if (!space.empty()) return "mosa_gen::" + std::string{space};
  return "mosa_gen::m" + mangle(machine.atoms.name(module));
}

std::string source_text(const Impl& machine, std::uint32_t module, std::string_view unit_name,
                        const UnitTables& tables, UnitText& text, bool trace, std::string_view space_name) {
  const std::string space = unit_space(machine, module, space_name);
  std::string out = banner(machine, module, unit_name) + "\n#include \"mosa/runtime.hpp\"\n\nnamespace " + space + " {\n\n";
  out += text.forward + "\nnamespace {\n\n" + std::string{kUsings} + unit_tables(machine, tables, text.texts);
  if (text.entry_count > 0) {
    // mosac build --debug の節の追跡（計画 Task 9）。マクロを使わず、この値で生成コードが切り替わる。
    out += std::string{"constexpr bool kTrace = "} + (trace ? "true" : "false") + ";\n\n" + std::string{kHelpers};
  }
  out += text.helpers + "}  // namespace\n\n" + text.procs + "namespace {\n\n";
  out += table_text("rt::NativeEntry", "kEntries", text.entry_count, text.entries) + "\n}  // namespace\n\n";
  out += "mosa::rt::NativeUnit unit(std::string_view source) {\n";
  out += "  return mosa::rt::NativeUnit{" + string_literal(unit_name) +
         ", source, &kUnit, kEntries, kAtoms, kCalls, kDispatches};\n}\n\n";
  return out + "}  // namespace " + space + "\n";
}

std::string header_text(const Impl& machine, std::uint32_t module, std::string_view unit_name, const UnitText& text,
                        std::string_view space_name) {
  const std::string space = unit_space(machine, module, space_name);
  // mosac emit の上書き保護が 1 行目の生成マーカー（// mosac ）で判別できるよう、バナーを先頭行に置く（BUG-14B）。
  std::string out = banner(machine, module, unit_name) + "\n#pragma once\n\n#include \"mosa/runtime.hpp\"\n\n";
  out += "namespace " + space + " {\n\n// 埋め込む原文を受け取り、rt::install_unit に渡す単位を返す。\n";
  out += "[[nodiscard]] mosa::rt::NativeUnit unit(std::string_view source);\n" + text.forward;
  return out + "\n}  // namespace " + space + "\n";
}

}  // namespace

std::size_t UnitTables::atom(std::uint32_t id) {
  for (std::size_t index = 0; index < atoms.size(); ++index) {
    if (atoms[index] == id) return index;
  }
  atoms.push_back(id);
  return atoms.size() - 1;
}

std::size_t UnitTables::call(std::uint32_t module, std::string_view name, std::uint16_t arity) {
  for (std::size_t index = 0; index < calls.size(); ++index) {
    if (calls[index].module == module && calls[index].name == name && calls[index].arity == arity) return index;
  }
  calls.push_back(CalleeRef{module, std::string{name}, arity});
  return calls.size() - 1;
}

void ClauseEmit::line(std::string_view text) {
  out.append(static_cast<std::size_t>(depth) * 2, ' ');
  out += text;
  out += '\n';
}

std::string ClauseEmit::fresh(std::string_view stem) { return std::string{stem} + std::to_string(temp++); }

std::string hex64(std::uint64_t value) {
  constexpr std::string_view digits = "0123456789abcdef";
  std::string out = "0x";
  for (int shift = 60; shift >= 0; shift -= 4) out += digits[(value >> shift) & 0x0FU];
  return out;
}

// INT64_MIN は 10 進の字面にすると unsigned の数の符号反転になる。
std::string int_literal(std::int64_t value) {
  if (value == std::numeric_limits<std::int64_t>::min()) return "(-9223372036854775807 - 1)";
  return std::to_string(value);
}

// 字面の 10 進では NaN と無限大と -0.0 を書けない。ビットの並びから戻す。
std::string float_literal(double value) {
  return "std::bit_cast<double>(std::uint64_t{" + hex64(std::bit_cast<std::uint64_t>(value)) + "})";
}

// UTF-8 のバイトは 3 桁の 8 進にする。MSVC の既定のコードページでも字面が変わらない。長さは明示する（NUL を含みうる）。
// 8 進の直後に 10 進の数字が続くと MSVC が /W4 で C4125 を出す（警告は誤りにしている）ので、そこで字面を一度閉じて
// 隣の字面としてつなぐ。テスト: tests/cpp/codegen_test.cpp の octal_before_digit。
// ? も \? にする。??= などは C++20 では 3 文字表記にならないが、GCC と Clang は字面の中でも -Wtrigraphs で警告し、
// MOSA_WERROR では生成コードがコンパイルできない（レビュー L9）。テスト: 同じファイルの trigraph_literal。
std::string string_literal(std::string_view text) {
  std::string out = "std::string_view{\"";
  for (std::size_t at = 0; at < text.size(); ++at) {
    const char unit = text[at];
    const auto byte = static_cast<unsigned char>(unit);
    if (unit == '"' || unit == '\\' || unit == '?') {
      out += '\\';
      out += unit;
    } else if (byte >= 0x20 && byte < 0x7F) {
      out += unit;
    } else {
      out += '\\';
      out += static_cast<char>('0' + (byte >> 6));
      out += static_cast<char>('0' + ((byte >> 3) & 7));
      out += static_cast<char>('0' + (byte & 7));
      if (at + 1 < text.size() && text[at + 1] >= '0' && text[at + 1] <= '9') out += "\" \"";
    }
  }
  return out + "\", " + std::to_string(text.size()) + "}";
}

std::string state_text(std::uint32_t clause, std::uint32_t goal) {
  return "rt::state_of(" + std::to_string(clause) + ", " + std::to_string(goal) + ")";
}

// Heap::integer と同じ境界（61 ビットの即値）。
bool is_small_int(std::int64_t value) { return rt::is_small_int(value); }

// materialize は名前 '.' の 2 引数の構造をリストにする。翻訳でも同じ形を作る。
bool is_dot(const Impl& machine, const IrTerm& term) {
  return term.tag == IrTag::Fun && term.args.size() == 2 && machine.atoms.name(term.atom) == ".";
}

bool is_name(const Impl& machine, const IrTerm& term, std::string_view name, std::size_t arity) {
  return term.tag == IrTag::Fun && term.args.size() == arity && machine.atoms.name(term.atom) == name;
}

namespace {

bool listed(std::span<const PredKey> keys, const Predicate& predicate) {
  return std::any_of(keys.begin(), keys.end(), [&](const PredKey& key) {
    return key.module == predicate.module && key.name == predicate.name && key.arity == predicate.arity;
  });
}

}  // namespace

EmitResult emit_module(const Machine& machine, std::uint32_t module, std::string_view unit_name,
                       std::span<const PredKey> interpreted_only, bool trace, std::string_view space) {
  const Impl& impl = engine_impl(machine);
  EmitResult result;
  UnitTables tables;
  UnitText text;
  ClauseText writer{impl, module, scratch_limit(impl, module)};
  for (const Predicate& predicate : impl.predicates) {
    if (!translatable(predicate, module)) continue;
    result.predicates += 1;
    if (listed(interpreted_only, predicate)) {
      result.interpreted += live_count(predicate);
      continue;
    }
    emit_predicate(impl, tables, writer, predicate, text, result, trace);
  }
  result.source = source_text(impl, module, unit_name, tables, text, trace, space);
  result.header = header_text(impl, module, unit_name, text, space);
  return result;
}

}  // namespace mosa::codegen
