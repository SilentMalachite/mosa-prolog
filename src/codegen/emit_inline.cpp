// 計画 Step 4、ADR 0009 改訂（2026-12-07）。is/2 と算術比較 6 種の 61bit 小整数ファストパス、
// および例外を投げない基本組み込み述語 10 種（true/0、=/2、単項型判定 8 種）を同じ状態関数内にインライン生成する。

#include "emit_state.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa::codegen {
namespace {

// 病的に深い式で翻訳器や生成 C++ が膨らまないよう、ファストパス展開する式木の上限を定める（ADR 0011）。
constexpr int kMaxFastArithDepth = 32;
constexpr std::size_t kMaxFastArithNodes = 64;

std::optional<std::string_view> arith_op(const Impl& machine, const IrTerm& goal) {
  static constexpr std::array<std::pair<std::string_view, std::string_view>, 7> kOps{
      {{"is", "is"}, {"=:=", "Eq"}, {"=\\=", "Ne"}, {"<", "Lt"}, {"=<", "Le"}, {">", "Gt"}, {">=", "Ge"}}};
  for (const auto& [name, op] : kOps) {
    if (is_name(machine, goal, name, 2)) return op;
  }
  return std::nullopt;
}

std::string_view compare_cpp_op(std::string_view op) {
  if (op == "Eq") return "==";
  if (op == "Ne") return "!=";
  if (op == "Lt") return "<";
  if (op == "Le") return "<=";
  if (op == "Gt") return ">";
  return ">=";
}

bool compare_holds(std::string_view op, std::int64_t lhs, std::int64_t rhs) {
  if (op == "Eq") return lhs == rhs;
  if (op == "Ne") return lhs != rhs;
  if (op == "Lt") return lhs < rhs;
  if (op == "Le") return lhs <= rhs;
  if (op == "Gt") return lhs > rhs;
  return lhs >= rhs;
}

bool apply_small_bin(std::string_view name, std::int64_t lhs, std::int64_t rhs, std::int64_t& out) {
  if (name == "+") return rt::small_add(lhs, rhs, out);
  if (name == "-") return rt::small_sub(lhs, rhs, out);
  if (name == "*") return rt::small_mul(lhs, rhs, out);
  if (name == "//") return rt::small_quot(lhs, rhs, out);
  if (name == "mod") return rt::small_mod(lhs, rhs, out);
  if (name == "rem") return rt::small_rem(lhs, rhs, out);
  return false;
}

std::optional<std::string_view> small_bin_helper(std::string_view name) {
  static constexpr std::array<std::pair<std::string_view, std::string_view>, 6> kBins{
      {{"+", "rt::small_add"},
       {"-", "rt::small_sub"},
       {"*", "rt::small_mul"},
       {"//", "rt::small_quot"},
       {"mod", "rt::small_mod"},
       {"rem", "rt::small_rem"}}};
  for (const auto& [op_name, helper] : kBins) {
    if (name == op_name) return helper;
  }
  return std::nullopt;
}

std::optional<std::string> unary_type_cond(const Impl& machine, const IrTerm& goal, std::string_view cell) {
  if (goal.tag != IrTag::Fun || goal.args.size() != 1) return std::nullopt;
  const std::string_view name = machine.atoms.name(goal.atom);
  const std::string text{cell};
  if (name == "var") return "rt::unbound(" + text + ")";
  if (name == "nonvar") return "!rt::unbound(" + text + ")";
  if (name == "atom") return text + ".tag() == Tag::Atom";
  if (name == "integer") return "mosa::is_integer_tag(" + text + ".tag())";
  if (name == "float") return text + ".tag() == Tag::Float";
  if (name == "number") return "mosa::is_integer_tag(" + text + ".tag()) || " + text + ".tag() == Tag::Float";
  if (name == "atomic") {
    return text + ".tag() == Tag::Atom || mosa::is_integer_tag(" + text + ".tag()) || " + text + ".tag() == Tag::Float";
  }
  if (name == "compound") return text + ".tag() == Tag::Str || " + text + ".tag() == Tag::Lis";
  return std::nullopt;
}

bool is_true_goal(const Impl& machine, const IrTerm& goal) {
  return goal.tag == IrTag::True || (goal.tag == IrTag::Atom && machine.atoms.name(goal.atom) == "true") ||
         is_name(machine, goal, "true", 0);
}

// 翻訳器のスタックが溢れないよう、明示スタックで式木全体を検証する。
bool can_fast_arith(const Impl& machine, const IrTerm& root) {
  std::vector<std::pair<const IrTerm*, int>> pending{{&root, 0}};
  std::size_t nodes = 0;
  while (!pending.empty()) {
    const auto [term, depth] = pending.back();
    pending.pop_back();
    if (depth > kMaxFastArithDepth || ++nodes > kMaxFastArithNodes) return false;
    if (term->tag == IrTag::Int) {
      if (!rt::is_small_int(term->integer)) return false;
      continue;
    }
    if (term->tag == IrTag::Var) continue;
    if (term->tag != IrTag::Fun) return false;
    const std::string_view name = machine.atoms.name(term->atom);
    if (term->args.size() == 1 && (name == "+" || name == "-")) {
      pending.emplace_back(&term->args[0], depth + 1);
      continue;
    }
    if (term->args.size() == 2 && small_bin_helper(name).has_value()) {
      pending.emplace_back(&term->args[1], depth + 1);
      pending.emplace_back(&term->args[0], depth + 1);
      continue;
    }
    return false;
  }
  return true;
}

// can_fast_arith を満たす式が変数を含まず 61bit 範囲内で確定するなら、その値を返す。
// オーバーフローやゼロ除算を含む定数式は nullopt とし、既存のフォールバック経路へ委ねる。
std::optional<std::int64_t> eval_const_arith(const Impl& machine, const IrTerm& term) {
  if (term.tag == IrTag::Int) return rt::is_small_int(term.integer) ? std::optional{term.integer} : std::nullopt;
  if (term.tag != IrTag::Fun) return std::nullopt;
  const std::string_view name = machine.atoms.name(term.atom);
  if (term.args.size() == 1) {
    const auto inner = eval_const_arith(machine, term.args[0]);
    if (!inner.has_value()) return std::nullopt;
    if (name == "+") return inner;
    std::int64_t out = 0;
    return rt::small_neg(*inner, out) ? std::optional{out} : std::nullopt;
  }
  const auto lhs = eval_const_arith(machine, term.args[0]);
  const auto rhs = eval_const_arith(machine, term.args[1]);
  if (!lhs.has_value() || !rhs.has_value()) return std::nullopt;
  std::int64_t out = 0;
  return apply_small_bin(name, *lhs, *rhs, out) ? std::optional{out} : std::nullopt;
}

// can_fast_arith で深さ 32 以下を保証した式木を左から右へ短絡評価する。
std::string emit_arith_expr(ClauseEmit& emit, const IrTerm& term, const std::string& ok) {
  if (term.tag == IrTag::Int) return int_literal(term.integer);
  if (term.tag == IrTag::Var) {
    const std::string val = emit.fresh("iv");
    const std::string cell = emit.fresh("ac");
    emit.line("std::int64_t " + val + " = 0;");
    emit.line("if (" + ok + ") {");
    emit.line("  const Cell " + cell + " = rt::deref(" + var_name(term.slot) + ");");
    emit.line("  if (" + cell + ".tag() == Tag::Int) " + val + " = rt::small_value(" + cell + ");");
    emit.line("  else " + ok + " = false;");
    emit.line("}");
    return val;
  }
  const std::string_view name = emit.machine.atoms.name(term.atom);
  if (term.args.size() == 1) {
    const std::string inner = emit_arith_expr(emit, term.args[0], ok);
    if (name == "+") return inner;
    const std::string out = emit.fresh("iv");
    emit.line("std::int64_t " + out + " = 0;");
    emit.line("if (" + ok + " && !rt::small_neg(" + inner + ", " + out + ")) " + ok + " = false;");
    return out;
  }
  const std::string lhs = emit_arith_expr(emit, term.args[0], ok);
  const std::string rhs = emit_arith_expr(emit, term.args[1], ok);
  const std::string out = emit.fresh("iv");
  emit.line("std::int64_t " + out + " = 0;");
  emit.line("if (" + ok + " && !" + std::string{*small_bin_helper(name)} + "(" + lhs + ", " + rhs + ", " + out + ")) " +
            ok + " = false;");
  return out;
}

// 式木の emit_build はこのフォールバック枝（またはファストパス非対象）にだけ置き、通常経路で確保しない。
void emit_arith_fallback(ClauseEmit& emit, const IrTerm& goal, std::string_view op) {
  const std::string left = emit_build(emit, goal.args[0]);
  const std::string right = emit_build(emit, goal.args[1]);
  const std::string name = "r.atoms[" + std::to_string(emit.tables.atom(goal.atom)) + "]";
  if (op == "is") {
    emit.line("if (!rt::arith_is(m, " + name + ", " + left + ", " + right + ")) return;");
    return;
  }
  emit.line("if (!rt::arith_compare(m, rt::Compare::" + std::string{op} + ", " + name + ", " + left + ", " + right +
            ")) return;");
}

void emit_fast_is(ClauseEmit& emit, const IrTerm& goal) {
  if (!can_fast_arith(emit.machine, goal.args[1])) {
    emit_arith_fallback(emit, goal, "is");
    return;
  }
  // 右辺が 61bit 範囲内で確定する純定数式なら、到達不能な else フォールバックを出さず直接単一化する。
  if (const auto value = eval_const_arith(emit.machine, goal.args[1]); value.has_value()) {
    const std::string left = emit_build(emit, goal.args[0]);
    emit.line("if (!rt::unify(m, " + left + ", rt::small_int(" + int_literal(*value) + "))) return rt::fail(m);");
    return;
  }
  const std::string ok = emit.fresh("ok");
  emit.line("{");
  emit.depth += 1;
  emit.line("bool " + ok + " = true;");
  const std::string rhs = emit_arith_expr(emit, goal.args[1], ok);
  emit.line("if (" + ok + ") {");
  emit.depth += 1;
  const std::vector<SlotState> before = emit.slots;
  const std::string left = emit_build(emit, goal.args[0]);
  emit.line("if (!rt::unify(m, " + left + ", rt::small_int(" + rhs + "))) return rt::fail(m);");
  emit.slots = before;
  emit.depth -= 1;
  emit.line("} else {");
  emit.depth += 1;
  emit_arith_fallback(emit, goal, "is");
  emit.depth -= 1;
  emit.line("}");
  emit.depth -= 1;
  emit.line("}");
}

void emit_fast_compare(ClauseEmit& emit, const IrTerm& goal, std::string_view op) {
  if (!can_fast_arith(emit.machine, goal.args[0]) || !can_fast_arith(emit.machine, goal.args[1])) {
    emit_arith_fallback(emit, goal, op);
    return;
  }
  // 両辺が 61bit 範囲内で確定する純定数式なら、到達不能な else フォールバックを出さない。
  // 偽のときも MSVC /W4 の C4127（定数条件式）と C4702（到達不能コード）を避けるため非 const 変数経由で判定する。
  const auto const_lhs = eval_const_arith(emit.machine, goal.args[0]);
  const auto const_rhs = eval_const_arith(emit.machine, goal.args[1]);
  if (const_lhs.has_value() && const_rhs.has_value()) {
    if (compare_holds(op, *const_lhs, *const_rhs)) return;
    const std::string held = emit.fresh("iv");
    emit.line("{");
    emit.depth += 1;
    emit.line("std::int64_t " + held + " = " + int_literal(*const_lhs) + ";");
    emit.line("if (!(" + held + " " + std::string{compare_cpp_op(op)} + " " + int_literal(*const_rhs) +
              ")) return rt::fail(m);");
    emit.depth -= 1;
    emit.line("}");
    return;
  }
  const std::string ok = emit.fresh("ok");
  emit.line("{");
  emit.depth += 1;
  emit.line("bool " + ok + " = true;");
  const std::string lhs = emit_arith_expr(emit, goal.args[0], ok);
  const std::string rhs = emit_arith_expr(emit, goal.args[1], ok);
  emit.line("if (" + ok + ") {");
  emit.depth += 1;
  emit.line("if (!(" + lhs + " " + std::string{compare_cpp_op(op)} + " " + rhs + ")) return rt::fail(m);");
  emit.depth -= 1;
  emit.line("} else {");
  emit.depth += 1;
  emit_arith_fallback(emit, goal, op);
  emit.depth -= 1;
  emit.line("}");
  emit.depth -= 1;
  emit.line("}");
}

void emit_unify_inline(ClauseEmit& emit, const IrTerm& goal) {
  const std::string left = emit_build(emit, goal.args[0]);
  const std::string right = emit_build(emit, goal.args[1]);
  emit.line("if (!rt::unify(m, " + left + ", " + right + ")) return rt::fail(m);");
}

void emit_type_inline(ClauseEmit& emit, const IrTerm& goal) {
  const std::string cell = emit.fresh("tc");
  const auto cond = unary_type_cond(emit.machine, goal, cell);
  if (!cond.has_value()) return;
  const std::string arg = emit_build(emit, goal.args[0]);
  emit.line("{");
  emit.depth += 1;
  emit.line("const Cell " + cell + " = rt::deref(" + arg + ");");
  emit.line("if (!(" + *cond + ")) return rt::fail(m);");
  emit.depth -= 1;
  emit.line("}");
}

}  // namespace

bool inline_goal(const Impl& machine, const IrTerm& goal) {
  if (is_true_goal(machine, goal)) return true;
  if (arith_op(machine, goal).has_value()) return true;
  if (is_name(machine, goal, "=", 2)) return true;
  return unary_type_cond(machine, goal, "t").has_value();
}

void emit_inline(ClauseEmit& emit, const IrTerm& goal) {
  if (is_true_goal(emit.machine, goal)) return;
  if (const auto op = arith_op(emit.machine, goal); op.has_value()) {
    if (*op == "is") emit_fast_is(emit, goal);
    else emit_fast_compare(emit, goal, *op);
    return;
  }
  if (is_name(emit.machine, goal, "=", 2)) {
    emit_unify_inline(emit, goal);
    return;
  }
  emit_type_inline(emit, goal);
}

}  // namespace mosa::codegen
