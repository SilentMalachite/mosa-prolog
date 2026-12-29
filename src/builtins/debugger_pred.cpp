// 13211-1 に無い（ADR 0028）。デバッガの 9 つの述語と、スパイポイントの組。ポートはここでは出さない。
// trace/0, notrace/0, debug/0, nodebug/0, nospyall/0, debugging/0
//   引数なし。投げる誤りは無い。nodebug/0 は進み方を leap に戻す（trace の後の spy が creep で動き出さないように）。
// spy(+Spec), nospy(+Spec)
//   Spec は Name、Name/Arity、M:Spec、そのリスト。
//   instantiation_error（Spec か Arity か Name が変数、リストの尾か要素が変数）、type_error(predicate_indicator, S)、
//   type_error(atom, Name)、type_error(integer, Arity)、domain_error(not_less_than_zero, Arity)、
//   representation_error(max_arity)、type_error(list, L)、strip_module の誤り（M が変数、無いモジュール）。
//   spy/1 はポートの無い述語（debug_has_ports）に置かず、1 つも置かなければデバッガを入れない。
// leash(+Ports)
//   Ports は all、none、Port、+Port、-Port、そのリスト。
//   instantiation_error、type_error(atom, X)、type_error(list, L)、domain_error(port, X)。
// ポートのコマンドの + と - も、ここの Name/Arity と同じ置き方を使う（spy_command）。
// テスト: tests/pl/debugger.pl、tests/pl/japanese.pl、tests/mosac/debugger_state.pl、tests/cpp/debugger_test.cpp、
//   tests/cpp/data/debugger（transcript_debug_spy_toggle、transcript_debug_spy_forms、transcript_debug_spy_ja、
//   transcript_debug_spy_after_warning、transcript_debug_spy_alias）
#include "../machine/debug_port.hpp"
#include "../machine/internal.hpp"
#include "../write/spelling.hpp"
#include "mosa/writer.hpp"
#include "write_internal.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace mosa {
namespace {

constexpr std::array<std::string_view, 5> kPortNames{"call", "exit", "redo", "fail", "exception"};

// 名前だけの Spec は arity が無い。
struct SpyTarget {
  std::uint32_t module = 0;
  std::uint32_t name = 0;
  std::optional<std::uint16_t> arity;
};

std::uint32_t atom_of(Cell cell) { return static_cast<std::uint32_t>(cell.raw() >> 3); }

void raise(Impl& machine, const Goal& goal, Cell formal) { raise_formal(machine, formal, goal.name, goal.arity); }

void succeed(Impl& machine, const Goal& goal) { machine.ip = goal.cont; }

// 知らせと debugging/0 は user_error に書く。mosac の実行ファイルでも同じ所に出る（計画の設計との違い 2）。
// user_error は番号 2。流れを通すので、後の ~N や '$stream_column'/2 が知らせの終わりの位置を見る。
void say_line(Impl& machine, const std::string& line) { write_internal::emit_to_stream(machine, 2, line + "\n"); }

void say(Impl& machine, std::string_view key, std::initializer_list<std::string_view> args = {}) {
  say_line(machine, message_text(machine, key, args));
}

// 組込は system、定義がある述語は定義したモジュールとそこでの名前、自モジュール（step == 0）の
// 未定義・abolished 明示 import は取り込み元と元の名前で持つ（M-8）。default_import 先（step > 0）は
// resolve_user と同じく実在する非廃止定義・組込だけを辿り、未定義 import や公開枠へ誤吸着させない。
// as の別名で取り込んだ述語も定義の名前で持つ（レビュー H-14）。
SpyKey key_for(const Impl& machine, std::uint32_t context, std::uint32_t name, std::uint16_t arity) {
  if (is_builtin_procedure(machine, name, arity)) {
    return SpyKey{machine.system_module, name, arity, std::nullopt};
  }
  std::uint32_t current = context;
  for (std::size_t step = 0; step <= machine.modules.size(); ++step) {
    if (const Predicate* own = find_pred(machine, PredKey{current, name, arity});
        own != nullptr && !own->abolished) {
      return SpyKey{own->module, own->name, arity, std::nullopt};
    }
    const Module* module = find_module(machine, current);
    if (module == nullptr) break;
    for (const Import& item : module->imports) {
      if (item.alias != name || item.arity != arity) continue;
      if (is_builtin_procedure(machine, item.name, arity)) {
        return SpyKey{machine.system_module, item.name, arity, std::nullopt};
      }
      const Predicate* target = find_pred(machine, PredKey{item.from, item.name, arity});
      if (step == 0 || (target != nullptr && !target->abolished)) {
        return SpyKey{item.from, item.name, arity, std::nullopt};
      }
      return SpyKey{context, name, arity, std::nullopt};
    }
    // 自モジュール定義として公開している未定義述語は、default_import の同名述語へ落とさない（M-8）。
    if (step == 0) {
      for (const Export& entry : module->exports) {
        if (entry.from == current && entry.from_name == name && entry.arity == arity) {
          return SpyKey{current, name, arity, std::nullopt};
        }
      }
    }
    if (module->default_import == current) break;
    current = module->default_import;
  }
  return SpyKey{context, name, arity, std::nullopt};
}

// 実行時の呼び出し先と一致する鍵を返す。実在する定義・組込があればそれを優先し、未定義時のみ key_for へ落とす。
SpyKey call_key(Impl& machine, std::uint32_t context, std::uint32_t name, std::uint16_t arity) {
  const auto [predicate, builtin] = resolve_pred(machine, context, name, arity);
  if (builtin) return SpyKey{machine.system_module, *builtin, arity, std::nullopt};
  if (predicate != nullptr) return SpyKey{predicate->module, predicate->name, arity, std::nullopt};
  return key_for(machine, context, name, arity);
}

std::string name_text(const Impl& machine, std::uint32_t name) {
  std::string text = spelling::same_code_text(machine.atoms.name(name));
  return spelling::bare_atom(text, machine.japanese_punct) ? text : spelling::quote_atom(text);
}

// 知らせと debugging/0 の字面。名前は writeq と同じく引用し、user から Name/Arity で引くと別の述語になる鍵には
// モジュールを付ける。spy(lists:foo/1) と spy(foo/1)、'a, b'/1 と区切りの「, 」が同じ字面にならないため
// （PR #4 の敵対的レビュー）。user から見える述語と組込は今までどおり Name/Arity だけになる。置いたときに定義が
// まだ見えなかった鍵（spy(append/3) の後の use_module(library(lists))）は、same_spy と同じく自分のモジュールから
// 今引き直した述語で比べる。置いたときの知らせと、後の debugging/0 と nospy/1 の字面を揃えるためである。
// 項 Name/Arity（要れば M:Name/Arity）を作って writeq と同じく書くので、演算子の名前も (=)/2 と括弧に入る。名前だけを
// 引用して / を足すと =/2 になり、知らせの字面を nospy/1 に貼り直すと構文エラーになった（PR #4 の 2 度目の敵対的レビュー）。
// 項は書いたら要らないので、作る前の大きさへヒープを戻す。組込の中では GC が動かないので、spy/1 のリストの鍵の数だけ
// 項が積もり、リストはヒープに収まるのに知らせの項だけで上限に当たった（敵対的レビュー、2026-11-19）。束縛はしない。
// 鍵が今指す述語に user から置いた名前で届けばその名前、届かなければ定義の名前で書き、user からその名前で届かなければ
// モジュールを付ける。比べるのはモジュールと名前の両方。前はモジュールだけを比べたので、user の p/1 が同じモジュールの
// 別の述語の別名なら m:p/1 を p/1 と書いて nospy(p/1) で外せず、置いた名前に引き直したモジュールを付けたので、後で
// 定義された別名の述語を無い m2:q/1 と書いた（レビュー R-M03）。
bool same_key(const SpyKey& left, const SpyKey& right) { return left.module == right.module && left.name == right.name; }

std::string indicator_text(Impl& machine, const SpyKey& key) {
  Heap& heap = machine.heap;
  const std::size_t mark = heap.size();
  const SpyKey now = key_for(machine, key.module, key.name, key.arity);
  const bool placed_name = same_key(key_for(machine, machine.user_module, key.name, key.arity), now);
  const std::uint32_t name = placed_name ? key.name : now.name;
  const std::array<Cell, 2> parts{heap.atom(name), heap.integer(key.arity)};
  Cell term = heap.structure(machine.atoms.intern("/"), parts);
  if (!placed_name && !same_key(key_for(machine, machine.user_module, now.name, key.arity), now)) {
    const std::array<Cell, 2> qualified{heap.atom(now.module), term};
    term = heap.structure(machine.atoms.intern(":"), qualified);
  }
  WriteOptions options;
  options.fullwidth = machine.japanese_punct;
  // 字面は nospy/1 などの引数に貼り直すので、引数の優先度 999 で書く。利用者が / や : を 999 より上の演算子にしても
  // 括弧が付き、構文エラーにならない（Muse のレビュー）。既定の表では字面は変わらない。
  options.operand_priority = 999;
  std::string text = write_term(heap, machine.operators, term, options, {});
  heap.truncate(mark);
  return text;
}

// 置いた鍵 placed が、今引き当てた鍵 key と同じ述語を指すか。置いた時にまだ定義が見えなかった鍵（spy(append/3) の
// 後の use_module(library(lists))）は文脈のモジュールのままなので、そのモジュールから今引き直して比べる（コントローラの
// 裁定 17）。leap の照合と、nospy/1 と - が外す鍵で同じ判定を使う。後で別名で取り込めば、引き直した鍵は定義の名前に
// なるので、名前でなく引き直した鍵の全体で比べる（レビュー H-14）。
bool same_spy(Impl& machine, const SpyKey& placed, const SpyKey& key) {
  if (placed.arity != key.arity) return false;
  if (placed.module == key.module && placed.name == key.name) return true;
  const SpyKey now = key_for(machine, placed.module, placed.name, placed.arity);
  return now.module == key.module && now.name == key.name;
}

// spy/1 と + が置く。置いてあっても知らせは同じ。知らせの行を返す。字面は鍵を足す前に作る。字面の項は利用者の
// ヒープに作るので、上限で抜けても、置いたのに知らせない形を残さない（Muse のレビュー）。remove_key も同じ。
std::string place_key(Impl& machine, const SpyKey& key) {
  const std::string text = indicator_text(machine, key);
  // spy(append/3)、use_module(library(lists))、spy(append/3) で同じ述語の鍵が二つ入らないよう、引き直して同じなら足さない。
  auto& spies = machine.debug.spies;
  const auto found =
      std::find_if(spies.begin(), spies.end(), [&](const SpyKey& placed) { return same_spy(machine, placed, key); });
  if (found == spies.end()) {
    static_cast<void>(set_spy(machine, key, true));
  } else if (found->module != key.module || found->name != key.name) {
    // 読み込み中の付け替えをその場で記録し、後続の module/2 再宣言で取り込み表が消えても親の失敗時に復元できるようにする。
    if (machine.load_snapshots != nullptr) {
      machine.debug.retargeted.push_back(RetargetedSpy{*found, key, true});
    }
    // 定義より前に置いた鍵は、今引き当てた鍵に替える。leap の照合（spied_name）は鍵の名前で絞るので、後で別名で取り込んだ
    // 鍵のままだと、定義の名前の呼び出しで止まらなかった（レビュー R-M04）。引き当てた鍵がもう表にあれば、前の鍵を
    // 消すだけにする。上書きすると同じ鍵が 2 つ並んだ。
    const bool present = std::any_of(spies.begin(), spies.end(), [&](const SpyKey& placed) {
      return placed.module == key.module && placed.name == key.name && placed.arity == key.arity;
    });
    if (present) spies.erase(found);
    else *found = key;
  }
  return message_text(machine, "debug_spy_set", {text});
}

// nospy/1 と - が外す。外したときだけ知らせの行を返す。
std::optional<std::string> remove_key(Impl& machine, const SpyKey& key) {
  const std::string text = indicator_text(machine, key);
  if (!set_spy(machine, key, false)) return std::nullopt;
  return message_text(machine, "debug_spy_removed", {text});
}

// 文脈のモジュールから見える Name/_ の鍵。表にある述語、as の別名の取り込み（レビュー H-14）と組込の arity を集め、
// 見えるものだけ残す。
std::vector<SpyKey> visible_keys(Impl& machine, const SpyTarget& target) {
  std::set<std::uint16_t> arities;
  for (const Predicate& predicate : machine.predicates) {
    if (!predicate.abolished && predicate.name == target.name) arities.insert(predicate.arity);
  }
  for (const Module& module : machine.modules) {
    for (const Import& item : module.imports) {
      if (item.alias == target.name) arities.insert(item.arity);
    }
  }
  for (const BuiltinPi& builtin : builtin_procedures()) {
    if (builtin.name == machine.atoms.name(target.name)) arities.insert(builtin.arity);
  }
  std::vector<SpyKey> keys;
  for (const std::uint16_t arity : arities) {
    const auto [found, builtin] = resolve_pred(machine, target.module, target.name, arity);
    if (builtin) keys.push_back(SpyKey{machine.system_module, *builtin, arity, std::nullopt});
    else if (found != nullptr && !found->abolished) keys.push_back(SpyKey{found->module, found->name, arity, std::nullopt});
  }
  return keys;
}

// Name/Arity の 2 つの項の検査。parse_indicator（database.cpp）と同じ誤りで、Formal を返す。
std::optional<Cell> arity_problem(Impl& machine, Cell name, Cell arity) {
  if (machine.heap.unbound(name) || machine.heap.unbound(arity)) return formal_instantiation(machine);
  if (name.tag() != Tag::Atom) return formal_type(machine, "atom", name);
  if (!is_integer_tag(arity.tag())) return formal_type(machine, "integer", arity);
  if (integer_negative(machine, arity)) return formal_domain(machine, "not_less_than_zero", arity);
  if (arity.tag() == Tag::Big || machine.heap.integer_value(arity) > kMaxArity) {
    return formal_representation(machine, "max_arity");
  }
  return std::nullopt;
}

// 1 つの Spec（リストの要素）。誤りを投げたら偽。
bool parse_item(Impl& machine, const Goal& goal, Cell cell, SpyTarget& target) {
  std::uint32_t module = goal.module;
  cell = machine.heap.deref(cell);
  if (machine.heap.unbound(cell)) return raise(machine, goal, formal_instantiation(machine)), false;
  if (const auto formal = strip_module(machine, cell, module)) return raise(machine, goal, *formal), false;
  cell = machine.heap.deref(cell);
  target.module = module;
  if (machine.heap.unbound(cell)) return raise(machine, goal, formal_instantiation(machine)), false;
  if (cell.tag() == Tag::Atom) {
    target.name = atom_of(cell);
    return true;
  }
  const bool shaped = cell.tag() == Tag::Str && machine.heap.functor_arity(cell) == 2 &&
                      machine.atoms.name(machine.heap.functor_atom(cell)) == "/";
  if (!shaped) return raise(machine, goal, formal_type(machine, "predicate_indicator", cell)), false;
  const Cell name = machine.heap.deref(machine.heap.arg(cell, 0));
  const Cell arity = machine.heap.deref(machine.heap.arg(cell, 1));
  if (const auto formal = arity_problem(machine, name, arity)) return raise(machine, goal, *formal), false;
  target.name = atom_of(name);
  target.arity = static_cast<std::uint16_t>(machine.heap.integer_value(arity));
  return true;
}

// spy/1 と nospy/1 の引数を、検査を済ませた Spec の並びにする。誤りを投げたら偽（何も変えていない）。
bool parse_specs(Impl& machine, const Goal& goal, std::vector<SpyTarget>& targets) {
  Cell arg = machine.heap.deref(goal.arg(machine, 0));
  std::uint32_t module = goal.module;
  if (machine.heap.unbound(arg)) return raise(machine, goal, formal_instantiation(machine)), false;
  if (const auto formal = strip_module(machine, arg, module)) return raise(machine, goal, *formal), false;
  arg = machine.heap.deref(arg);
  const bool empty = arg.tag() == Tag::Atom && machine.atoms.name(atom_of(arg)) == "[]";
  if (empty) return true;
  if (arg.tag() != Tag::Lis) {
    // 剥いだ後の文脈で読む。M:Spec の M を item 側にも伝えるため、Goal の module を差し替えた写しを使う。
    Goal inner = goal;
    inner.module = module;
    targets.emplace_back();
    return parse_item(machine, inner, arg, targets.back());
  }
  const WalkedList walked = walk_list(machine, arg);
  if (walked.shape == ListShape::Partial) return raise(machine, goal, formal_instantiation(machine)), false;
  if (walked.shape != ListShape::Proper) return raise(machine, goal, formal_type(machine, "list", arg)), false;
  Goal inner = goal;
  inner.module = module;
  for (const Cell item : walked.items) {
    targets.emplace_back();
    if (!parse_item(machine, inner, item, targets.back())) return false;
  }
  return true;
}

std::vector<SpyKey> expand(Impl& machine, const SpyTarget& target) {
  if (target.arity) return {key_for(machine, target.module, target.name, *target.arity)};
  return visible_keys(machine, target);
}

// ポートの無い述語には置かず、そう知らせる。1 つも置かなければデバッガは入れない（PR #4 の敵対的レビュー、既定 A）。
// デバッガは鍵を 1 つ置くたびにすぐ入れる。ループの後で入れると、後の鍵の字面でヒープの上限に当たったときに、置いて
// 知らせたのにデバッガは切れたままの形が残った（敵対的レビュー、2026-11-19）。
void run_spy(Impl& machine, const Goal& goal) {
  std::vector<SpyTarget> targets;
  if (!parse_specs(machine, goal, targets)) return;
  for (const SpyTarget& target : targets) {
    const auto keys = expand(machine, target);
    if (keys.empty()) say(machine, "debug_spy_none", {name_text(machine, target.name)});
    for (const SpyKey& key : keys) {
      if (!debug_has_ports(machine.atoms.name(key.name), key.arity)) {
        say(machine, "debug_spy_no_ports", {indicator_text(machine, key)});
        continue;
      }
      const std::string line = place_key(machine, key);
      machine.debug_on = true;
      say_line(machine, line);
    }
  }
  succeed(machine, goal);
}

// 置いた鍵のうち、文脈から今引き当てた鍵と同じ述語を指すもの（same_spy）。名前だけの Spec はその名前のどの
// 引数の数も見る。
std::vector<SpyKey> placed_keys(Impl& machine, const SpyTarget& target) {
  std::vector<SpyKey> keys;
  const auto placed = machine.debug.spies;
  // 鍵は定義の名前で持つので、別名の Spec（nospy(q/1)）は名前でなく、Spec を引き当てた鍵で比べる（レビュー H-14）。
  for (const SpyKey& key : placed) {
    if (target.arity && key.arity != *target.arity) continue;
    if (same_spy(machine, key, key_for(machine, target.module, target.name, key.arity))) keys.push_back(key);
  }
  return keys;
}

// 2 つの鍵が今同じ述語を指すか。定義より前に置いた t/1 と alias2_m:w/1 は、後で w/1 as t と取り込むと同じ述語に
// なる（レビュー RV-m06）。
bool same_target(Impl& machine, const SpyKey& left, const SpyKey& right) {
  if (left.arity != right.arity) return false;
  const SpyKey first = key_for(machine, left.module, left.name, left.arity);
  const SpyKey second = key_for(machine, right.module, right.name, right.arity);
  return first.module == second.module && first.name == second.name;
}

// 外した鍵ごとの知らせ。同じ述語を指す鍵がいくつあっても、先に置いた鍵の字面で 1 行だけ書く。前は 1 つの述語に
// 2 行出した（レビュー RV-m06）。
std::vector<std::string> remove_keys(Impl& machine, const SpyTarget& target) {
  std::vector<std::string> lines;
  std::vector<SpyKey> told;
  for (const SpyKey& key : placed_keys(machine, target)) {
    const auto line = remove_key(machine, key);
    if (!line) continue;
    const bool again =
        std::any_of(told.begin(), told.end(), [&](const SpyKey& seen) { return same_target(machine, seen, key); });
    told.push_back(key);
    if (!again) lines.push_back(*line);
  }
  return lines;
}

void run_nospy(Impl& machine, const Goal& goal) {
  std::vector<SpyTarget> targets;
  if (!parse_specs(machine, goal, targets)) return;
  for (const SpyTarget& target : targets) {
    for (const std::string& line : remove_keys(machine, target)) say_line(machine, line);
  }
  succeed(machine, goal);
}

std::optional<std::size_t> port_index(std::string_view text) {
  for (std::size_t index = 0; index < kPortNames.size(); ++index) {
    if (kPortNames[index] == text) return index;
  }
  return std::nullopt;
}

std::uint8_t port_bit(std::size_t index) { return static_cast<std::uint8_t>(1U << index); }

// leash の 1 項目を mask に当てる。Formal を返したら誤り。
std::optional<Cell> apply_leash_item(Impl& machine, Cell item, std::uint8_t& mask) {
  item = machine.heap.deref(item);
  if (machine.heap.unbound(item)) return formal_instantiation(machine);
  if (item.tag() == Tag::Atom) {
    const auto text = machine.atoms.name(atom_of(item));
    if (text == "all") mask = kAllPorts;
    else if (text == "none") mask = 0;
    else if (const auto index = port_index(text)) mask = static_cast<std::uint8_t>(mask | port_bit(*index));
    else return formal_domain(machine, "port", item);
    return std::nullopt;
  }
  const bool signed_port = item.tag() == Tag::Str && machine.heap.functor_arity(item) == 1 &&
                           (machine.atoms.name(machine.heap.functor_atom(item)) == "+" ||
                            machine.atoms.name(machine.heap.functor_atom(item)) == "-");
  if (!signed_port) return formal_type(machine, "atom", item);
  const bool add = machine.atoms.name(machine.heap.functor_atom(item)) == "+";
  const Cell port = machine.heap.deref(machine.heap.arg(item, 0));
  if (machine.heap.unbound(port)) return formal_instantiation(machine);
  if (port.tag() != Tag::Atom) return formal_type(machine, "atom", port);
  const auto index = port_index(machine.atoms.name(atom_of(port)));
  if (!index) return formal_domain(machine, "port", port);
  mask = add ? static_cast<std::uint8_t>(mask | port_bit(*index)) : static_cast<std::uint8_t>(mask & ~port_bit(*index));
  return std::nullopt;
}

// 要素を左から順に当てる。誤りがあれば leashed は変えない。
void run_leash(Impl& machine, const Goal& goal) {
  const Cell arg = machine.heap.deref(goal.arg(machine, 0));
  std::vector<Cell> items{arg};
  if (arg.tag() == Tag::Lis) {
    const WalkedList walked = walk_list(machine, arg);
    if (walked.shape == ListShape::Partial) return raise(machine, goal, formal_instantiation(machine));
    if (walked.shape != ListShape::Proper) return raise(machine, goal, formal_type(machine, "list", arg));
    items = walked.items;
  } else if (arg.tag() == Tag::Atom && machine.atoms.name(atom_of(arg)) == "[]") {
    items.clear();
  }
  std::uint8_t mask = machine.debug.leashed;
  for (const Cell item : items) {
    if (const auto formal = apply_leash_item(machine, item, mask)) return raise(machine, goal, *formal);
  }
  machine.debug.leashed = mask;
  succeed(machine, goal);
}

std::string_view mode_name(DebugMode mode) {
  if (mode == DebugMode::Creep) return "creep";
  return mode == DebugMode::Skip ? "skip" : "leap";
}

// 同じ述語を指す鍵は、先に置いた鍵だけを書く（レビュー RV-m06）。
std::string join_spies(Impl& machine) {
  std::string text;
  const auto& spies = machine.debug.spies;
  for (auto it = spies.begin(); it != spies.end(); ++it) {
    if (std::any_of(spies.begin(), it, [&](const SpyKey& before) { return same_target(machine, before, *it); })) continue;
    if (!text.empty()) text += ", ";
    text += indicator_text(machine, *it);
  }
  return text;
}

std::string join_ports(std::uint8_t mask) {
  std::string text;
  for (std::size_t index = 0; index < kPortNames.size(); ++index) {
    if ((mask & port_bit(index)) == 0) continue;
    if (!text.empty()) text += ' ';
    text += kPortNames[index];
  }
  return text;
}

void run_debugging(Impl& machine, const Goal& goal) {
  const std::string none = message_text(machine, "debug_status_none");
  if (machine.debug_on) say(machine, "debug_status_on", {mode_name(machine.debug.mode)});
  else say(machine, "debug_status_off");
  const std::string spies = join_spies(machine);
  const std::string ports = join_ports(machine.debug.leashed);
  say(machine, "debug_status_spies", {spies.empty() ? std::string_view{none} : std::string_view{spies}});
  say(machine, "debug_status_leash", {ports.empty() ? std::string_view{none} : std::string_view{ports}});
  succeed(machine, goal);
}

}  // namespace

void set_debug(Impl& machine, bool on, DebugMode mode) {
  machine.debug_on = on;
  machine.debug.mode = mode;
}

bool spied(const Impl& machine, std::uint32_t module, std::uint32_t name, std::uint16_t arity) {
  return std::any_of(machine.debug.spies.begin(), machine.debug.spies.end(), [&](const SpyKey& key) {
    return key.module == module && key.name == name && key.arity == arity;
  });
}

// 文脈から既定の取り込み元をたどる道（resolve_pred と同じ）に、name/arity を別の名前の述語の別名として取り込んだ
// モジュールがあるか。自分の定義が別名を隠す場合も真を返す。spied_call が正しく引き当てるので、多めに通してよい。
bool alias_call(const Impl& machine, std::uint32_t context, std::uint32_t name, std::uint16_t arity) {
  std::uint32_t current = context;
  for (std::size_t step = 0; step <= machine.modules.size(); ++step) {
    const Module* module = find_module(machine, current);
    if (module == nullptr) return false;
    // 別名の無いモジュールの表はなめない（Module::aliased）。なめずに先へ進むと多めに通すだけである。
    if (module->aliased) {
      for (const Import& item : module->imports) {
        if (item.alias == name && item.arity == arity) return item.name != name;
      }
    }
    if (module->default_import == current) return false;
    current = module->default_import;
  }
  return false;
}

// 呼び出しの鍵は spy/1 と同じ key_for で作る。置いた時と呼んだ時で引き当てがずれないように 1 つの関数にしてある。
// 定義の前に置いたスパイポイントも、同じモジュールに定義されるか、後で取り込めば合う（same_spy）。名前と引数の数が
// 合う鍵が無ければ述語を引き当てずに返す。leap は見せるゴールのたびにここを通る（ADR 0028 の 1.2 倍）。鍵は定義の
// 名前なので、別名で呼ぶ述語は名前が合わない。そのときだけ文脈の取り込みの別名を見る（レビュー H-14）。
// 定義より前に置いた鍵が後で w/1 as t と取り込まれると、置いた t/1 の鍵は alias2_m:w(X) の呼び出しと名前が合わない。
// 取り込みのときに引き直した定義の名前（SpyKey::via）でも見る。前は spy/1 を呼び直さない限り止まらなかった（レビュー
// RV-I04）。呼び出しごとに引き直すと、leap は同じ引数の数の呼び出しのたびに述語を引き、ADR 0028 の 1.2 倍を越えた。
bool spied_name(const Impl& machine, std::uint32_t context, std::uint32_t name, std::uint16_t arity) {
  const auto& spies = machine.debug.spies;
  if (spies.empty()) return false;
  const bool named = std::any_of(spies.begin(), spies.end(), [&](const SpyKey& key) {
    return key.arity == arity && (key.name == name || key.via == name);
  });
  return named || alias_call(machine, context, name, arity);
}

void respell_spies(Impl& machine) {
  // 失敗した読み込みで消えた新規モジュールのスパイポイントを残すと、nospy/1 が existence_error(module, M) で
  // 外せなくなる。既存モジュール（user/system を含む）のスパイポイントは iso-notes のとおり残す。
  std::erase_if(machine.debug.spies, [&](const SpyKey& placed) {
    return placed.module != machine.user_module && placed.module != machine.system_module &&
           find_module(machine, placed.module) == nullptr;
  });
  for (SpyKey& placed : machine.debug.spies) {
    const SpyKey now = key_for(machine, placed.module, placed.name, placed.arity);
    placed.via = now.name == placed.name ? std::nullopt : std::optional<std::uint32_t>{now.name};
  }
}

namespace {

// resolve_user と同じく abolished 墓標を未存在として扱い、key_for で書き換え先 spy と照合する（H-5, M-8）。
bool resolves_to_target(const Impl& machine, const SpyKey& old, const SpyKey& target) {
  if (old.arity != target.arity) return false;
  if (old.module == target.module && old.name == target.name) return true;
  const SpyKey now = key_for(machine, old.module, old.name, old.arity);
  return now.module == target.module && now.name == target.name;
}

// 明示 nospy で付け替え先の鍵が外されたら、連鎖した付け替え履歴も論理削除し、後の失敗ロードで元鍵を復活させない。
void cancel_retargeted(Impl& machine, const SpyKey& removed) {
  if (machine.debug.retargeted.empty()) return;
  std::vector<SpyKey> dead{removed};
  const auto matches = [](const SpyKey& left, const SpyKey& right) {
    return left.module == right.module && left.name == right.name && left.arity == right.arity;
  };
  for (auto it = machine.debug.retargeted.rbegin(); it != machine.debug.retargeted.rend(); ++it) {
    if (!it->active) continue;
    if (std::any_of(dead.begin(), dead.end(), [&](const SpyKey& key) { return matches(it->target, key); })) {
      it->active = false;
      dead.push_back(it->old);
    }
  }
}

}  // namespace

void restore_retargeted_spies(Impl& machine, std::size_t base) {
  auto& retargeted = machine.debug.retargeted;
  const auto alive = [&](std::uint32_t mod) {
    return mod == machine.user_module || mod == machine.system_module || find_module(machine, mod) != nullptr;
  };
  for (std::size_t i = retargeted.size(); i > base; --i) {
    const RetargetedSpy& item = retargeted[i - 1];
    if (!item.active || !alive(item.old.module)) continue;
    const bool still_covered = alive(item.target.module) &&
                               spied(machine, item.target.module, item.target.name, item.target.arity) &&
                               resolves_to_target(machine, item.old, item.target);
    if (!still_covered && !spied(machine, item.old.module, item.old.name, item.old.arity)) {
      machine.debug.spies.push_back(item.old);
    }
  }
  if (retargeted.size() > base) retargeted.resize(base);
}

bool spied_call(Impl& machine, std::uint32_t context, std::uint32_t name, std::uint16_t arity) {
  if (!spied_name(machine, context, name, arity)) return false;
  const auto& spies = machine.debug.spies;
  const SpyKey key = call_key(machine, context, name, arity);
  if (spied(machine, key.module, key.name, key.arity)) return true;
  return std::any_of(spies.begin(), spies.end(), [&](const SpyKey& placed) { return same_spy(machine, placed, key); });
}

std::string spy_command(Impl& machine, std::uint32_t context, std::uint32_t name, std::uint16_t arity, bool on) {
  const SpyKey key = call_key(machine, context, name, arity);
  if (on) {
    if (!debug_has_ports(machine.atoms.name(key.name), arity)) {
      return message_text(machine, "debug_spy_no_ports", {indicator_text(machine, key)}) + "\n";
    }
    machine.debug_on = true;
    return place_key(machine, key) + "\n";
  }
  std::string text;
  for (const std::string& line : remove_keys(machine, SpyTarget{key.module, key.name, key.arity})) text += line + "\n";
  return text;
}

bool set_spy(Impl& machine, const SpyKey& key, bool on) {
  auto& spies = machine.debug.spies;
  const auto same = [&](const SpyKey& other) {
    return other.module == key.module && other.name == key.name && other.arity == key.arity;
  };
  const auto found = std::find_if(spies.begin(), spies.end(), same);
  if (on) {
    if (found != spies.end()) return false;
    spies.push_back(key);
    return true;
  }
  if (found == spies.end()) return false;
  spies.erase(found);
  cancel_retargeted(machine, key);
  return true;
}

bool run_debugger(Impl& machine, const Goal& goal) {
  const auto name = machine.atoms.name(goal.name);
  if (goal.arity == 0) {
    if (name == "trace") set_debug(machine, true, DebugMode::Creep);
    else if (name == "notrace") set_debug(machine, machine.debug_on, DebugMode::Leap);
    else if (name == "debug") set_debug(machine, true, DebugMode::Leap);
    else if (name == "nodebug") set_debug(machine, false, DebugMode::Leap);
    else if (name == "nospyall") {
      machine.debug.spies.clear();
      for (RetargetedSpy& item : machine.debug.retargeted) item.active = false;
    } else if (name == "debugging") return run_debugging(machine, goal), true;
    else return false;
    succeed(machine, goal);
    return true;
  }
  if (goal.arity != 1) return false;
  if (name == "spy") run_spy(machine, goal);
  else if (name == "nospy") run_nospy(machine, goal);
  else if (name == "leash") run_leash(machine, goal);
  else return false;
  return true;
}

}  // namespace mosa
