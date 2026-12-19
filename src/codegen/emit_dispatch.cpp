// ADR 0009 改訂、ADR 0032。生成コードの判別引数（key_arg）による節の振り分け（状態 0）を出す。
// meta_predicate 修飾対象外のうち、第 1 引数なら少なくとも 1 節、第 2 引数以降なら全節が非変数の頭鍵を持つ最初の引数位置
// key_arg を選び、1 パス O(C) で全節・鍵なし節・キー別バケット（初出順）を集める。ユニークキー数 < 8 は直列 if、>= 8 は
// UnitState::dispatches のオープンアドレス表を使う。key_arg == 0 はキー固有節と鍵なし節を 2 本の span で遅延マージし、
// key_arg >= 1（鍵なし節なし）は 0 候補のときだけ即失敗して、それ以外はインタプリタと同じ全節を候補にする（ADR 0032 改訂）。

#include "emit_state.hpp"

#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mosa::codegen {
namespace {

struct KeyBucket {
  IndexKey key;
  std::vector<std::uint32_t> clauses;
};

// key_selects（index.cpp）の鍵の等しさと同じ判定を、判別引数のセル key_cell に対して書く。
std::string key_test(UnitTables& tables, const IndexKey& key) {
  const auto atom = [&] {
    return "r.atoms[" + std::to_string(tables.atom(static_cast<std::uint32_t>(key.value))) + "]";
  };
  switch (key.kind) {
    case KeyKind::Atom: return "key_cell.raw() == rt::atom_cell(" + atom() + ").raw()";
    case KeyKind::Int: {
      const auto value = std::bit_cast<std::int64_t>(key.value);
      if (is_small_int(value)) return "key_cell.raw() == rt::small_int(" + int_literal(value) + ").raw()";
      return "key_cell.tag() == Tag::IntBox && *rt::cell_words(key_cell) == std::uint64_t{" + hex64(key.value) + "}";
    }
    // Big の鍵は値でなく big_key の指紋（ADR 0025）。key_selects と同じく鍵の違う節を飛ばすだけで、合うかは頭部が決める。
    case KeyKind::Big:
      return "key_cell.tag() == Tag::Big && key_big_key == std::uint64_t{" + hex64(key.value) + "}";
    case KeyKind::Float:
      return "key_cell.tag() == Tag::Float && same_float(key_cell, " + float_literal(std::bit_cast<double>(key.value)) + ")";
    case KeyKind::List: return "key_cell.tag() == Tag::Lis";
    case KeyKind::Fun:
      return "key_cell.tag() == Tag::Str && rt::functor_word(key_cell) == mosa::pack_functor(" + atom() + ", " +
             std::to_string(key.arity) + ")";
    case KeyKind::Any:
    case KeyKind::None:
    case KeyKind::Var:
      assert(false);
      std::abort();
  }
  std::abort();
}

std::string states_array(std::string_view name, const std::vector<std::uint32_t>& clauses) {
  std::string items;
  for (const std::uint32_t clause : clauses) items += (items.empty() ? "" : ", ") + state_text(clause, 0);
  return "  static constexpr std::array<std::uint32_t, " + std::to_string(clauses.size()) + "> " + std::string{name} +
         "{" + items + "};\n";
}

// 1 パス O(C) で判別引数 key_arg に対する全節・鍵なし節・キー別バケット（初出順）を組む。
void collect_buckets(const ClauseList& clauses, std::uint16_t key_arg, std::vector<std::uint32_t>& all,
                     std::vector<std::uint32_t>& other, std::vector<KeyBucket>& buckets) {
  std::unordered_map<IndexKey, std::size_t, IndexKeyHash> bucket_of;
  for (std::size_t index = 0; index < clauses.size(); ++index) {
    const std::uint32_t clause_num = static_cast<std::uint32_t>(index + 1);
    all.push_back(clause_num);
    const std::optional<IndexKey> key = clause_arg_key(clauses[index], key_arg);
    if (!key) {
      other.push_back(clause_num);
      continue;
    }
    const auto [it, inserted] = bucket_of.emplace(*key, buckets.size());
    if (inserted) {
      buckets.push_back(KeyBucket{*key, {clause_num}});
    } else {
      buckets[it->second].clauses.push_back(clause_num);
    }
  }
}

std::string spec_literal(UnitTables& tables, const IndexKey& key, std::size_t offset, std::size_t count) {
  const std::string span = "{kKeyStates.data() + " + std::to_string(offset) + ", " + std::to_string(count) + "}";
  const auto slot = [&] { return std::to_string(tables.atom(static_cast<std::uint32_t>(key.value))); };
  switch (key.kind) {
    case KeyKind::Atom: return "rt::DispatchSpec{rt::DispatchKind::Atom, 0, " + slot() + ", 0, " + span + "}";
    case KeyKind::Int:
      return "rt::DispatchSpec{rt::DispatchKind::Int, 0, 0, std::uint64_t{" + hex64(key.value) + "}, " + span + "}";
    case KeyKind::Big:
      return "rt::DispatchSpec{rt::DispatchKind::Big, 0, 0, std::uint64_t{" + hex64(key.value) + "}, " + span + "}";
    case KeyKind::Float:
      return "rt::DispatchSpec{rt::DispatchKind::Float, 0, 0, std::uint64_t{" + hex64(key.value) + "}, " + span + "}";
    case KeyKind::List: return "rt::DispatchSpec{rt::DispatchKind::List, 0, 0, 0, " + span + "}";
    case KeyKind::Fun:
      return "rt::DispatchSpec{rt::DispatchKind::Fun, " + std::to_string(key.arity) + ", " + slot() + ", 0, " + span +
             "}";
    case KeyKind::Any:
    case KeyKind::None:
    case KeyKind::Var:
      assert(false);
      std::abort();
  }
  std::abort();
}

// 8 キー以上の述語向けに、連結状態列 kKeyStates と DispatchSpec 配列を tables.dispatches に登録して添字を返す。
std::size_t register_dispatch(UnitTables& tables, const std::vector<KeyBucket>& buckets) {
  std::string states;
  std::string specs;
  std::size_t offset = 0;
  for (const KeyBucket& bucket : buckets) {
    for (const std::uint32_t clause : bucket.clauses) {
      states += (states.empty() ? "" : ", ") + state_text(clause, 0);
    }
    specs += (specs.empty() ? "    " : ",\n    ") + spec_literal(tables, bucket.key, offset, bucket.clauses.size());
    offset += bucket.clauses.size();
  }
  const std::string entry = "static constexpr std::array<std::uint32_t, " + std::to_string(offset) + "> kKeyStates{\n    " +
                            states + "};\nconstexpr std::array<rt::DispatchSpec, " +
                            std::to_string(buckets.size()) + "> kSpecs{\n" + specs + "\n};\n";
  tables.dispatches.push_back(entry);
  return tables.dispatches.size() - 1;
}

std::string small_dispatch_body(UnitTables& tables, std::uint16_t key_arg, const std::vector<KeyBucket>& buckets,
                                std::string_view call, std::string_view other_arg, bool has_other) {
  std::string arrays;
  std::string tests;
  bool big_leader = false;
  for (std::size_t index = 0; index < buckets.size(); ++index) {
    const KeyBucket& bucket = buckets[index];
    const std::string name = "kKey" + std::to_string(index);
    arrays += states_array(name, bucket.clauses);
    tests += "  if (" + key_test(tables, bucket.key) + ") return " + std::string{call} + name + ", " +
             std::string{other_arg} + ");\n";
    big_leader = big_leader || bucket.key.kind == KeyKind::Big;
  }
  std::string out = arrays + "  const Cell key_cell = rt::deref(rt::arg(r, frame, " + std::to_string(key_arg) + "));\n";
  out += "  if (rt::unbound(key_cell)) return " + std::string{call} + "kAll);\n";
  // Big の鍵の枝が無い述語に書くと、使わない変数の警告になる。
  if (big_leader) out += "  const std::uint64_t key_big_key = key_cell.tag() == Tag::Big ? rt::big_key_of(key_cell) : 0;\n";
  out += tests;
  return out + (has_other ? "  return " + std::string{call} + "kOther);\n}\n\n" : "  return rt::fail(m);\n}\n\n");
}

std::string table_dispatch_body(UnitTables& tables, std::uint16_t key_arg, const std::vector<KeyBucket>& buckets,
                                std::string_view call, std::string_view other_arg) {
  const std::size_t index = register_dispatch(tables, buckets);
  std::string out = "  const Cell key_cell = rt::deref(rt::arg(r, frame, " + std::to_string(key_arg) + "));\n";
  out += "  if (rt::unbound(key_cell)) return " + std::string{call} + "kAll);\n";
  out += "  return " + std::string{call} + "rt::lookup_dispatch(m, r, " + std::to_string(index) + ", key_cell), " +
         std::string{other_arg} + ");\n}\n\n";
  return out;
}

// key_arg >= 1 で鍵なし節が無いとき。インタプリタは第 1 引数でしか節を絞らないので、鍵で候補を減らすと選択点の
// 有無（決定的に終わるか）が変わり、setup_call_cleanup/3 の後始末の時点がずれる。鍵の合う節があれば全節を、
// どれにも合わなければ選択点を積まずに失敗する（ADR 0032 改訂、所有者の決定 A）。
std::string guard_dispatch_body(UnitTables& tables, std::uint16_t key_arg, const std::vector<KeyBucket>& buckets,
                                std::string_view call) {
  const std::string all = "return " + std::string{call} + "kAll);\n";
  std::string out = "  const Cell key_cell = rt::deref(rt::arg(r, frame, " + std::to_string(key_arg) + "));\n";
  out += "  if (rt::unbound(key_cell)) " + all;
  if (buckets.size() >= kDispatchTableMinKeys) {
    const std::size_t index = register_dispatch(tables, buckets);
    out += "  if (rt::lookup_dispatch(m, r, " + std::to_string(index) + ", key_cell).empty()) return rt::fail(m);\n";
    return out + "  " + all + "}\n\n";
  }
  std::string tests;
  bool big_leader = false;
  for (const KeyBucket& bucket : buckets) {
    tests += "  if (" + key_test(tables, bucket.key) + ") " + all;
    big_leader = big_leader || bucket.key.kind == KeyKind::Big;
  }
  if (big_leader) out += "  const std::uint64_t key_big_key = key_cell.tag() == Tag::Big ? rt::big_key_of(key_cell) : 0;\n";
  return out + tests + "  return rt::fail(m);\n}\n\n";
}

}  // namespace

// 状態 0。判別引数が未束縛なら全部の節。key_arg == 0 で束縛済みなら鍵の合う節と鍵の無い節（key_selects と同じ規則）、
// key_arg >= 1（select_dispatch_arg により鍵なし節なし）なら鍵が合うときだけ全節、合わなければ即失敗（ADR 0032 改訂）。
std::string dispatch_text(UnitTables& tables, const Predicate& predicate, const std::string& proc,
                          bool has_tail_loop) {
  const auto& clauses = predicate.clauses;
  const std::optional<std::uint16_t> key_arg = select_dispatch_arg(predicate);
  std::vector<std::uint32_t> all;
  std::vector<std::uint32_t> other;
  std::vector<KeyBucket> buckets;
  if (key_arg) {
    collect_buckets(clauses, *key_arg, all, other, buckets);
  } else {
    for (std::size_t index = 0; index < clauses.size(); ++index) {
      all.push_back(static_cast<std::uint32_t>(index + 1));
    }
  }
  const std::string run = has_tail_loop ? proc + "_step" : proc;
  const std::string call = "first_of(m, r, frame, &" + proc + ", &" + run + ", ";
  std::string out = "void " + proc + "_call(Machine::Impl& m, rt::Regs& r, std::uint64_t frame) {\n";
  out += states_array("kAll", all);
  if (!key_arg || buckets.empty()) {
    return out + "  return " + call + "kAll);\n}\n\n";
  }
  const bool has_other = !other.empty();
  if (*key_arg != 0) {
    assert(!has_other);
    return out + guard_dispatch_body(tables, *key_arg, buckets, call);
  }
  if (has_other) out += states_array("kOther", other);
  const std::string_view other_arg = has_other ? "kOther" : "{}";
  if (buckets.size() < kDispatchTableMinKeys) {
    return out + small_dispatch_body(tables, *key_arg, buckets, call, other_arg, has_other);
  }
  return out + table_dispatch_body(tables, *key_arg, buckets, call, other_arg);
}

}  // namespace mosa::codegen
