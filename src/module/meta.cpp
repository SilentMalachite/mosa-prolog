// meta_predicate/1 の宣言と、呼び出しで引数に付ける限定（SPEC 第5節、ISO/IEC 13211-2 7.2.2）。
// モード: meta_predicate(+head)。引数は 0〜9、:、^、//、+、-、?、*。
// エラー: instantiation_error、type_error(callable, H)、domain_error(meta_argument_specifier, A)。
// テスト: tests/pl/modules.pl、tests/cpp/module_load_test.cpp
#include "module.hpp"

#include "../machine/internal.hpp"

#include <array>
#include <string_view>
#include <vector>

namespace mosa {

namespace {

bool qualified(const Impl& machine, Cell cell) {
  return cell.tag() == Tag::Str && machine.heap.functor_arity(cell) == 2 &&
         machine.atoms.name(machine.heap.functor_atom(cell)) == ":";
}

std::optional<MetaArg> spec_of_atom(Impl& machine, std::string_view text) {
  if (text == ":") return MetaArg{MetaArg::Kind::Colon, 0, 0};
  if (text == "^") return MetaArg{MetaArg::Kind::Caret, 0, 0};
  if (text == "//") return MetaArg{MetaArg::Kind::Dcg, 0, 0};
  if (text == "+" || text == "-" || text == "?" || text == "*") {
    return MetaArg{MetaArg::Kind::None, 0, machine.atoms.intern(text)};
  }
  return std::nullopt;
}

std::optional<Cell> read_arg(Impl& machine, Cell cell, MetaArg& arg) {
  cell = machine.heap.deref(cell);
  if (machine.heap.unbound(cell)) return formal_instantiation(machine);
  if (cell.tag() == Tag::Int) {
    const auto value = machine.heap.integer_value(cell);
    if (value >= 0 && value <= 9) {
      arg = MetaArg{MetaArg::Kind::Goal, static_cast<std::uint8_t>(value), 0};
      return std::nullopt;
    }
  }
  if (cell.tag() == Tag::Atom) {
    if (const auto found = spec_of_atom(machine, machine.atoms.name(static_cast<std::uint32_t>(cell.raw() >> 3)))) {
      arg = *found;
      return std::nullopt;
    }
  }
  return formal_domain(machine, "meta_argument_specifier", cell);
}

Cell spec_cell(Impl& machine, const MetaArg& arg) {
  switch (arg.kind) {
    case MetaArg::Kind::Goal: return machine.heap.integer(arg.extra);
    case MetaArg::Kind::Colon: return machine.heap.atom(machine.atoms.intern(":"));
    case MetaArg::Kind::Caret: return machine.heap.atom(machine.atoms.intern("^"));
    case MetaArg::Kind::Dcg: return machine.heap.atom(machine.atoms.intern("//"));
    case MetaArg::Kind::None: break;
  }
  return machine.heap.atom(arg.mode);
}

// args は空でない。meta_head は空の宣言で先に返り、builtin_meta_head は空を渡さない（レビュー L-15）。
Cell head_of(Impl& machine, std::uint32_t name, const std::vector<MetaArg>& args) {
  std::vector<Cell> cells;
  cells.reserve(args.size());
  for (const MetaArg& arg : args) cells.push_back(spec_cell(machine, arg));
  // 読み手と同じく '.'/2 はリストにする。構造体で返すと、利用者の書いた '.'(0, ?) と単一化しない。
  if (cells.size() == 2 && machine.atoms.name(name) == ".") return machine.heap.list(cells[0], cells[1]);
  return machine.heap.structure(name, cells);
}

struct BuiltinMeta {
  std::string_view name;
  std::uint16_t arity;
  // 1 文字が引数 1 つ。数字は閉包の追加引数の数、ほかは同じ名前のアトム。
  std::string_view specs;
};

// 制御構文と、ゴールを受ける組込。call/N は表に置かず、アリティから作る。
constexpr auto kBuiltinMeta = std::to_array<BuiltinMeta>({
    {",", 2, "00"},     {";", 2, "00"},      {"->", 2, "00"},  {"*->", 2, "00"}, {"\\+", 1, "0"},
    {"once", 1, "0"},   {"catch", 3, "0?0"}, {"findall", 3, "?0-"}, {"findall", 4, "?0-?"},
    {"bagof", 3, "?^-"}, {"setof", 3, "?^-"}, {"forall", 2, "00"}, {"if", 3, "000"},
    {"setup_call_cleanup", 3, "000"}, {"phrase", 2, "2?"}, {"phrase", 3, "2??"},
    // レビュー N-06。表は predicate_property/2 だけが読む。ゴールは前から呼び手の文脈で動く（iso-notes 8 with_output_to/2）。
    {"with_output_to", 2, "?0"},
});

std::vector<MetaArg> parse_specs(Impl& machine, std::string_view specs) {
  std::vector<MetaArg> args;
  for (const char letter : specs) {
    if (letter >= '0' && letter <= '9') {
      args.push_back(MetaArg{MetaArg::Kind::Goal, static_cast<std::uint8_t>(letter - '0'), 0});
      continue;
    }
    args.push_back(spec_of_atom(machine, std::string_view{&letter, 1}).value_or(MetaArg{}));
  }
  return args;
}

}  // namespace

std::optional<Cell> read_meta_spec(Impl& machine, Cell head, std::vector<MetaArg>& args) {
  head = machine.heap.deref(head);
  if (machine.heap.unbound(head)) return formal_instantiation(machine);
  // :- meta_predicate foo. は誤りにしないが、印を付ける引数が無いので何も残さない。predicate_property/2 に
  // meta_predicate(foo) は出ない（レビュー L-15。tests/pl/modules.pl の l15_meta_atom）。
  if (head.tag() == Tag::Atom) {
    args.clear();
    return std::nullopt;
  }
  // 読み手は '.'(0, ?) をリストのセルにする（レビュー M28）。
  const bool list = head.tag() == Tag::Lis;
  if (head.tag() != Tag::Str && !list) return formal_type(machine, "callable", head);
  std::vector<MetaArg> parsed;
  const std::uint16_t arity = list ? 2 : machine.heap.functor_arity(head);
  for (std::uint16_t index = 0; index < arity; ++index) {
    MetaArg arg;
    const Cell part = !list ? machine.heap.arg(head, index)
                      : index == 0 ? machine.heap.list_head(head) : machine.heap.list_tail(head);
    if (const auto formal = read_arg(machine, part, arg)) return formal;
    parsed.push_back(arg);
  }
  args = std::move(parsed);
  return std::nullopt;
}

Cell qualify_goal(Impl& machine, std::uint32_t context, Cell actual) {
  const Cell value = machine.heap.deref(actual);
  // 呼び手がもう M: を付けていれば、その M を使う。二重に包むと、行き先が呼び手の文脈に戻る。
  if (qualified(machine, value)) return actual;
  const std::array<Cell, 2> parts{machine.heap.atom(context), actual};
  return machine.heap.structure(machine.atoms.intern(":"), parts);
}

// レビュー H-13。^ の引数（bagof/3 と setof/3 の Goal）は、先頭の ^ の鎖の内側のゴールを包む。外を包むと M:(V^G) に
// なり、bagof/3 は先頭の ^ しか外さない（open-items「Findings not taken」）ので ^/2 を呼んでいた。巡回する鎖は包まずに
// 返し、bagof/3 がふつうと同じく resource_error(cyclic_term) を出す（iso-notes 7.3.3）。鎖は深くなりうるので、再帰せずに
// 外した変数を覚えて内から組み直す。内側がもう M: を持てば、qualify_goal と同じく元のまま返す。
Cell qualify_caret(Impl& machine, std::uint32_t context, Cell actual) {
  std::vector<Cell> vars;
  Cell inner = machine.heap.deref(actual);
  LayerWatch watch(inner);
  while (inner.tag() == Tag::Str && machine.heap.functor_arity(inner) == 2 &&
         machine.atoms.name(machine.heap.functor_atom(inner)) == "^") {
    vars.push_back(machine.heap.arg(inner, 0));
    inner = machine.heap.deref(machine.heap.arg(inner, 1));
    if (watch.returned_to(inner)) return actual;
  }
  if (vars.empty()) return qualify_goal(machine, context, actual);
  if (qualified(machine, inner)) return actual;
  Cell goal = qualify_goal(machine, context, inner);
  const std::uint32_t caret = machine.atoms.intern("^");
  for (auto var = vars.rbegin(); var != vars.rend(); ++var) {
    goal = machine.heap.structure(caret, std::array<Cell, 2>{*var, goal});
  }
  return goal;
}

Cell meta_argument(Impl& machine, const Predicate& predicate, std::uint32_t context, std::size_t index,
                   Cell actual) {
  if (index >= predicate.meta.size() || predicate.meta[index].kind == MetaArg::Kind::None) return actual;
  if (predicate.meta[index].kind == MetaArg::Kind::Caret) return qualify_caret(machine, context, actual);
  return qualify_goal(machine, context, actual);
}

void adopt_meta(Impl& machine, Predicate& predicate) {
  Module* module = find_module(machine, predicate.module);
  if (module == nullptr) return;
  auto& pending = module->pending_meta;
  for (auto it = pending.begin(); it != pending.end(); ++it) {
    if (it->name != predicate.name || it->arity != predicate.arity) continue;
    predicate.meta = std::move(it->args);
    predicate.meta_declared = true;
    pending.erase(it);
    return;
  }
}

bool wraps_arg(const Predicate& predicate, std::size_t index) {
  return index < predicate.meta.size() && predicate.meta[index].kind != MetaArg::Kind::None;
}

bool wraps_first(const Predicate& predicate) { return wraps_arg(predicate, 0); }

std::optional<Cell> meta_head(Impl& machine, const Predicate& predicate) {
  if (predicate.meta.empty()) return std::nullopt;
  return head_of(machine, predicate.name, predicate.meta);
}

std::optional<Cell> builtin_meta_head(Impl& machine, std::uint32_t name, std::uint16_t arity) {
  const auto text = machine.atoms.name(name);
  if (text == "call" && arity >= 1) {
    std::vector<MetaArg> args{MetaArg{MetaArg::Kind::Goal, static_cast<std::uint8_t>(arity - 1), 0}};
    for (std::uint16_t index = 1; index < arity; ++index) args.push_back(*spec_of_atom(machine, "?"));
    return head_of(machine, name, args);
  }
  for (const BuiltinMeta& item : kBuiltinMeta) {
    if (item.name == text && item.arity == arity) return head_of(machine, name, parse_specs(machine, item.specs));
  }
  return std::nullopt;
}

}
