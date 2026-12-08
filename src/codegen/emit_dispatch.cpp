// ADR 0009 改訂。生成コードの第1引数による節の振り分け（状態 0）を出す。
// 1 パス O(C) で全節・鍵なし節・キー別バケット（初出順）を集め、ユニークキー数 < 8 は直列 if、>= 8 は
// UnitState::dispatches のオープンアドレス表を使う。どちらもキー固有節と鍵なし節を 2 本の span で遅延マージする。

#include "emit_state.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mosa::codegen {
namespace {

struct KeyBucket {
  IndexKey key;
  std::size_t first_clause = 0;
  std::vector<std::uint32_t> clauses;
};

// key_selects（index.cpp）の鍵の等しさと同じ判定を、第1引数のセル first に対して書く。
std::string key_test(UnitTables& tables, const Clause& clause) {
  const auto atom = [&] { return "r.atoms[" + std::to_string(tables.atom(clause.key_atom)) + "]"; };
  switch (clause.key) {
    case KeyKind::Atom: return "first.raw() == rt::atom_cell(" + atom() + ").raw()";
    case KeyKind::Int:
      if (is_small_int(clause.key_int)) return "first.raw() == rt::small_int(" + int_literal(clause.key_int) + ").raw()";
      return "first.tag() == Tag::IntBox && *rt::cell_words(first) == std::uint64_t{" +
             hex64(std::bit_cast<std::uint64_t>(clause.key_int)) + "}";
    // Big の鍵は値でなく big_key の指紋（ADR 0025）。key_selects と同じく鍵の違う節を飛ばすだけで、合うかは頭部が決める。
    case KeyKind::Big:
      return "first.tag() == Tag::Big && first_big_key == std::uint64_t{" +
             hex64(std::bit_cast<std::uint64_t>(clause.key_int)) + "}";
    case KeyKind::Float: return "first.tag() == Tag::Float && same_float(first, " + float_literal(clause.key_float) + ")";
    case KeyKind::List: return "first.tag() == Tag::Lis";
    default:
      return "first.tag() == Tag::Str && rt::functor_word(first) == mosa::pack_functor(" + atom() + ", " +
             std::to_string(clause.key_arity) + ")";
  }
}

std::string states_array(std::string_view name, const std::vector<std::uint32_t>& clauses) {
  std::string items;
  for (const std::uint32_t clause : clauses) items += (items.empty() ? "" : ", ") + state_text(clause, 0);
  return "  static constexpr std::array<std::uint32_t, " + std::to_string(clauses.size()) + "> " + std::string{name} +
         "{" + items + "};\n";
}

// 1 パス O(C) で全節・鍵なし節・キー別バケット（初出順）を組む。
void collect_buckets(const ClauseList& clauses, std::vector<std::uint32_t>& all, std::vector<std::uint32_t>& other,
                     std::vector<KeyBucket>& buckets) {
  std::unordered_map<IndexKey, std::size_t, IndexKeyHash> bucket_of;
  for (std::size_t index = 0; index < clauses.size(); ++index) {
    const std::uint32_t clause_num = static_cast<std::uint32_t>(index + 1);
    all.push_back(clause_num);
    const std::optional<IndexKey> key = clause_key(clauses[index]);
    if (!key) {
      other.push_back(clause_num);
      continue;
    }
    const auto [it, inserted] = bucket_of.emplace(*key, buckets.size());
    if (inserted) {
      buckets.push_back(KeyBucket{*key, index, {clause_num}});
    } else {
      buckets[it->second].clauses.push_back(clause_num);
    }
  }
}

std::string spec_literal(UnitTables& tables, const IndexKey& key, const Clause& clause, std::size_t offset,
                         std::size_t count) {
  const std::string span = "{kKeyStates.data() + " + std::to_string(offset) + ", " + std::to_string(count) + "}";
  const auto slot = [&] { return std::to_string(tables.atom(clause.key_atom)); };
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
      return "rt::DispatchSpec{rt::DispatchKind::Fun, " + std::to_string(clause.key_arity) + ", " + slot() + ", 0, " +
             span + "}";
    default: return "rt::DispatchSpec{rt::DispatchKind::List, 0, 0, 0, " + span + "}";
  }
}

// 8 キー以上の述語向けに、連結状態列 kKeyStates と DispatchSpec 配列を tables.dispatches に登録して添字を返す。
std::size_t register_dispatch(UnitTables& tables, const std::vector<KeyBucket>& buckets, const ClauseList& clauses) {
  std::string states;
  std::string specs;
  std::size_t offset = 0;
  for (const KeyBucket& bucket : buckets) {
    for (const std::uint32_t clause : bucket.clauses) {
      states += (states.empty() ? "" : ", ") + state_text(clause, 0);
    }
    specs += (specs.empty() ? "    " : ",\n    ") +
             spec_literal(tables, bucket.key, clauses[bucket.first_clause], offset, bucket.clauses.size());
    offset += bucket.clauses.size();
  }
  const std::string entry = "static constexpr std::array<std::uint32_t, " + std::to_string(offset) + "> kKeyStates{\n    " +
                            states + "};\nconstexpr std::array<rt::DispatchSpec, " +
                            std::to_string(buckets.size()) + "> kSpecs{\n" + specs + "\n};\n";
  tables.dispatches.push_back(entry);
  return tables.dispatches.size() - 1;
}

std::string small_dispatch_body(UnitTables& tables, const ClauseList& clauses, const std::vector<KeyBucket>& buckets,
                                std::string_view call, std::string_view other_arg, bool has_other) {
  std::string arrays;
  std::string tests;
  bool big_leader = false;
  for (std::size_t index = 0; index < buckets.size(); ++index) {
    const KeyBucket& bucket = buckets[index];
    const std::string name = "kKey" + std::to_string(index);
    arrays += states_array(name, bucket.clauses);
    tests += "  if (" + key_test(tables, clauses[bucket.first_clause]) + ") return " + std::string{call} + name +
             ", " + std::string{other_arg} + ");\n";
    big_leader = big_leader || bucket.key.kind == KeyKind::Big;
  }
  std::string out = arrays + "  const Cell first = rt::deref(rt::arg(r, frame, 0));\n";
  out += "  if (rt::unbound(first)) return " + std::string{call} + "kAll);\n";
  // Big の鍵の枝が無い述語に書くと、使わない変数の警告になる。
  if (big_leader) out += "  const std::uint64_t first_big_key = first.tag() == Tag::Big ? rt::big_key_of(first) : 0;\n";
  out += tests;
  return out + (has_other ? "  return " + std::string{call} + "kOther);\n}\n\n" : "  return rt::fail(m);\n}\n\n");
}

std::string table_dispatch_body(UnitTables& tables, const ClauseList& clauses, const std::vector<KeyBucket>& buckets,
                                std::string_view call, std::string_view other_arg) {
  const std::size_t index = register_dispatch(tables, buckets, clauses);
  std::string out = "  const Cell first = rt::deref(rt::arg(r, frame, 0));\n";
  out += "  if (rt::unbound(first)) return " + std::string{call} + "kAll);\n";
  out += "  return " + std::string{call} + "rt::lookup_dispatch(m, r, " + std::to_string(index) + ", first), " +
         std::string{other_arg} + ");\n}\n\n";
  return out;
}

}  // namespace

// 状態 0。第1引数が未束縛なら全部の節、束縛済みなら鍵の合う節と鍵の無い節（enter_user と key_selects と同じ）。
std::string dispatch_text(UnitTables& tables, const Predicate& predicate, const std::string& proc,
                          bool has_tail_loop) {
  const auto& clauses = predicate.clauses;
  std::vector<std::uint32_t> all;
  std::vector<std::uint32_t> other;
  std::vector<KeyBucket> buckets;
  collect_buckets(clauses, all, other, buckets);
  const std::string run = has_tail_loop ? proc + "_step" : proc;
  const std::string call = "first_of(m, r, frame, &" + proc + ", &" + run + ", ";
  std::string out = "void " + proc + "_call(Machine::Impl& m, rt::Regs& r, std::uint64_t frame) {\n";
  out += states_array("kAll", all);
  if (predicate.arity == 0 || wraps_first(predicate) || buckets.empty()) {
    return out + "  return " + call + "kAll);\n}\n\n";
  }
  const bool has_other = !other.empty();
  if (has_other) out += states_array("kOther", other);
  const std::string_view other_arg = has_other ? "kOther" : "{}";
  if (buckets.size() < kDispatchTableMinKeys) {
    return out + small_dispatch_body(tables, clauses, buckets, call, other_arg, has_other);
  }
  return out + table_dispatch_body(tables, clauses, buckets, call, other_arg);
}

}  // namespace mosa::codegen
