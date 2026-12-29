#include "harness.hpp"
#include "mosa/operator_table.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace {

template <class Has>
void check_high_priority(Has has) {
  mosa_test::check(has(1200, mosa::Specifier::Xfx, ":-"), ":- xfx");
  mosa_test::check(has(1200, mosa::Specifier::Fx, ":-"), ":- fx");
  mosa_test::check(has(1200, mosa::Specifier::Xfx, "-->"), "-->");
  mosa_test::check(has(1200, mosa::Specifier::Fx, "?-"), "?-");
  mosa_test::check(has(1100, mosa::Specifier::Xfy, ";"), ";");
  mosa_test::check(has(1050, mosa::Specifier::Xfy, "->"), "->");
  mosa_test::check(has(1050, mosa::Specifier::Xfy, "*->"), "*->");
  mosa_test::check(has(1000, mosa::Specifier::Xfy, ","), "comma");
  mosa_test::check(has(900, mosa::Specifier::Fy, "\\+"), "\\+");
}

template <class Has>
void check_comparison(Has has) {
  mosa_test::check(has(700, mosa::Specifier::Xfx, "="), "=");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "\\="), "\\=");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "=="), "==");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "\\=="), "\\==");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "@<"), "@<");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "@=<"), "@=<");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "@>"), "@>");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "@>="), "@>=");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "=.."), "=..");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "is"), "is");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "=:="), "=:=");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "=\\="), "=\\=");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "<"), "<");
  mosa_test::check(has(700, mosa::Specifier::Xfx, "=<"), "=<");
  mosa_test::check(has(700, mosa::Specifier::Xfx, ">"), ">");
  mosa_test::check(has(700, mosa::Specifier::Xfx, ">="), ">=");
}

template <class Has>
void check_arithmetic(Has has) {
  mosa_test::check(has(500, mosa::Specifier::Yfx, "+"), "+ infix");
  mosa_test::check(has(500, mosa::Specifier::Yfx, "-"), "- infix");
  mosa_test::check(has(500, mosa::Specifier::Yfx, "/\\"), "/\\");
  mosa_test::check(has(500, mosa::Specifier::Yfx, "\\/"), "\\/");
  mosa_test::check(has(400, mosa::Specifier::Yfx, "*"), "*");
  mosa_test::check(has(400, mosa::Specifier::Yfx, "/"), "/");
  mosa_test::check(has(400, mosa::Specifier::Yfx, "//"), "//");
  mosa_test::check(has(400, mosa::Specifier::Yfx, "rem"), "rem");
  mosa_test::check(has(400, mosa::Specifier::Yfx, "mod"), "mod");
  mosa_test::check(has(400, mosa::Specifier::Yfx, "<<"), "<<");
  mosa_test::check(has(400, mosa::Specifier::Yfx, ">>"), ">>");
  mosa_test::check(has(400, mosa::Specifier::Yfx, "div"), "div");
  mosa_test::check(has(200, mosa::Specifier::Xfx, "**"), "**");
  mosa_test::check(has(200, mosa::Specifier::Xfy, "^"), "^");
  mosa_test::check(has(200, mosa::Specifier::Fy, "+"), "+ prefix");
  mosa_test::check(has(200, mosa::Specifier::Fy, "-"), "- prefix");
  mosa_test::check(has(200, mosa::Specifier::Fy, "\\"), "\\");
}

void check_absent_and_order(const mosa::OperatorTable& ops) {
  // : は SPEC 第5節の限定ゴールのため表7に足した（iso-notes「Section 5 Operator :」の決定 A）。
  const auto colon = ops.lookup(":");
  mosa_test::check(colon.size() == 1 && colon[0].priority == 600 && colon[0].specifier == mosa::Specifier::Xfy,
                   "module colon 600 xfy");
  // as は use_module/2 の別名に要る（iso-notes「Section 5 Operators meta_predicate and as」の決定 A）。
  const auto alias = ops.lookup("as");
  mosa_test::check(alias.size() == 1 && alias[0].priority == 700 && alias[0].specifier == mosa::Specifier::Xfx,
                   "as 700 xfx");
  const auto meta = ops.lookup("meta_predicate");
  mosa_test::check(meta.size() == 1 && meta[0].priority == 1150 && meta[0].specifier == mosa::Specifier::Fx,
                   "meta_predicate 1150 fx");
  mosa_test::check(ops.lookup("|").empty(), "bar is not predefined");
  mosa_test::check(ops.lookup("xor").empty(), "xor is not an operator");
  const auto defined = ops.lookup(":-");
  mosa_test::check(defined.size() == 2 && defined[0].name == ":-" &&
                       defined[0].specifier == mosa::Specifier::Xfx && defined[0].priority == 1200 &&
                       defined[1].name == ":-" && defined[1].specifier == mosa::Specifier::Fx &&
                       defined[1].priority == 1200,
                   ":- order xfx then fx");
  // Fy の宣言は Yfx より後だが、優先度 200 が 500 より小さいので前置が先に来る。
  const auto plus = ops.lookup("+");
  mosa_test::check(plus.size() == 2 && plus[0].name == "+" && plus[0].specifier == mosa::Specifier::Fy &&
                       plus[0].priority == 200 && plus[1].name == "+" &&
                       plus[1].specifier == mosa::Specifier::Yfx && plus[1].priority == 500,
                   "+ order prefix then infix");
}

void check_core() {
  auto ops = mosa::OperatorTable::iso_core();
  auto has = [&](int priority, mosa::Specifier spec, std::string_view name) {
    for (const auto& op : ops.lookup(name)) {
      if (op.priority == priority && op.specifier == spec) return true;
    }
    return false;
  };
  check_high_priority(has);
  check_comparison(has);
  check_arithmetic(has);
  check_absent_and_order(ops);
  mosa_test::check(ops.define(0, mosa::Specifier::Fy, "+") == mosa::OpResult::Ok, "remove prefix +");
  mosa_test::check(!has(200, mosa::Specifier::Fy, "+") && has(500, mosa::Specifier::Yfx, "+"),
                   "infix + remains");
}

bool plus_intact(const mosa::OperatorTable& ops) {
  const auto plus = ops.lookup("+");
  return plus.size() == 2 && plus[0].priority == 200 && plus[0].specifier == mosa::Specifier::Fy &&
         plus[1].priority == 500 && plus[1].specifier == mosa::Specifier::Yfx;
}

void check_bad_priority_and_comma(mosa::OperatorTable& ops) {
  const auto bogus = static_cast<mosa::Specifier>(99);
  mosa_test::check(ops.define(100, bogus, "q") == mosa::OpResult::BadSpecifier, "bad specifier");
  mosa_test::check(ops.lookup("q").empty() && plus_intact(ops), "bad specifier keeps table");
  mosa_test::check(ops.define(-1, mosa::Specifier::Xfx, "+") == mosa::OpResult::BadPriority,
                   "priority -1");
  mosa_test::check(ops.define(1201, mosa::Specifier::Xfx, "+") == mosa::OpResult::BadPriority,
                   "priority 1201");
  mosa_test::check(plus_intact(ops), "bad priority keeps table");
  mosa_test::check(ops.define(1000, mosa::Specifier::Xfy, ",") == mosa::OpResult::ModifyComma,
                   "modify comma");
  mosa_test::check(ops.define(0, mosa::Specifier::Xfy, ",") == mosa::OpResult::ModifyComma,
                   "remove comma");
  const auto comma = ops.lookup(",");
  mosa_test::check(comma.size() == 1 && comma[0].priority == 1000 &&
                       comma[0].specifier == mosa::Specifier::Xfy,
                   "comma remains");
}

void check_empty(mosa::OperatorTable& ops) {
  mosa_test::check(ops.define(500, mosa::Specifier::Xfx, "[]") == mosa::OpResult::CreateEmpty, "[]");
  mosa_test::check(ops.define(0, mosa::Specifier::Xfx, "[]") == mosa::OpResult::CreateEmpty, "remove []");
  mosa_test::check(ops.define(500, mosa::Specifier::Xfx, "{}") == mosa::OpResult::CreateEmpty, "{}");
  mosa_test::check(ops.define(0, mosa::Specifier::Fy, "{}") == mosa::OpResult::CreateEmpty, "remove {}");
  mosa_test::check(ops.lookup("[]").empty() && ops.lookup("{}").empty(), "empty not created");
}

void check_bar(mosa::OperatorTable& ops) {
  mosa_test::check(ops.define(1100, mosa::Specifier::Fx, "|") == mosa::OpResult::CreateBar, "| fx");
  mosa_test::check(ops.define(1100, mosa::Specifier::Fy, "|") == mosa::OpResult::CreateBar, "| fy");
  mosa_test::check(ops.define(1100, mosa::Specifier::Xf, "|") == mosa::OpResult::CreateBar, "| xf");
  mosa_test::check(ops.define(1100, mosa::Specifier::Yf, "|") == mosa::OpResult::CreateBar, "| yf");
  mosa_test::check(ops.define(1000, mosa::Specifier::Xfx, "|") == mosa::OpResult::CreateBar,
                   "| xfx 1000");
  mosa_test::check(ops.lookup("|").empty(), "| still absent");
  mosa_test::check(ops.define(1001, mosa::Specifier::Xfx, "|") == mosa::OpResult::Ok, "| xfx 1001");
  const auto bar = ops.lookup("|");
  mosa_test::check(bar.size() == 1 && bar[0].priority == 1001 && bar[0].specifier == mosa::Specifier::Xfx &&
                       bar[0].name == "|",
                   "| inserted");
  // 優先度 0 は中置の | を消す。Cor.2 の op(0, xfy, '|') と同じ。
  mosa_test::check(ops.define(0, mosa::Specifier::Xfx, "|") == mosa::OpResult::Ok, "| priority 0");
  mosa_test::check(ops.lookup("|").empty(), "| removed");
}

void check_mix_and_remove(mosa::OperatorTable& ops) {
  // 優先度 0 は無い組を消すだけ。中置が残っていても後置の削除は併存にしない。
  mosa_test::check(ops.define(0, mosa::Specifier::Xf, "+") == mosa::OpResult::Ok,
                   "remove absent postfix +");
  mosa_test::check(plus_intact(ops), "absent postfix removal keeps +");
  mosa_test::check(ops.define(100, mosa::Specifier::Xf, "+") == mosa::OpResult::InfixAndPostfix,
                   "postfix on infix +");
  mosa_test::check(plus_intact(ops), "rejected postfix keeps +");
  mosa_test::check(ops.define(100, mosa::Specifier::Yf, "pp") == mosa::OpResult::Ok, "add postfix");
  mosa_test::check(ops.define(100, mosa::Specifier::Xfx, "pp") == mosa::OpResult::InfixAndPostfix,
                   "infix on postfix");
  const auto postfix = ops.lookup("pp");
  mosa_test::check(postfix.size() == 1 && postfix[0].specifier == mosa::Specifier::Yf &&
                       postfix[0].priority == 100,
                   "postfix remains");
  mosa_test::check(ops.define(0, mosa::Specifier::Yfx, "+") == mosa::OpResult::Ok, "remove infix +");
  const auto plus = ops.lookup("+");
  mosa_test::check(plus.size() == 1 && plus[0].priority == 200 && plus[0].specifier == mosa::Specifier::Fy,
                   "prefix + remains");
}

void check_replace(mosa::OperatorTable& ops) {
  mosa_test::check(ops.define(1200, mosa::Specifier::Xfx, "edge") == mosa::OpResult::Ok, "priority 1200");
  mosa_test::check(ops.define(300, mosa::Specifier::Xfx, "edge") == mosa::OpResult::Ok, "replace edge");
  const auto edge = ops.lookup("edge");
  mosa_test::check(edge.size() == 1 && edge[0].priority == 300 && edge[0].specifier == mosa::Specifier::Xfx &&
                       edge[0].name == "edge",
                   "replaced priority");
  mosa_test::check(ops.define(0, mosa::Specifier::Xfx, "edge") == mosa::OpResult::Ok, "remove edge");
  mosa_test::check(ops.lookup("edge").empty(), "edge gone");
  mosa_test::check(ops.define(0, mosa::Specifier::Xf, "missing") == mosa::OpResult::Ok, "remove missing");
  mosa_test::check(ops.define(30, mosa::Specifier::Xfx, "zz") == mosa::OpResult::Ok, "add xfx");
  mosa_test::check(ops.define(30, mosa::Specifier::Xfy, "zz") == mosa::OpResult::Ok, "replace with xfy");
  const auto replaced = ops.lookup("zz");
  mosa_test::check(replaced.size() == 1 && replaced[0].specifier == mosa::Specifier::Xfy &&
                       replaced[0].priority == 30,
                   "one infix");
}

void check_rejections() {
  auto ops = mosa::OperatorTable::iso_core();
  check_bad_priority_and_comma(ops);
  check_empty(ops);
  check_bar(ops);
  check_mix_and_remove(ops);
  check_replace(ops);
}

// 固有層の定義は同じ類を置き換え、優先度 0 の印はその指定子だけを隠す（ADR 0006、BUG-08）。
void check_view() {
  const auto global = mosa::OperatorTable::iso_core();
  mosa::OperatorTable local;
  local.define_local(0, mosa::Specifier::Xfx, "=");
  local.define_local(300, mosa::Specifier::Xfy, "は");
  local.define_local(150, mosa::Specifier::Yfx, "-");
  const mosa::OperatorView view{global, &local};
  mosa_test::check(view.lookup("=").empty(), "local priority 0 hides =");
  mosa_test::check(!global.lookup("=").empty(), "global = untouched");
  const auto wa = view.lookup("は");
  mosa_test::check(wa.size() == 1 && wa[0].priority == 300, "local は visible");
  const auto minus = view.lookup("-");
  mosa_test::check(minus.size() == 2 && minus[0].specifier == mosa::Specifier::Yfx && minus[0].priority == 150 &&
                       minus[1].specifier == mosa::Specifier::Fy && minus[1].priority == 200,
                   "local infix - replaces the global infix only, sorted by priority");
  mosa_test::check(view.admits(300, mosa::Specifier::Xf, "は") == mosa::OpResult::InfixAndPostfix,
                   "admits sees the local infix");
  mosa_test::check(view.admits(300, mosa::Specifier::Xfx, ",") == mosa::OpResult::ModifyComma, "admits comma");
  const mosa::OperatorView plain{global};
  mosa_test::check(plain.lookup("は").empty(), "global view has no local ops");
}

void check_view_zero_mask() {
  const auto global = mosa::OperatorTable::iso_core();
  mosa::OperatorTable local;
  local.define_local(0, mosa::Specifier::Xfx, "+");
  local.define_local(0, mosa::Specifier::Fx, "-");
  const mosa::OperatorView view{global, &local};
  const auto plus = view.lookup("+");
  mosa_test::check(plus.size() == 2 && plus[0].priority == 200 && plus[0].specifier == mosa::Specifier::Fy &&
                       plus[1].priority == 500 && plus[1].specifier == mosa::Specifier::Yfx,
                   "local op(0, xfx, +) keeps global 500 yfx +");
  const auto minus = view.lookup("-");
  mosa_test::check(minus.size() == 2 && minus[0].priority == 200 && minus[0].specifier == mosa::Specifier::Fy &&
                       minus[1].priority == 500 && minus[1].specifier == mosa::Specifier::Yfx,
                   "local op(0, fx, -) keeps global 200 fy -");
  mosa_test::check(view.admits(300, mosa::Specifier::Xf, "+") == mosa::OpResult::InfixAndPostfix,
                   "unhidden global yfx + still blocks local postfix +");
  // 同分類の別指定子墓石を重ねた後で、一致する yfx だけが基底を隠す。
  local.define_local(0, mosa::Specifier::Yfx, "+");
  const auto plus_after = view.lookup("+");
  mosa_test::check(plus_after.size() == 1 && plus_after[0].priority == 200 &&
                       plus_after[0].specifier == mosa::Specifier::Fy,
                   "local op(0, yfx, +) hides global infix + and keeps prefix +");
  mosa_test::check(global.lookup("+").size() == 2, "global + remains untouched");
  mosa_test::check(view.admits(300, mosa::Specifier::Xf, "+") == mosa::OpResult::Ok,
                   "hiding global yfx + admits local postfix +");
  local.define_local(400, mosa::Specifier::Yfx, "foo");
  local.define_local(0, mosa::Specifier::Xfx, "foo");
  const auto foo = view.lookup("foo");
  mosa_test::check(foo.size() == 1 && foo[0].priority == 400 && foo[0].specifier == mosa::Specifier::Yfx,
                   "local op(0, xfx, foo) keeps local 400 yfx foo");
}

void check_view_override_then_zero() {
  const auto global = mosa::OperatorTable::iso_core();
  mosa::OperatorTable local2;
  local2.define_local(0, mosa::Specifier::Yfx, "+", global);
  local2.define_local(450, mosa::Specifier::Xfx, "+", global);
  const mosa::OperatorView view2{global, &local2};
  const auto plus_redef = view2.lookup("+");
  mosa_test::check(plus_redef.size() == 2 && plus_redef[0].priority == 200 &&
                       plus_redef[0].specifier == mosa::Specifier::Fy && plus_redef[1].priority == 450 &&
                       plus_redef[1].specifier == mosa::Specifier::Xfx,
                   "local op(450, xfx, +) overrides prior op(0, yfx, +)");
  local2.define_local(0, mosa::Specifier::Xfx, "+", global);
  const auto plus_gone = view2.lookup("+");
  mosa_test::check(plus_gone.size() == 1 && plus_gone[0].priority == 200 &&
                       plus_gone[0].specifier == mosa::Specifier::Fy,
                   "deleting overridden xfx + does not resurrect global yfx +");
  mosa::OperatorTable local3;
  local3.define_local(450, mosa::Specifier::Xfx, "*", global);
  // 基底にある yfx への自動墓石は shadow_masks_ に分離されるため entries() には正定義 1 件のみが入る。
  mosa_test::check(local3.entries().size() == 1,
                   "overriding global yfx * keeps entries clean without auto shadow masks");
  const mosa::OperatorView view3{global, &local3};
  const auto star_redef = view3.lookup("*");
  mosa_test::check(star_redef.size() == 1 && star_redef[0].priority == 450 &&
                       star_redef[0].specifier == mosa::Specifier::Xfx,
                   "local op(450, xfx, *) replaces global 400 yfx *");
  local3.define_local(0, mosa::Specifier::Xfx, "*", global);
  mosa_test::check(local3.hides("*", mosa::Specifier::Yfx) && !local3.hides("*", mosa::Specifier::Xfy),
                   "after deleting local xfx *, only overridden base yfx remains hidden");
  mosa_test::check(view3.lookup("*").empty(), "deleting local 450 xfx * does not resurrect global 400 yfx *");
  mosa_test::check(view3.admits(300, mosa::Specifier::Xf, "*") == mosa::OpResult::Ok,
                   "after deleting overridden infix *, local postfix * is admitted");
}

void check_view_no_future_poison() {
  auto global = mosa::OperatorTable::iso_core();
  mosa::OperatorTable local;
  local.define_local(700, mosa::Specifier::Xfx, "adv_op", global);
  // 基底に無い演算子の局所定義は不要な優先度 0 の印を増やさない（BUG-08 R1 Medium）。
  mosa_test::check(local.entries().size() == 1, "local define_local without base adds 1 entry");
  mosa_test::check(local.lookup("adv_op").size() == 1, "local lookup without base returns 1 entry");
  local.define_local(0, mosa::Specifier::Xfx, "adv_op", global);
  mosa_test::check(global.define(500, mosa::Specifier::Yfx, "adv_op") == mosa::OpResult::Ok,
                   "define future global yfx adv_op");
  const mosa::OperatorView view{global, &local};
  const auto found = view.lookup("adv_op");
  mosa_test::check(found.size() == 1 && found[0].priority == 500 &&
                       found[0].specifier == mosa::Specifier::Yfx,
                   "deleting temporary local xfx does not poison future global yfx");
  bool in_entries = false;
  for (const auto& op : view.entries()) {
    if (op.name == "adv_op" && op.priority == 500 && op.specifier == mosa::Specifier::Yfx) in_entries = true;
  }
  mosa_test::check(in_entries, "future global yfx appears in OperatorView::entries");
}

void check_view_entries() {
  const auto global = mosa::OperatorTable::iso_core();
  mosa::OperatorTable local;
  local.define_local(0, mosa::Specifier::Xfx, "+");
  local.define_local(0, mosa::Specifier::Yfx, "//");
  local.define_local(400, mosa::Specifier::Yfx, "foo");
  local.define_local(0, mosa::Specifier::Xfx, "foo");
  const mosa::OperatorView view{global, &local};
  const auto all = view.entries();
  int plus_yfx = 0;
  int plus_fy = 0;
  int slash2 = 0;
  int foo_yfx = 0;
  bool has_zero = false;
  for (const auto& op : all) {
    if (op.priority == 0) has_zero = true;
    if (op.name == "+" && op.priority == 500 && op.specifier == mosa::Specifier::Yfx) ++plus_yfx;
    if (op.name == "+" && op.priority == 200 && op.specifier == mosa::Specifier::Fy) ++plus_fy;
    if (op.name == "//") ++slash2;
    if (op.name == "foo" && op.priority == 400 && op.specifier == mosa::Specifier::Yfx) ++foo_yfx;
  }
  mosa_test::check(!has_zero, "OperatorView::entries omits priority-0 tombstones");
  mosa_test::check(plus_yfx == 1 && plus_fy == 1, "entries keeps unmasked + operators");
  mosa_test::check(slash2 == 0, "entries hides exact-matched //");
  mosa_test::check(foo_yfx == 1, "entries keeps local foo after different-specifier zero");
}

void check_view_shadow_mask_isolated() {
  auto global = mosa::OperatorTable::iso_core();
  mosa_test::check(global.define(500, mosa::Specifier::Xfx, "foo") == mosa::OpResult::Ok, "define base xfx foo");
  mosa::OperatorTable local;
  local.define_local(400, mosa::Specifier::Yfx, "foo", global);
  mosa_test::check(global.define(0, mosa::Specifier::Xfx, "foo") == mosa::OpResult::Ok, "remove base xfx foo");
  local.define_local(450, mosa::Specifier::Xfy, "foo", global);
  local.define_local(0, mosa::Specifier::Xfy, "foo", global);
  mosa_test::check(global.define(600, mosa::Specifier::Xfx, "foo") == mosa::OpResult::Ok, "re-add base xfx foo");
  const mosa::OperatorView view{global, &local};
  const auto found = view.lookup("foo");
  mosa_test::check(found.size() == 1 && found[0].priority == 600 && found[0].specifier == mosa::Specifier::Xfx,
                   "stale auto shadow mask does not hide new global xfx foo after redefinition");
  // 明示的な op(0, xfx, foo) は自動墓石とは異なり、後続の局所再定義でも保持される。
  mosa::OperatorTable explicit_local;
  explicit_local.define_local(0, mosa::Specifier::Xfx, "foo", global);
  explicit_local.define_local(400, mosa::Specifier::Yfx, "foo", global);
  explicit_local.define_local(450, mosa::Specifier::Xfy, "foo", global);
  explicit_local.define_local(0, mosa::Specifier::Xfy, "foo", global);
  const mosa::OperatorView explicit_view{global, &explicit_local};
  mosa_test::check(explicit_view.lookup("foo").empty(), "explicit op(0, xfx, foo) survives local redefinition");
}

void check_view_late_user_after_shadow() {
  auto global = mosa::OperatorTable::iso_core();
  mosa::OperatorTable local;
  local.define_local(450, mosa::Specifier::Xfx, "+", global);
  mosa_test::check(global.define(600, mosa::Specifier::Xfy, "+") == mosa::OpResult::Ok, "late user xfy +");
  const mosa::OperatorView view{global, &local};
  const auto during = view.lookup("+");
  mosa_test::check(during.size() == 2 && during[0].priority == 200 && during[0].specifier == mosa::Specifier::Fy &&
                       during[1].priority == 450 && during[1].specifier == mosa::Specifier::Xfx,
                   "local xfx + dynamically shadows late user xfy +");
  local.define_local(0, mosa::Specifier::Xfx, "+", global);
  const auto after = view.lookup("+");
  mosa_test::check(after.size() == 2 && after[0].priority == 200 && after[0].specifier == mosa::Specifier::Fy &&
                       after[1].priority == 600 && after[1].specifier == mosa::Specifier::Xfy,
                   "removing local xfx + reveals late user xfy + (dynamic shadow model)");
}

void check_define_batch() {
  auto ops = mosa::OperatorTable::iso_core();
  const std::vector<mosa::OpDef> seq{
      {450, mosa::Specifier::Xfx, "*"}, {0, mosa::Specifier::Xfx, "*"}, {300, mosa::Specifier::Xf, "*"}};
  std::size_t failed = 99;
  mosa_test::check(ops.define_batch(seq, &failed) == mosa::OpResult::Ok, "first batch converts * to postfix");
  mosa_test::check(ops.define_batch(seq, &failed) == mosa::OpResult::Ok, "replaying batch onto postfix * succeeds");
  const auto star = ops.lookup("*");
  mosa_test::check(star.size() == 1 && star[0].priority == 300 && star[0].specifier == mosa::Specifier::Xf,
                   "batch leaves 300 xf *");
  mosa_test::check(ops.define(500, mosa::Specifier::Yfx, "foo") == mosa::OpResult::Ok, "seed 500 yfx foo");
  const std::vector<mosa::OpDef> exp_infix{
      {300, mosa::Specifier::Xf, "foo"}, {0, mosa::Specifier::Xf, "foo"}, {400, mosa::Specifier::Xfx, "foo"}};
  mosa_test::check(ops.define_batch(exp_infix, &failed) == mosa::OpResult::Ok,
                   "transient postfix cleared in batch does not collide with pre-existing infix");
  const std::vector<mosa::OpDef> intra_bad{
      {300, mosa::Specifier::Xf, "bar"}, {400, mosa::Specifier::Xfx, "bar"}, {0, mosa::Specifier::Xf, "bar"}};
  mosa_test::check(ops.define_batch(intra_bad, &failed) == mosa::OpResult::InfixAndPostfix && failed == 1,
                   "intra-batch infix/postfix coexistence rejected at index 1");
  mosa_test::check(ops.lookup("bar").empty(), "failed batch leaves table untouched");
  const std::vector<mosa::OpDef> bad_bar{{500, mosa::Specifier::Xfx, "|"}, {0, mosa::Specifier::Xfx, "|"}};
  mosa_test::check(ops.define_batch(bad_bar, &failed) == mosa::OpResult::CreateBar && failed == 0,
                   "stateless bar rejection is not masked by later zero");
  const std::vector<mosa::OpDef> end_bad{
      {450, mosa::Specifier::Xfx, "*"}, {0, mosa::Specifier::Xfx, "*"}, {460, mosa::Specifier::Yfx, "*"}};
  mosa_test::check(ops.define_batch(end_bad, &failed) == mosa::OpResult::InfixAndPostfix && failed == 2,
                   "surviving infix on postfix * rejected at index 2");
  mosa_test::check(ops.define(300, mosa::Specifier::Xf, "ord_a") == mosa::OpResult::Ok, "seed 300 xf ord_a");
  const std::vector<mosa::OpDef> order_bad{{400, mosa::Specifier::Xfx, "ord_a"}, {500, mosa::Specifier::Xfx, ","}};
  mosa_test::check(ops.define_batch(order_bad, &failed) == mosa::OpResult::InfixAndPostfix && failed == 0,
                   "target conflict at index 0 reported before self comma failure at index 1");
  // BUG-08 R6 Low 1: 途中で失敗する同名の要素より後にある op(0, ...) は到達不能なので消去扱いしない。
  mosa_test::check(ops.define(300, mosa::Specifier::Xf, "cut_a") == mosa::OpResult::Ok, "seed 300 xf cut_a");
  const auto bogus = static_cast<mosa::Specifier>(99);
  const std::vector<mosa::OpDef> cut_prio{
      {450, mosa::Specifier::Xfx, "cut_a"}, {1201, mosa::Specifier::Xfx, "cut_a"}, {0, mosa::Specifier::Xfx, "cut_a"}};
  mosa_test::check(ops.define_batch(cut_prio, &failed) == mosa::OpResult::InfixAndPostfix && failed == 0,
                   "unreachable zero after BadPriority does not defer index 0 conflict");
  const std::vector<mosa::OpDef> cut_spec{
      {450, mosa::Specifier::Xfx, "cut_a"}, {500, bogus, "cut_a"}, {0, mosa::Specifier::Xfx, "cut_a"}};
  mosa_test::check(ops.define_batch(cut_spec, &failed) == mosa::OpResult::InfixAndPostfix && failed == 0,
                   "unreachable zero after BadSpecifier does not defer index 0 conflict");
  const std::vector<mosa::OpDef> cut_clash{
      {450, mosa::Specifier::Xfx, "cut_a"}, {300, mosa::Specifier::Xf, "cut_a"}, {0, mosa::Specifier::Xfx, "cut_a"}};
  mosa_test::check(ops.define_batch(cut_clash, &failed) == mosa::OpResult::InfixAndPostfix && failed == 0,
                   "unreachable zero after intra-batch clash does not defer index 0 conflict");
}

bool same_ops(const std::vector<mosa::OpDef>& left, const std::vector<mosa::OpDef>& right) {
  if (left.size() != right.size()) return false;
  for (std::size_t i = 0; i < left.size(); ++i) {
    if (left[i].priority != right[i].priority || left[i].specifier != right[i].specifier ||
        left[i].name != right[i].name) {
      return false;
    }
  }
  return true;
}

void check_apply_batch_step_rejections() {
  auto ops = mosa::OperatorTable::iso_core();
  const auto before = ops.entries();
  auto expect_reject = [&](const std::vector<mosa::OpDef>& batch, mosa::OpResult expected,
                           std::string_view label) {
    // 状態非依存の ISO 8.14.3 拒否対象は到達不能なため cleared_in_op_batch も偽になり、apply_batch_step は表を変えず拒否する。
    mosa_test::check(!mosa::cleared_in_op_batch(batch, 0), label);
    mosa_test::check(ops.apply_batch_step(batch, 0) == expected, label);
    mosa_test::check(same_ops(ops.entries(), before), label);
  };
  const auto bogus = static_cast<mosa::Specifier>(99);
  expect_reject({{1000, mosa::Specifier::Xfy, ","}, {0, mosa::Specifier::Xfy, ","}},
                mosa::OpResult::ModifyComma, "apply_batch_step rejects comma");
  expect_reject({{-1, mosa::Specifier::Xfx, "a"}, {0, mosa::Specifier::Xfx, "a"}},
                mosa::OpResult::BadPriority, "apply_batch_step rejects negative priority");
  expect_reject({{1201, mosa::Specifier::Xfx, "a"}, {0, mosa::Specifier::Xfx, "a"}},
                mosa::OpResult::BadPriority, "apply_batch_step rejects priority > 1200");
  expect_reject({{500, bogus, "a"}, {0, bogus, "a"}}, mosa::OpResult::BadSpecifier,
                "apply_batch_step rejects bad specifier");
  expect_reject({{500, mosa::Specifier::Xfx, "[]"}, {0, mosa::Specifier::Xfx, "[]"}},
                mosa::OpResult::CreateEmpty, "apply_batch_step rejects []");
  expect_reject({{500, mosa::Specifier::Xfx, "{}"}, {0, mosa::Specifier::Xfx, "{}"}},
                mosa::OpResult::CreateEmpty, "apply_batch_step rejects {}");
  expect_reject({{500, mosa::Specifier::Xfx, "|"}, {0, mosa::Specifier::Xfx, "|"}},
                mosa::OpResult::CreateBar, "apply_batch_step rejects infix | <= 1000");
  expect_reject({{1100, mosa::Specifier::Xf, "|"}, {0, mosa::Specifier::Xf, "|"}},
                mosa::OpResult::CreateBar, "apply_batch_step rejects postfix xf |");
  expect_reject({{1100, mosa::Specifier::Yf, "|"}, {0, mosa::Specifier::Yf, "|"}},
                mosa::OpResult::CreateBar, "apply_batch_step rejects postfix yf |");
  expect_reject({{1100, mosa::Specifier::Fx, "|"}, {0, mosa::Specifier::Fx, "|"}},
                mosa::OpResult::CreateBar, "apply_batch_step rejects prefix fx |");
  expect_reject({{1100, mosa::Specifier::Fy, "|"}, {0, mosa::Specifier::Fy, "|"}},
                mosa::OpResult::CreateBar, "apply_batch_step rejects prefix fy |");
  // 既存中置 + に対する一時後置は状態非依存検査を通るため、apply_batch_step は共存検査だけを後回しにする。
  const std::vector<mosa::OpDef> transient_plus{
      {300, mosa::Specifier::Xf, "+"}, {0, mosa::Specifier::Xf, "+"}};
  mosa_test::check(mosa::cleared_in_op_batch(transient_plus, 0), "transient postfix + is cleared");
  mosa_test::check(ops.apply_batch_step(transient_plus, 0) == mosa::OpResult::Ok,
                   "apply_batch_step defers InfixAndPostfix for cleared entry");
  mosa_test::check(ops.apply_batch_step(transient_plus, 1) == mosa::OpResult::Ok,
                   "apply_batch_step clears transient postfix + at index 1");
  mosa_test::check(same_ops(ops.entries(), before), "transient postfix + round-trip restores table");
}

void check_batch_fate_cutoff() {
  const std::vector<mosa::OpDef> bar_cut{
      {1100, mosa::Specifier::Xfx, "|"}, {500, mosa::Specifier::Yfx, "|"}, {0, mosa::Specifier::Yfx, "|"}};
  mosa_test::check(!mosa::cleared_in_op_batch(bar_cut, 0) && !mosa::surviving_batch_specifier(bar_cut, 0),
                   "batch fate stops at CreateBar for |");
  const std::vector<mosa::OpDef> clash_before{
      {450, mosa::Specifier::Xfx, "a"}, {300, mosa::Specifier::Xf, "a"}, {480, mosa::Specifier::Yfx, "a"}};
  mosa_test::check(!mosa::cleared_in_op_batch(clash_before, 0) && !mosa::surviving_batch_specifier(clash_before, 0),
                   "batch fate stops at intra-batch infix/postfix clash before override");
  const std::vector<mosa::OpDef> clash_after{
      {450, mosa::Specifier::Xfx, "a"}, {480, mosa::Specifier::Yfx, "a"}, {300, mosa::Specifier::Xf, "a"}};
  mosa_test::check(!mosa::cleared_in_op_batch(clash_after, 0) && !mosa::surviving_batch_specifier(clash_after, 0),
                   "batch fate discards surviving specifier if same name fails later");
  const std::vector<mosa::OpDef> valid_override{
      {450, mosa::Specifier::Xfx, "a"}, {480, mosa::Specifier::Yfx, "a"}};
  const auto surviving = mosa::surviving_batch_specifier(valid_override, 0);
  mosa_test::check(!mosa::cleared_in_op_batch(valid_override, 0) && surviving == mosa::Specifier::Yfx,
                   "batch fate reports final surviving specifier on valid override");
}

// BUG-08 R7 Low 2: analyze_op_batch は同名反復を含む長大バッチでも 1 パス O(N) で正確な運命を返す。
void check_batch_fate_linear_scale() {
  std::vector<mosa::OpDef> repeated(5000, mosa::OpDef{500, mosa::Specifier::Xfx, "rep_a"});
  const auto rep_fates = mosa::analyze_op_batch(repeated);
  mosa_test::check(rep_fates.size() == repeated.size() && !rep_fates.front().cleared &&
                       !rep_fates.front().surviving_other.has_value(),
                   "5000 repeated same-specifier entries have no cleared or surviving_other");
  auto ops = mosa::OperatorTable::iso_core();
  mosa_test::check(ops.define_batch(repeated) == mosa::OpResult::Ok, "define_batch handles 5000 repeated entries");
  repeated.push_back(mosa::OpDef{480, mosa::Specifier::Yfx, "rep_a"});
  const auto ov_fates = mosa::analyze_op_batch(repeated);
  mosa_test::check(!ov_fates.front().cleared && ov_fates.front().surviving_other == mosa::Specifier::Yfx &&
                       !ov_fates.back().surviving_other.has_value(),
                   "linear analyze_op_batch marks all prior same-class entries with final surviving specifier");
  repeated.push_back(mosa::OpDef{0, mosa::Specifier::Yfx, "rep_a"});
  const auto clr_fates = mosa::analyze_op_batch(repeated);
  mosa_test::check(clr_fates.front().cleared && clr_fates[4999].cleared && clr_fates[5000].cleared &&
                       !clr_fates.back().cleared,
                   "linear analyze_op_batch marks entire open span cleared on matching op(0)");
}

// BUG-08 R9 Low 1: apply_batch_step は cleared=true でも priority <= 0 を define() へ渡して完全一致削除・拒否を保つ。
void check_apply_batch_step_zero_cleared() {
  auto ops = mosa::OperatorTable::iso_core();
  const auto before = ops.entries();
  const auto has_zero = [](const std::vector<mosa::OpDef>& list) {
    for (const auto& op : list) {
      if (op.priority == 0) return true;
    }
    return false;
  };
  const mosa::OpDef zero_xfx{0, mosa::Specifier::Xfx, "+"};
  mosa_test::check(ops.apply_batch_step(zero_xfx, true) == mosa::OpResult::Ok && same_ops(ops.entries(), before) &&
                       !has_zero(ops.lookup("+")) && !has_zero(ops.entries()),
                   "apply_batch_step(0 xfx +, cleared=true) keeps 500 yfx + and 200 fy + without priority-0 entry");
  const mosa::OpDef zero_yfx{0, mosa::Specifier::Yfx, "+"};
  mosa_test::check(ops.apply_batch_step(zero_yfx, true) == mosa::OpResult::Ok &&
                       ops.lookup("+").size() == 1 && ops.lookup("+")[0].specifier == mosa::Specifier::Fy &&
                       !has_zero(ops.lookup("+")) && !has_zero(ops.entries()),
                   "apply_batch_step(0 yfx +, cleared=true) deletes only yfx + and leaves fy + without priority-0 entry");
  const auto after_del = ops.entries();
  const mosa::OpDef zero_comma{0, mosa::Specifier::Xfy, ","};
  mosa_test::check(ops.apply_batch_step(zero_comma, true) == mosa::OpResult::ModifyComma &&
                       same_ops(ops.entries(), after_del),
                   "apply_batch_step(0 xfy ,, cleared=true) rejects ModifyComma without mutating table");
}

// BUG-08 R10 Low 1 & Medium 2: apply_batch_step の範囲外保護、O(1) 空間 analyze_single_op、admits の同値性。
void check_r10_batch_step_bounds_and_admits() {
  auto ops = mosa::OperatorTable::iso_core();
  const auto before = ops.entries();
  const std::vector<mosa::OpDef> empty_batch;
  const std::vector<mosa::OpDef> pair_batch{{400, mosa::Specifier::Xfx, "r10_a"}, {0, mosa::Specifier::Xfx, "r10_a"}};
  mosa_test::check(ops.apply_batch_step(empty_batch, 0) == mosa::OpResult::BadPriority &&
                       ops.apply_batch_step(pair_batch, 2) == mosa::OpResult::BadPriority &&
                       ops.apply_batch_step(pair_batch, 99) == mosa::OpResult::BadPriority &&
                       same_ops(ops.entries(), before),
                   "apply_batch_step rejects out-of-range index without UB or mutating table");
  // analyze_single_op が analyze_op_batch と全パターンで一致することを確認する。
  const std::vector<mosa::OpDef> closed_then_bad{
      {400, mosa::Specifier::Xfx, "a"}, {0, mosa::Specifier::Xfx, "a"}, {1201, mosa::Specifier::Xfx, "a"}};
  const std::vector<mosa::OpDef> ovr_closed{
      {400, mosa::Specifier::Xfx, "a"}, {450, mosa::Specifier::Yfx, "a"}, {0, mosa::Specifier::Yfx, "a"}};
  const std::vector<mosa::OpDef> aba_same{
      {400, mosa::Specifier::Xfx, "a"}, {450, mosa::Specifier::Yfx, "a"}, {480, mosa::Specifier::Xfx, "a"}};
  for (const auto& seq : {closed_then_bad, ovr_closed, aba_same}) {
    const auto all = mosa::analyze_op_batch(seq);
    for (std::size_t i = 0; i < seq.size(); ++i) {
      mosa_test::check(mosa::cleared_in_op_batch(seq, i) == all[i].cleared &&
                           mosa::surviving_batch_specifier(seq, i) == all[i].surviving_other,
                       "O(1)-space analyze_single_op matches analyze_op_batch");
    }
    mosa_test::check(!mosa::cleared_in_op_batch(seq, seq.size()) &&
                         !mosa::surviving_batch_specifier(seq, seq.size()).has_value(),
                     "analyze_single_op out-of-range returns empty fate");
  }
  // OperatorView::admits が基底の正定義・局所の正定義・明示 op(0)・shadow_masks_ を正確に反映する。
  auto base = mosa::OperatorTable::iso_core();
  mosa_test::check(base.define(500, mosa::Specifier::Xfx, "vop") == mosa::OpResult::Ok, "base xfx vop");
  mosa::OperatorTable local;
  local.define_local(450, mosa::Specifier::Yfx, "vop", base);
  local.define_local(0, mosa::Specifier::Yfx, "vop", base);
  const mosa::OperatorView view{base, &local};
  mosa_test::check(view.admits(300, mosa::Specifier::Xf, "vop") == mosa::OpResult::Ok &&
                       view.admits(300, mosa::Specifier::Xf, "+") == mosa::OpResult::InfixAndPostfix &&
                       view.admits(300, mosa::Specifier::Fx, "+") == mosa::OpResult::Ok &&
                       view.admits(0, mosa::Specifier::Xf, "+") == mosa::OpResult::Ok,
                   "O(|G|+|L|) OperatorView::admits respects shadow_masks_ and base/local visibility");
  local.define_local(300, mosa::Specifier::Xf, "vop", base);
  mosa_test::check(view.admits(400, mosa::Specifier::Xfx, "vop") == mosa::OpResult::InfixAndPostfix &&
                       view.admits(400, mosa::Specifier::Fx, "vop") == mosa::OpResult::Ok,
                   "O(|G|+|L|) OperatorView::admits rejects infix against local postfix");
}

// BUG-08 R11 Low 2: OperatorView は global_ に含まれる優先度 0 の墓石を lookup / entries / admits から除外する。
void check_r11_view_filters_global_tombstones() {
  mosa::OperatorTable global_t;
  global_t.define_local(0, mosa::Specifier::Xfx, "g0");
  global_t.define_local(0, mosa::Specifier::Xfx, "gmix");
  global_t.define_local(400, mosa::Specifier::Yfx, "gmix");
  const auto has_zero = [](const std::vector<mosa::OpDef>& list) {
    for (const auto& op : list) {
      if (op.priority == 0) return true;
    }
    return false;
  };
  const mosa::OperatorView single{global_t};
  const auto gmix_ops = single.lookup("gmix");
  mosa_test::check(single.lookup("g0").empty() && gmix_ops.size() == 1 && gmix_ops[0].priority == 400 &&
                       gmix_ops[0].specifier == mosa::Specifier::Yfx && !has_zero(single.entries()) &&
                       single.admits(300, mosa::Specifier::Xf, "g0") == mosa::OpResult::Ok &&
                       single.admits(300, mosa::Specifier::Xf, "gmix") == mosa::OpResult::InfixAndPostfix,
                   "R11 L2 single-layer OperatorView filters priority-0 tombstones in global_");
  mosa::OperatorTable local;
  local.define_local(0, mosa::Specifier::Yfx, "gmix");
  const mosa::OperatorView layered{global_t, &local};
  mosa_test::check(layered.lookup("g0").empty() && layered.lookup("gmix").empty() && layered.entries().empty() &&
                       layered.admits(300, mosa::Specifier::Xf, "g0") == mosa::OpResult::Ok &&
                       layered.admits(300, mosa::Specifier::Xf, "gmix") == mosa::OpResult::Ok,
                   "R11 L2 layered OperatorView filters priority-0 tombstones in global_");
  mosa_test::check(global_t.define(300, mosa::Specifier::Xf, "g0") == mosa::OpResult::Ok,
                   "R11 L2 named_kind ignores priority-0 tombstones on define");
}

// ExportOpSet 用の wipe_class / wipe_local_class / erase_local_zero の境界動作を確認する。
void check_wipe_and_erase_local_zero() {
  mosa::OperatorTable user_t;
  mosa_test::check(user_t.define(500, mosa::Specifier::Xfx, "wop") == mosa::OpResult::Ok &&
                       user_t.define(200, mosa::Specifier::Fx, "wop") == mosa::OpResult::Ok,
                   "prepare user_t for wipe_class");
  user_t.wipe_class("wop", mosa::Specifier::Yfx);
  mosa_test::check(user_t.lookup("wop").size() == 1 && user_t.lookup("wop")[0].specifier == mosa::Specifier::Fx,
                   "wipe_class removes entire infix class while keeping prefix");
  mosa::OperatorTable base;
  mosa_test::check(base.define(500, mosa::Specifier::Xfx, "lw") == mosa::OpResult::Ok &&
                       base.define(200, mosa::Specifier::Fy, "lw") == mosa::OpResult::Ok,
                   "prepare base for wipe_local_class");
  mosa::OperatorTable local;
  local.define_local(400, mosa::Specifier::Yfx, "lw", base);
  local.define_local(0, mosa::Specifier::Fx, "lw", base);
  const std::array<const mosa::OperatorTable*, 1> bases{&base};
  local.wipe_local_class("lw", mosa::Specifier::Xfx, bases);
  mosa_test::check(local.hides("lw", mosa::Specifier::Xfx) && local.hides("lw", mosa::Specifier::Fx) &&
                       !local.hides("lw", mosa::Specifier::Yfx) && !local.hides("lw", mosa::Specifier::Fy),
                   "wipe_local_class refreshes shadow_masks_ from base and preserves explicit op(0)");
  local.define_local(300, mosa::Specifier::Xf, "lw", base);
  const mosa::OperatorView view{base, &local};
  mosa_test::check(view.admits(450, mosa::Specifier::Xfx, "lw") == mosa::OpResult::InfixAndPostfix,
                   "shadow_masks_ rebuilt by wipe_local_class prevents infix resurrection");
  local.define_local(0, mosa::Specifier::Xf, "ez", base);
  local.define_local(420, mosa::Specifier::Yfx, "ez", base);
  local.erase_local_zero("ez", mosa::Specifier::Xf);
  mosa_test::check(!local.hides("ez", mosa::Specifier::Xf) && local.hides("ez", mosa::Specifier::Yfx),
                   "erase_local_zero removes only explicit zero while keeping local positive");
  local.erase_local_zero("lw", mosa::Specifier::Xfx);
  mosa_test::check(local.hides("lw", mosa::Specifier::Xfx),
                   "erase_local_zero does not clear shadow_masks_");
}

// wipe_class / wipe_local_class / erase_local_zero の範囲外指定子・変更禁止名・自己参照保護を確認する。
void check_wipe_and_erase_guards() {
  mosa::OperatorTable iso = mosa::OperatorTable::iso_core();
  iso.wipe_class(",", mosa::Specifier::Xfx);
  iso.wipe_class(",", mosa::Specifier::Xfy);
  const auto comma = iso.lookup(",");
  mosa_test::check(comma.size() == 1 && comma[0].priority == 1000 && comma[0].specifier == mosa::Specifier::Xfy,
                   "wipe_class ignores immutable comma");
  const auto plus_before = iso.lookup("+").size();
  iso.wipe_class("+", static_cast<mosa::Specifier>(99));
  iso.wipe_class("+", static_cast<mosa::Specifier>(-1));
  mosa_test::check(iso.lookup("+").size() == plus_before, "wipe_class ignores out-of-range specifier");
  mosa::OperatorTable local;
  const std::array<const mosa::OperatorTable*, 1> bases{&iso};
  local.wipe_local_class(",", mosa::Specifier::Xfx, bases);
  local.wipe_local_class(",", mosa::Specifier::Xfy, bases);
  local.wipe_local_class("+", static_cast<mosa::Specifier>(99), bases);
  const mosa::OperatorView view{iso, &local};
  mosa_test::check(!local.hides(",", mosa::Specifier::Xfy) && view.lookup(",").size() == 1 &&
                       !local.hides("+", mosa::Specifier::Yfx) && !local.hides("+", mosa::Specifier::Fy),
                   "wipe_local_class ignores immutable comma and out-of-range specifier");
  local.define_local(0, mosa::Specifier::Xfx, "ezg", iso);
  local.erase_local_zero("ezg", static_cast<mosa::Specifier>(99));
  mosa_test::check(local.hides("ezg", mosa::Specifier::Xfx), "erase_local_zero ignores out-of-range specifier");
  local.erase_local_zero("ezg", mosa::Specifier::Xfx);
  mosa_test::check(!local.hides("ezg", mosa::Specifier::Xfx), "erase_local_zero clears valid zero");
  const std::string long_name = "long_operator_name_exceeding_sso_buffer_capacity";
  mosa_test::check(iso.define(500, mosa::Specifier::Xfx, long_name) == mosa::OpResult::Ok, "define long op");
  local.define_local(400, mosa::Specifier::Yfx, long_name, iso);
  local.define_local(0, mosa::Specifier::Fx, long_name, iso);
  const auto snap = local.entries();
  const std::array<const mosa::OperatorTable*, 2> self_bases{&iso, &local};
  local.wipe_local_class(snap.front().name, mosa::Specifier::Xfx, self_bases);
  iso.wipe_class(snap.front().name, mosa::Specifier::Xfx);
  local.erase_local_zero(snap.back().name, mosa::Specifier::Fx);
  mosa_test::check(iso.lookup(long_name).empty() && !local.hides(long_name, mosa::Specifier::Fx) &&
                       local.hides(long_name, mosa::Specifier::Xfx),
                   "wipe and erase helpers handle long names and self-referencing bases safely");
}

}  // namespace

int main() {
  check_core();
  check_rejections();
  check_view();
  check_view_zero_mask();
  check_view_override_then_zero();
  check_view_no_future_poison();
  check_view_entries();
  check_view_shadow_mask_isolated();
  check_view_late_user_after_shadow();
  check_define_batch();
  check_apply_batch_step_rejections();
  check_batch_fate_cutoff();
  check_batch_fate_linear_scale();
  check_apply_batch_step_zero_cleared();
  check_r10_batch_step_bounds_and_admits();
  check_r11_view_filters_global_tombstones();
  check_wipe_and_erase_local_zero();
  check_wipe_and_erase_guards();
  return mosa_test::failures();
}
