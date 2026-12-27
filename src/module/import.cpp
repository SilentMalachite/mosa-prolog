// use_module/2 の取り込み指定と、取り込みの表への登録（SPEC 第5節、ADR 0006）。reexport/1,2 の公開の項目（ADR 0026）。
// 13211-1 に reexport の条項は無い。13211-2 での位置は未確認。
// モード: use_module(+atom)、use_module(+atom, +list)、reexport(+atom)、reexport(+atom, +list)（読み込みの指令。
//         ファイルを開くのは load.cpp）。
// エラー: instantiation_error、type_error(list, L)、type_error(predicate_indicator, PI)、type_error(atom, Alias)、
//         permission_error(import_into, procedure, From:N/A)、existence_error(procedure, M:N/A)。
// テスト: tests/pl/modules.pl、tests/pl/japanese.pl、tests/cpp/module_load_test.cpp、tests/cpp/module_ops_test.cpp
#include "module.hpp"

#include "../machine/internal.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <utility>
#include <vector>

namespace mosa {

namespace {

bool named(const Impl& machine, Cell cell, std::string_view name, std::uint16_t arity) {
  return cell.tag() == Tag::Str && machine.heap.functor_arity(cell) == arity &&
         machine.atoms.name(machine.heap.functor_atom(cell)) == name;
}

// iso-notes の決定どおり、どのモジュールの述語かを付けた M:N/A を culprit にする。
Cell qualified_pi(Impl& machine, std::uint32_t module, std::uint32_t name, std::uint16_t arity) {
  const std::array<Cell, 2> parts{machine.heap.atom(module), cell_functor(machine, name, arity)};
  return machine.heap.structure(machine.atoms.intern(":"), parts);
}

std::optional<Cell> conflict(Impl& machine, std::uint32_t from, std::uint32_t name, std::uint16_t arity) {
  return formal_permission(machine, "import_into", "procedure", qualified_pi(machine, from, name, arity));
}

std::optional<Cell> read_item(Impl& machine, Cell cell, Import& item) {
  cell = machine.heap.deref(cell);
  Cell indicator = cell;
  Cell alias{};
  const bool aliased = named(machine, cell, "as", 2);
  if (aliased) {
    indicator = machine.heap.arg(cell, 0);
    alias = machine.heap.deref(machine.heap.arg(cell, 1));
  }
  PredKey key;
  if (const auto formal = read_indicator(machine, indicator, key)) return formal;
  if (aliased && machine.heap.unbound(alias)) return formal_instantiation(machine);
  if (aliased && alias.tag() != Tag::Atom) return formal_type(machine, "atom", alias);
  item.name = key.name;
  item.arity = key.arity;
  item.alias = aliased ? static_cast<std::uint32_t>(alias.raw() >> 3) : key.name;
  return std::nullopt;
}

// 引数を全部確かめてから spec を埋める。途中の失敗で半端な指定を残さない。
std::optional<Cell> read_list(Impl& machine, Cell list, std::vector<Cell>& items) {
  const WalkedList walked = walk_list(machine, list);
  if (walked.shape == ListShape::Variable || walked.shape == ListShape::Partial) {
    return formal_instantiation(machine);
  }
  if (walked.shape != ListShape::Proper) return formal_type(machine, "list", machine.heap.deref(list));
  items = walked.items;
  return std::nullopt;
}

const Export* exported(const Module& module, std::uint32_t name, std::uint16_t arity) {
  for (const Export& entry : module.exports) {
    if (entry.name == name && entry.arity == arity) return &entry;
  }
  return nullptr;
}

bool excluded(const ImportSpec& spec, const Export& entry) {
  for (const PredKey& item : spec.except) {
    if (item.name == entry.name && item.arity == entry.arity) return true;
  }
  return false;
}

// spec の取り込みを、公開の項目の定義したモジュールとそこでの名前で作る（ADR 0026）。だから resolve_pred は再公開を
// 何段重ねても 1 回で定義に着き、add_import は取り込み元を定義したモジュールで比べる。
std::optional<Cell> spec_items(Impl& machine, const Module& source, const ImportSpec& spec,
                               std::vector<Import>& items) {
  const auto add = [&](const Export& entry, std::uint32_t alias) {
    const PredKey key = export_target(source, entry);
    items.push_back(Import{key.name, key.arity, alias, key.module, source.name});
  };
  if (spec.kind == ImportSpec::Kind::Only) {
    for (const Import& wanted : spec.only) {
      const Export* entry = exported(source, wanted.name, wanted.arity);
      if (entry == nullptr) {
        return formal_existence(machine, "procedure", qualified_pi(machine, source.name, wanted.name, wanted.arity));
      }
      add(*entry, wanted.alias);
    }
    return std::nullopt;
  }
  for (const Export& entry : source.exports) {
    if (spec.kind == ImportSpec::Kind::Except && excluded(spec, entry)) continue;
    add(entry, entry.name);
  }
  return std::nullopt;
}

// 同じ名前と項数の公開は置き換える。module/2 の一覧や前の reexport の項目より、後の reexport が指す定義を公開する。
void put_export(Module& module, const Export& entry) {
  for (Export& old : module.exports) {
    if (old.name != entry.name || old.arity != entry.arity) continue;
    old = entry;
    return;
  }
  module.exports.push_back(entry);
}

std::optional<Cell> add_import(Impl& machine, std::uint32_t into, const Import& item) {
  // 公開の項目は定義したモジュールを指すので、再公開の輪や再公開した側からの取り込みでは取り込み元が into 自身になる。
  // 同じ名前なら into の定義そのものであり、同じ定義に着く取り込みは衝突でない（ADR 0026）。表に入れずに捨てる。
  // 入れると、節が先なら下の find_pred が、節が後なら check_local が断り、結果が読む順で変わる。別名は into の中では
  // 別の名前で、その名前で定義に着く道はこの取り込みしか無いので表に入れる。その名前に into が節を持てば、それは
  // ADR 0026 の「別の述語」なので、ほかの取り込みと同じく衝突にする。
  if (item.from == into && item.name == item.alias) return std::nullopt;
  // system の述語の名前の別名は、system を先に引く（SPEC 第5節の規則 1）ので、どの呼び出しも届かない。ほかの取り込みの
  // 衝突と同じ誤りで断る（レビュー M-17。誤りの形は持ち主への問いで、既定 A）。別名の無い取り込みは、system の名前の
  // 節を取り込み元が持てないので届かない。
  if (item.alias != item.name &&
      (is_builtin_procedure(machine, item.alias, item.arity) || neck_static(machine, item.alias, item.arity))) {
    return conflict(machine, item.from, item.name, item.arity);
  }
  if (find_pred(machine, PredKey{into, item.alias, item.arity}) != nullptr) {
    return conflict(machine, item.from, item.name, item.arity);
  }
  Module* target = find_module(machine, into);
  if (target == nullptr) return std::nullopt;
  for (const Import& old : target->imports) {
    if (old.alias != item.alias || old.arity != item.arity) continue;
    // 同じ取り込み元からの取り込み直しは、読み直しと二重の use_module で起きる。衝突ではない。
    if (old.from == item.from && old.name == item.name) return std::nullopt;
    return conflict(machine, item.from, item.name, item.arity);
  }
  target->imports.push_back(item);
  if (item.alias != item.name) target->aliased = true;
  return std::nullopt;
}

// items を順に表へ足す。巻き戻しは呼び手の apply_imports が import_ops とまとめて行う。
std::optional<Cell> add_all(Impl& machine, std::uint32_t into, const std::vector<Import>& items) {
  for (const Import& item : items) {
    if (const auto formal = add_import(machine, into, item)) return formal;
  }
  return std::nullopt;
}

}  // namespace

std::optional<Cell> parse_imports(Impl& machine, Cell imports, ImportSpec& spec) {
  imports = machine.heap.deref(imports);
  const bool except = named(machine, imports, "except", 1);
  std::vector<Cell> items;
  if (const auto formal = read_list(machine, except ? machine.heap.arg(imports, 0) : imports, items)) return formal;
  ImportSpec parsed;
  parsed.kind = except ? ImportSpec::Kind::Except : ImportSpec::Kind::Only;
  for (const Cell cell : items) {
    if (except) {
      PredKey key;
      if (const auto formal = read_indicator(machine, cell, key)) return formal;
      parsed.except.push_back(key);
      continue;
    }
    Import item;
    if (const auto formal = read_item(machine, cell, item)) return formal;
    parsed.only.push_back(item);
  }
  spec = std::move(parsed);
  return std::nullopt;
}

std::optional<Cell> apply_imports(Impl& machine, std::uint32_t from, std::uint32_t into, const ImportSpec& spec) {
  if (from == into) return std::nullopt;
  const Module* source = find_module(machine, from);
  if (source == nullptr) return std::nullopt;
  std::vector<Import> items;
  if (const auto formal = spec_items(machine, *source, spec, items)) return formal;
  const Module* target = find_module(machine, into);
  const bool has_target = target != nullptr;
  std::vector<Import> saved_imports;
  bool saved_aliased = false;
  if (has_target) {
    saved_imports = target->imports;
    saved_aliased = target->aliased;
  }
  // 述語と演算子の取り込みを一括で成立させ、片方の失敗で半端な取り込みや aliased 印を残さない。
  auto rollback = [&]() {
    if (!has_target) return;
    if (Module* restored = find_module(machine, into)) {
      restored->imports = std::move(saved_imports);
      restored->aliased = saved_aliased;
    }
  };
  if (const auto formal = add_all(machine, into, items)) {
    rollback();
    return formal;
  }
  // 公開の演算子は use_module/1、except、consult で入る。PI のリストでは入らない（iso-notes の決定 A）。
  if (spec.kind != ImportSpec::Kind::Only) {
    if (const auto formal = import_ops(machine, from, into)) {
      rollback();
      return formal;
    }
  }
  // 別名の取り込みは、前に置いたスパイポイントが指す述語を別の名前に替えうる（レビュー RV-I04）。
  // 述語と演算子の取り込みが両方成功した後にだけ更新する。
  const bool aliased = std::any_of(items.begin(), items.end(), [](const Import& item) { return item.alias != item.name; });
  if (aliased && !machine.debug.spies.empty()) respell_spies(machine);
  return std::nullopt;
}

std::optional<Cell> import_exports(Impl& machine, std::uint32_t from, std::uint32_t into) {
  return apply_imports(machine, from, into, ImportSpec{});
}

std::optional<Cell> add_reexports(Impl& machine, std::uint32_t from, std::uint32_t into, const ImportSpec& spec) {
  // user には公開の一覧が無い。モジュールでないテキストの reexport は use_module と同じになる（SPEC 第5節）。
  if (into == machine.user_module || from == into) return std::nullopt;
  const Module* source = find_module(machine, from);
  Module* target = find_module(machine, into);
  if (source == nullptr || target == nullptr) return std::nullopt;
  std::vector<Import> items;
  if (const auto formal = spec_items(machine, *source, spec, items)) return formal;
  // 演算子は取り込みと同じ規則で公開する。PI のリストでは公開しない。
  // 既に検証済みの target->export_ops の上に source->export_ops を段階適用して共存を確かめてから統合する。
  if (spec.kind != ImportSpec::Kind::Only && !source->export_ops.empty()) {
    OperatorTable check;
    const OpResult base_ok = apply_export_ops(check, target->export_ops);
    assert(base_ok == OpResult::Ok);
    (void)base_ok;
    std::size_t failed = 0;
    const OpResult result = apply_export_ops(check, source->export_ops, &failed);
    if (result != OpResult::Ok) return op_permission_formal(machine, result, source->export_ops[failed].def.name);
    for (const Import& item : items) put_export(*target, Export{item.alias, item.arity, item.from, item.name});
    merge_export_ops(target->export_ops, source->export_ops);
    return std::nullopt;
  }
  for (const Import& item : items) put_export(*target, Export{item.alias, item.arity, item.from, item.name});
  return std::nullopt;
}

// 組込は述語表に無いので、system の表の述語はどれも利用者が足したものになる。前は assert、ファイルの system: の節、
// system: の dynamic 宣言で作れ、既定の鎖（user → system）でどのモジュールからも呼べ、デバッガの箱も built_in も
// 持たなかった（レビュー L-24、H-12 の system の半分）。
std::optional<Cell> refuse_system(Impl& machine, std::uint32_t module, std::uint32_t name, std::uint16_t arity) {
  if (module != machine.system_module) return std::nullopt;
  return formal_permission(machine, "modify", "static_procedure", module_indicator(machine, module, name, arity));
}

std::optional<Cell> check_local(Impl& machine, std::uint32_t module, std::uint32_t name, std::uint16_t arity) {
  if (const auto formal = refuse_system(machine, module, name, arity)) return formal;
  const Module* target = find_module(machine, module);
  if (target == nullptr) return std::nullopt;
  for (const Import& item : target->imports) {
    if (item.alias == name && item.arity == arity) return conflict(machine, item.from, item.name, item.arity);
  }
  return std::nullopt;
}

}
