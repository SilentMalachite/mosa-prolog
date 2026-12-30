// :/2 限定ゴールと、読み込みの指令 module/2、export/1（SPEC 第5節、ADR 0006）。
// モード: :(+atom, +callable)、module(+atom, +list)、export(+predicate_indicator_or_list)。
// エラー: instantiation_error、type_error(atom, M)、existence_error(module, M)、type_error(callable, M:G)、
//         permission_error(create, module, M)（最初の項でない module/2、M が user か system）、type_error(list, L)、
//         type_error(predicate_indicator, PI)、
//         type_error(integer, A)、domain_error(not_less_than_zero, A)、representation_error(max_arity)。
//         A の Big（フェーズ10）は、負なら domain_error、正なら representation_error(max_arity)。
//         M:G の G の制御構造が巡回すれば resource_error(cyclic_term)（iso-notes 7.3.3、2026-11-17 の持ち主の決定 A）。
// 述語指示子は Name//Arity も Name/(Arity+2) として受ける（ADR 0024 改訂 3）。
// テスト: tests/pl/modules.pl、tests/pl/bigint.pl、tests/cpp/module_load_test.cpp、tests/cpp/module_ops_test.cpp、tests/cpp/dcg_test.cpp、
//   tests/cpp/bigint_heap_test.cpp、tests/cpp/debugger_test.cpp（ライブラリの外で書いた Lib:G の箱、ADR 0028）
#include "module.hpp"

#include "../machine/internal.hpp"

#include <array>
#include <string>
#include <utility>
#include <vector>

namespace mosa {

namespace {

std::uint32_t atom_of(Cell cell) { return static_cast<std::uint32_t>(cell.raw() >> 3); }

bool is_callable(Cell cell) { return cell.tag() == Tag::Atom || cell.tag() == Tag::Str || cell.tag() == Tag::Lis; }

// mosac の翻訳の記録にも、ファイルが宣言したモジュールを書き留める。後で別のファイルが同じ名前を宣言して奪うと
// Module::file からは引けなくなるが、奪われたライブラリのファイルは起動時の最初の library(_) が読むので同梱が要る
// （レビュー 2026-11-20 の H-28 の敵対的レビュー A1）。
void note_module_file(Impl& machine, std::string_view file, std::uint32_t module) {
  if (machine.translation == nullptr || file.empty()) return;
  for (TranslationLog::File& logged : machine.translation->files) {
    if (logged.key == file) logged.module = module;
  }
}

bool is_op_item(const Impl& machine, Cell cell) {
  cell = machine.heap.deref(cell);
  return cell.tag() == Tag::Str && machine.heap.functor_arity(cell) == 3 &&
         machine.atoms.name(machine.heap.functor_atom(cell)) == "op";
}

// 1 つの PI でもリストでもよい。module/2 の第 2 引数は呼び出し側がリストに限る。
// ops があれば op(P, T, N) も受ける（module/2 の公開リストだけ）。検査は op/3 と同じ順。
std::optional<Cell> read_indicators(Impl& machine, Cell cell, std::uint32_t module, std::vector<PredKey>& keys,
                                    std::vector<OpRequest>* ops = nullptr) {
  cell = machine.heap.deref(cell);
  const WalkedList walked = walk_list(machine, cell);
  if (walked.shape == ListShape::Variable || walked.shape == ListShape::Partial) {
    return formal_instantiation(machine);
  }
  std::vector<Cell> items = walked.items;
  if (walked.shape != ListShape::Proper) {
    if (cell.tag() == Tag::Lis) return formal_type(machine, "list", cell);
    items = {cell};
  }
  for (const Cell item : items) {
    if (ops != nullptr && is_op_item(machine, item)) {
      const Cell op = machine.heap.deref(item);
      OpRequest request;
      const auto formal =
          read_op_request(machine, machine.heap.arg(op, 0), machine.heap.arg(op, 1), machine.heap.arg(op, 2), request);
      if (formal) return formal;
      ops->push_back(std::move(request));
      continue;
    }
    PredKey key{module, 0, 0};
    if (const auto formal = read_indicator(machine, item, key)) return formal;
    keys.push_back(key);
  }
  return std::nullopt;
}

// 組込はどのモジュールが公開しても同じ system の定義を指す。前の reexport があればそのまま残す。
void add_keys(const Impl& machine, Module& module, const std::vector<PredKey>& keys) {
  for (const PredKey& key : keys) {
    bool known = false;
    for (const Export& old : module.exports) known = known || (old.name == key.name && old.arity == key.arity);
    if (known) continue;
    const auto from = is_builtin_procedure(machine, key.name, key.arity) ? machine.system_module : module.name;
    module.exports.push_back(Export{key.name, key.arity, from, key.name});
  }
}

}  // namespace

namespace {

// 公開の演算子はこのモジュールの中でも効く。取り込み側へは import_ops が写す。
// declare_module がモジュール表を書き換える前に一時表で検証・構築し、cond.tolerate でも半端な変更を残さない。
std::optional<Cell> build_export_ops(Impl& machine, const std::vector<OpRequest>& requests, OperatorTable& local_ops,
                                     ExportOpSet& export_ops) {
  if (requests.empty()) return std::nullopt;
  std::vector<OpDef> flat;
  std::vector<Cell> culprits;
  for (const OpRequest& request : requests) {
    for (const OpName& op : request.names) {
      flat.push_back(OpDef{request.priority, request.specifier, op.text});
      culprits.push_back(op.cell);
    }
  }
  if (const auto failure = define_local_ops(machine, local_ops, flat)) {
    return formal_permission(machine, failure->result == OpResult::ModifyComma ? "modify" : "create", "operator",
                             culprits[failure->index]);
  }
  export_ops = make_export_ops(flat);
  return std::nullopt;
}

}  // namespace

bool builtin_qualify(Impl& machine, const Goal& goal) {
  const Cell module = machine.heap.deref(goal.arg(machine, 0));
  const Cell inner = machine.heap.deref(goal.arg(machine, 1));
  if (machine.heap.unbound(module) || machine.heap.unbound(inner)) {
    raise_formal(machine, formal_instantiation(machine), goal.name, goal.arity);
    return true;
  }
  if (module.tag() != Tag::Atom) {
    raise_formal(machine, formal_type(machine, "atom", module), goal.name, goal.arity);
    return true;
  }
  if (find_module(machine, atom_of(module)) == nullptr) {
    raise_formal(machine, formal_existence(machine, "module", module), goal.name, goal.arity);
    return true;
  }
  const Compiled compiled = is_callable(inner) ? compile_goal(machine.heap, inner) : Compiled{};
  if (!is_callable(inner) || !body_callable(*compiled.term)) {
    // culprit は利用者が書いた M:G 全体。call(M:G) の引数と同じ項になる（iso-notes の決定 A）。
    const std::array<Cell, 2> parts{module, inner};
    const Cell culprit = machine.heap.structure(goal.name, parts);
    raise_formal(machine, formal_type(machine, "callable", culprit), goal.name, goal.arity);
    return true;
  }
  if (raise_cyclic_goal(machine, compiled, goal.name, goal.arity)) return true;
  // 枠のカットの境界をそのまま渡す。M:G はカットに透明である（iso-notes の決定 A）。
  // リストは launch_list が '.'/2 の 1 ゴール枠に組むので、Atom / Fun と同じく単一ゴール扱いとする。
  const bool single =
      compiled.term->tag == IrTag::Atom || compiled.term->tag == IrTag::Fun || compiled.term->tag == IrTag::List;
  launch(machine, compiled.term, goal.cont, goal.cut, compiled.env, atom_of(module));
  // 利用者がライブラリのモジュールで修飾したゴールにも箱を作る（ADR 0028 の改訂）。デバッグを切っていれば分岐 1 つ。
  if (single && debug_active(machine)) debug_box_qualified(machine, goal.module);
  return true;
}

std::optional<int> indicator_arity_shift(const Machine::Impl& machine, Cell cell) {
  if (cell.tag() != Tag::Str || machine.heap.functor_arity(cell) != 2) return std::nullopt;
  const std::string_view name = machine.atoms.name(machine.heap.functor_atom(cell));
  if (name == "/") return 0;
  if (name == "//") return 2;
  return std::nullopt;
}

// abolish/1 と同じ順で PI を確かめる（8.9.4.3）。Name//Arity は Name/(Arity+2) として読む。
// 上限は Arity+2 に対して調べる（素の Arity で調べると 1023 が通って 1025 引数になる）。足し算は 64 ビットで
// 桁あふれしうるので、上限の側から引いて比べる。
std::optional<Cell> read_indicator(Impl& machine, Cell cell, PredKey& key) {
  cell = machine.heap.deref(cell);
  if (machine.heap.unbound(cell)) return formal_instantiation(machine);
  const auto shift = indicator_arity_shift(machine, cell);
  if (!shift) return formal_type(machine, "predicate_indicator", cell);
  const Cell name = machine.heap.deref(machine.heap.arg(cell, 0));
  const Cell arity = machine.heap.deref(machine.heap.arg(cell, 1));
  if (machine.heap.unbound(name) || machine.heap.unbound(arity)) return formal_instantiation(machine);
  if (name.tag() != Tag::Atom) return formal_type(machine, "atom", name);
  if (!is_integer_tag(arity.tag())) return formal_type(machine, "integer", arity);
  const bool big = arity.tag() == Tag::Big;
  if (integer_negative(machine, arity)) {
    return formal_domain(machine, "not_less_than_zero", arity);
  }
  if (big || machine.heap.integer_value(arity) > kMaxArity - *shift) return formal_representation(machine, "max_arity");
  key.name = atom_of(name);
  key.arity = static_cast<std::uint16_t>(machine.heap.integer_value(arity) + *shift);
  return std::nullopt;
}

std::optional<Cell> declare_module(Impl& machine, Cell name, Cell exports, bool first, std::string_view file) {
  name = machine.heap.deref(name);
  exports = machine.heap.deref(exports);
  if (machine.heap.unbound(name)) return formal_instantiation(machine);
  if (name.tag() != Tag::Atom) return formal_type(machine, "atom", name);
  const WalkedList walked = walk_list(machine, exports);
  if (walked.shape == ListShape::Bad) return formal_type(machine, "list", exports);
  std::vector<PredKey> keys;
  std::vector<OpRequest> ops;
  if (const auto formal = read_indicators(machine, exports, atom_of(name), keys, &ops)) return formal;
  if (!first) return formal_permission(machine, "create", "module", name);
  // 初めからある user と system は宣言できない（レビュー H-12、2026-11-21 の持ち主の B、iso-notes 第5節）。使い直すと
  // 読み直しと同じく中を空にするので、user の取り込みが消え、system には利用者の述語が入った。
  if (atom_of(name) == machine.user_module || atom_of(name) == machine.system_module) {
    return formal_permission(machine, "create", "module", name);
  }
  OperatorTable new_ops;
  ExportOpSet new_export_ops;
  if (const auto formal = build_export_ops(machine, ops, new_ops, new_export_ops)) return formal;
  Module* module = find_module(machine, atom_of(name));
  const bool existed = module != nullptr;
  if (module == nullptr) {
    Module created;
    created.name = atom_of(name);
    created.default_import = machine.user_module;
    machine.modules.push_back(std::move(created));
    module = &machine.modules.back();
  }
  // 読み直しは公開と取り込みを作り直す。取り込みはこの後の use_module/1,2 がもう一度足す。
  module->exports.clear();
  module->imports.clear();
  module->aliased = false;
  module->pending_meta.clear();
  module->ops = std::move(new_ops);
  module->export_ops = std::move(new_export_ops);
  // ライブラリの印も戻す。library(Name) の読み込みでは use_file が後で付け直すが、利用者の再定義では付かない。
  module->library = false;
  module->file = std::string{file};
  note_module_file(machine, file, module->name);
  // 同じファイルを別の名前で読み直したら、古いモジュールはもうそのファイルのものではない。
  for (Module& other : machine.modules) {
    if (!file.empty() && other.name != module->name && other.file == file) other.file.clear();
  }
  add_keys(machine, *module, keys);
  // 既存モジュールの再宣言で exports / imports が消え、default_import の別名取り込みが露出した場合、
  // 同一読み込み内の後続ディレクティブでも leap が素通りしないよう via を同期する（M-8）。
  if (existed && !machine.debug.spies.empty()) respell_spies(machine);
  machine.load_module = module->name;
  return std::nullopt;
}

std::optional<Cell> add_exports(Impl& machine, Cell indicators) {
  std::vector<PredKey> keys;
  if (const auto formal = read_indicators(machine, indicators, machine.load_module, keys)) return formal;
  // user には公開の一覧が無い。モジュールでないテキストの export/1 は、引数だけ確かめて何も足さない（SPEC 第5節、
  // reexport と同じ）。前は user の一覧に入り、predicate_property/2 が exported を返した（レビュー L-21）。
  if (machine.load_module == machine.user_module) return std::nullopt;
  Module* module = find_module(machine, machine.load_module);
  if (module != nullptr) add_keys(machine, *module, keys);
  return std::nullopt;
}

}
