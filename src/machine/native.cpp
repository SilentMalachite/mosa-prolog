// ADR 0009。翻訳単位の登録、節の指紋、静的述語への生成関数の付け外し、生成コードが呼ぶ束縛と呼び出し。
// 選択点と継続枠（Pick::Native、Ctrl::Native）は native_redo.cpp に置く。

#include "internal.hpp"

#include "../core/fnv.hpp"

#include "mosa/bigint.hpp"
#include "mosa/goal_word.hpp"
#include "mosa/heap_option.hpp"
#include "mosa/path_text.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace mosa {
namespace {

// 64 ビットの FNV-1a（core/fnv.hpp）。翻訳器と読み込み器が別のプロセスで同じ値を出すよう、語は下位のバイトから入れる。
struct Fnv {
  std::uint64_t value = kFnvBasis;

  void byte(std::uint8_t data) { value = fnv1a_byte(value, data); }
  void word(std::uint64_t data) {
    for (unsigned shift = 0; shift < 64; shift += 8) byte(static_cast<std::uint8_t>(data >> shift));
  }
  // アトムは番号ではなく名前で数える。番号は読み込みの順で変わる。長さを先に入れて区切りを残す。
  void text(std::string_view data) {
    word(data.size());
    for (const char unit : data) byte(static_cast<std::uint8_t>(unit));
  }
};

bool names_atom(IrTag tag) { return tag == IrTag::Atom || tag == IrTag::Fun || tag == IrTag::Call; }

// 前順にたどる。長いリストの原文でも C++ の呼び出しを積まないよう、手で積む。Big の絶対値の語は Int の子なので
// （ADR 0025）、子をたどるだけで値ごとに違う指紋になる。
void hash_term(Fnv& hash, const AtomTable& atoms, const IrTerm& root) {
  std::vector<const IrTerm*> pending{&root};
  while (!pending.empty()) {
    const IrTerm* term = pending.back();
    pending.pop_back();
    hash.word(static_cast<std::uint64_t>(term->tag));
    hash.word(term->slot);
    hash.word(term->arity);
    hash.word(static_cast<std::uint64_t>(term->integer));
    hash.word(std::bit_cast<std::uint64_t>(term->floating));
    if (names_atom(term->tag)) hash.text(atoms.name(term->atom));
    hash.word(term->args.size());
    for (auto it = term->args.rbegin(); it != term->args.rend(); ++it) pending.push_back(&*it);
  }
}

bool same_key(const rt::NativeCall& call, const Predicate& predicate) {
  return call.module == predicate.module && call.name == predicate.name && call.arity == predicate.arity;
}

PredKey key_of(Impl& machine, std::string_view module, std::string_view name, std::uint16_t arity) {
  return PredKey{machine.atoms.intern(module), machine.atoms.intern(name), arity};
}

// NaN のビット表現を index.cpp の float_bits と同じ quiet_NaN に揃える（-0.0 と 0.0 は区別する）。
std::uint64_t canonical_float_bits(std::uint64_t bits) {
  const double value = std::bit_cast<double>(bits);
  if (std::isnan(value)) return std::bit_cast<std::uint64_t>(std::numeric_limits<double>::quiet_NaN());
  return bits;
}

IndexKey spec_key(const rt::UnitState& state, const rt::DispatchSpec& spec) {
  IndexKey key;
  switch (spec.kind) {
    case rt::DispatchKind::Atom:
      if (spec.atom_slot >= state.atoms.size()) return key;
      key.kind = KeyKind::Atom;
      key.value = state.atoms[spec.atom_slot];
      return key;
    case rt::DispatchKind::Int:
      key.kind = KeyKind::Int;
      key.value = spec.bits;
      return key;
    case rt::DispatchKind::Big:
      key.kind = KeyKind::Big;
      key.value = spec.bits;
      return key;
    case rt::DispatchKind::Float:
      key.kind = KeyKind::Float;
      key.value = canonical_float_bits(spec.bits);
      return key;
    case rt::DispatchKind::List:
      key.kind = KeyKind::List;
      return key;
    case rt::DispatchKind::Fun:
      if (spec.atom_slot >= state.atoms.size()) return key;
      key.kind = KeyKind::Fun;
      key.value = state.atoms[spec.atom_slot];
      key.arity = spec.arity;
      return key;
  }
  return key;
}

// 負荷率 0.5 以下の 2 のべき乗オープンアドレス表を単位登録時に 1 度だけ作る。
rt::NativeDispatch build_dispatch(const rt::UnitState& state, std::span<const rt::DispatchSpec> specs) {
  rt::NativeDispatch table;
  if (!specs.empty()) table.key_arg = specs.front().key_arg;
  const std::size_t cap = std::bit_ceil(std::max<std::size_t>(16, specs.size() * 2));
  table.slots.resize(cap);
  table.mask = cap - 1;
  for (const rt::DispatchSpec& spec : specs) {
    const IndexKey key = spec_key(state, spec);
    if (key.kind == KeyKind::Any) continue;
    std::size_t pos = IndexKeyHash{}(key) & table.mask;
    while (table.slots[pos].key.kind != KeyKind::Any && !(table.slots[pos].key == key)) {
      pos = (pos + 1) & table.mask;
    }
    table.slots[pos] = rt::DispatchSlot{key, spec.states};
  }
  return table;
}

// 番号は単位の中だけで振る。鍵はこの Machine のアトムで作り直す。
rt::UnitState build_unit(Impl& machine, const rt::NativeUnit& unit) {
  rt::UnitState state;
  state.tag = unit.tag;
  for (const std::string_view atom : unit.atoms) state.atoms.push_back(machine.atoms.intern(atom));
  for (const rt::NativeCallee& callee : unit.calls) {
    const PredKey key = key_of(machine, callee.module, callee.name, callee.arity);
    state.calls.push_back(rt::NativeCall{key.module, key.name, key.arity, false, nullptr, nullptr});
  }
  for (const rt::NativeEntry& entry : unit.entries) {
    state.entries.push_back(key_of(machine, entry.module, entry.name, entry.arity));
  }
  for (const std::span<const rt::DispatchSpec> specs : unit.dispatches) {
    state.dispatches.push_back(build_dispatch(state, specs));
  }
  return state;
}

bool attachable(const Impl& machine, const Predicate* predicate, std::uint64_t fingerprint) {
  if (predicate == nullptr || !native_eligible(machine, *predicate)) return false;
  return clause_fingerprint(machine.atoms, *predicate) == fingerprint;
}

void hold_native_scans(Impl& machine, Predicate& predicate);

void attach(Impl& machine, Predicate& predicate, rt::NativeProc proc, const rt::UnitState* unit) {
  assert(proc != nullptr);
  // 空ソース単位が既存アタッチ述語を直接上書きする場合も、開いた旧単位の選択点を先に scan_log へ記録する。
  if (predicate.native != nullptr) hold_native_scans(machine, predicate);
  const bool prefers_heap = always_pushes_choice(predicate);
  predicate.native = proc;
  predicate.native_unit = unit;
  predicate.native_prefers_heap = prefers_heap;
  // 付けている間は位置で引く。前に外したときの番号は、指紋の同じ今の定義の位置と同じ節を指す。
  predicate.native_ids.clear();
  for (rt::UnitState& item : machine.native_units) {
    for (rt::NativeCall& call : item.calls) {
      if (same_key(call, predicate)) {
        call.prefers_heap = prefers_heap;
        call.proc = proc;
        call.unit = unit;
      }
    }
  }
}

void attach_unit(Impl& machine, std::size_t slot, const rt::NativeUnit& unit) {
  rt::UnitState& state = machine.native_units[slot];
  for (std::size_t index = 0; index < unit.entries.size(); ++index) {
    Predicate* predicate = find_pred(machine, state.entries[index]);
    if (unit.entries[index].proc != nullptr && attachable(machine, predicate, unit.entries[index].fingerprint)) {
      attach(machine, *predicate, unit.entries[index].proc, &state);
    }
  }
  // 先に入った単位が付けた述語も、この単位から直に呼ぶ。呼び先は同じモジュールで引き、取り込みは辿らない。
  for (rt::NativeCall& call : state.calls) {
    const Predicate* predicate = find_pred(machine, PredKey{call.module, call.name, call.arity});
    call.prefers_heap = predicate != nullptr && predicate->native_prefers_heap;
    call.proc = predicate == nullptr ? nullptr : predicate->native;
    call.unit = predicate == nullptr ? nullptr : predicate->native_unit;
  }
}

bool is_embedded(const Impl& machine, std::string_view key) {
  return std::any_of(machine.embedded.begin(), machine.embedded.end(),
                     [&](const EmbeddedSource& source) { return source.key == key; });
}

}  // namespace

// 埋め込んだファイルの単位は、そのパスのファイルとして読む（計画 Task 5）。根の単位の include/1 や
// use_module/1 が先に読んでいれば読み直さず、付けるだけにする。埋め込みの無い単位は今までどおり文字だけで読む。
// 差分テスト（計画 Task 11）のインタプリタ側は空の単位でこれを呼び、翻訳側と同じ読み方で付ける物の無い読み込みをする。
bool load_unit(Impl& machine, const rt::NativeUnit& unit) {
  const auto key = utf8_from_path(embedded_key(path_from_utf8(unit.name)));
  if (!is_embedded(machine, key)) return load_source(machine, unit.source).ok;
  if (std::find(machine.prepared.begin(), machine.prepared.end(), key) != machine.prepared.end()) return true;
  try {
    if (load_source(machine, unit.source, utf8_from_path(path_from_utf8(key).parent_path()), key).ok) return true;
  } catch (...) {
    if (!is_heap_exhaustion()) throw;
    // 上限に達したヒープではカタログを読めない。message_text は新しいマシンで文面を作る。
    drop_run(machine);
    machine.diagnostic = heap_limit_text(machine);
    machine.load_heap_limit = true;
    return false;
  }
  prefix_consult_diagnostic(machine, unit.name);
  return false;
}

namespace {

std::uint64_t* writable(Impl& machine, std::size_t at) {
  // 語はヒープそのもの。data() は読み出し用の const なので、書く番地へ戻す。
  return const_cast<std::uint64_t*>(machine.heap.data()) + at;
}

std::optional<std::uint32_t> next_native_state(const Entry& entry) {
  if (!entry.native_states.empty() || !entry.native_other.empty()) {
    if (entry.native_other.empty()) return entry.native_states.front();
    if (entry.native_states.empty()) return entry.native_other.front();
    return std::min(entry.native_states.front(), entry.native_other.front());
  }
  if (entry.aux != nullptr && entry.next < entry.aux->candidates.size()) {
    return static_cast<std::uint32_t>(entry.aux->candidates[entry.next]);
  }
  return std::nullopt;
}

// predicate の呼び出しが残りの節のために積んだ選択点（rt::push_alternative）。同じ生成関数の push_branch と
// push_soft の枠は節の中の選言で、枠は継続枠（語 1 に kNativeBit）、状態は節の頭ではない。
// リンカの同一関数畳み込み（ICF）や選択点作成後のシャドーイング・取り込み変化の影響を受けないよう、
// 選択点作成時点で解決済みの定義先 PredKey（entry.pred_{module,name,arity}）と単位・アリティで直接照合する。
std::optional<std::uint32_t> clause_alternative(const Impl& machine, const Entry& entry, const Predicate& predicate) {
  if (entry.pick != Pick::Native || entry.native != predicate.native) return std::nullopt;
  if (predicate.native_unit != nullptr && entry.native_unit != predicate.native_unit) return std::nullopt;
  if (entry.pred_module != 0 &&
      (entry.pred_module != predicate.module || entry.pred_name != predicate.name ||
       entry.pred_arity != predicate.arity)) {
    return std::nullopt;
  }
  const auto next = next_native_state(entry);
  if (!next) return std::nullopt;
  const std::uint64_t word1 = machine.heap.word_at(entry.redo_goal + 1);
  if ((word1 & rt::kNativeBit) != 0) return std::nullopt;
  if (goal_word_arity(word1) != predicate.arity) return std::nullopt;
  if ((*next & 0xFFFFU) != 0) return std::nullopt;
  return *next;
}

// stack の、述語 predicate の残りの節の選択点を、次に試す節からの節の走査として log に記録する（scan_reaches）。
// 鍵は Any にし、生成コードが鍵で外した節も残す。掃除が遅れるだけで、選択点が試す節は変わらない。
void hold_alternatives(Impl& machine, const Predicate& predicate, std::vector<Entry>& stack,
                       std::vector<ScanRecord>& log) {
  const std::size_t before = log.size();
  for (std::size_t index = 0; index < stack.size(); ++index) {
    Entry& entry = stack[index];
    if (entry.cursor != kNoClause) continue;
    const auto next_state = clause_alternative(machine, entry, predicate);
    if (!next_state) continue;
    // 状態の上位 16 ビットが 1 から数えた節の番号（rt::state_of）。
    const std::size_t number = *next_state >> 16U;
    if (number == 0 || number > predicate.native_ids.size()) continue;
    entry.pred_module = predicate.module;
    entry.pred_name = predicate.name;
    entry.pred_arity = predicate.arity;
    entry.generation = machine.db_generation;
    entry.cursor = predicate.native_ids[number - 1];
    set_entry_key(entry, machine.heap, IndexKey{});
    log.push_back(ScanRecord{index, entry.effect_id});
  }
  // 記録は位置の昇順に並ぶ（note_scan）。外した枠を指す古い記録もそのまま残し、位置と effect_id で見分ける。
  const auto by_index = [](const ScanRecord& a, const ScanRecord& b) { return a.index < b.index; };
  std::inplace_merge(log.begin(), log.begin() + static_cast<std::ptrdiff_t>(before), log.end(), by_index);
}

// レビュー H-05。外す前に始めた呼び出しの選択点は、外した後も付けたときの定義の節を試す（7.5.4、ADR 0009）。生成
// コードの節はそのまま動くが、interpret_clause が入る節はインタプリタの節なので、読み直しが消すと別の節を引くか、
// 黙って失敗する。外すときに位置ごとの節の番号を覚え、選択点を節の走査として記録して、消した節を残させる。脇に置いた
// スタックの選択点も記録する（レビュー M19）。外した後の呼び出しはインタプリタが動かすので、外すときに一度だけでよい。
// 読み込みの置き換えは脇に置いた選択点の下で通るので、消した世代を付ける前に呼ぶ（take_over）。
void hold_native_scans(Impl& machine, Predicate& predicate) {
  predicate.native_ids.clear();
  for (const Clause& clause : predicate.clauses) predicate.native_ids.push_back(clause.id);
  for (const ParkedScans& parked : machine.parked) {
    hold_alternatives(machine, predicate, *parked.stack, *parked.scan_log);
  }
  hold_alternatives(machine, predicate, machine.stack, machine.scan_log);
  count_vectors(machine);
}

// 生成コードの節の番号 clause（1 から）の節の位置。付けている間は節が付けたときの並びのままなので、番号がそのまま
// 位置になる。外した後は外したときの番号で引く。その節が掃除で消えていれば、作り直した述語（番号を覚えていない）と
// 同じく無い。
std::optional<std::size_t> native_position(const Predicate& predicate, std::uint32_t clause) {
  if (clause == 0) return std::nullopt;
  if (predicate.native != nullptr) {
    if (clause > predicate.clauses.size()) return std::nullopt;
    return clause - 1;
  }
  if (clause > predicate.native_ids.size()) return std::nullopt;
  return clause_position(predicate, predicate.native_ids[clause - 1]);
}

}  // namespace

std::uint64_t clause_fingerprint(const AtomTable& atoms, const Predicate& predicate) {
  Fnv hash;
  hash.word(predicate.meta.size());
  for (const MetaArg& arg : predicate.meta) {
    hash.word(static_cast<std::uint64_t>(arg.kind));
    hash.word(arg.extra);
    hash.text(atoms.name(arg.mode));
  }
  hash.word(live_count(predicate));
  for (const Clause& clause : predicate.clauses) {
    if (clause.dead()) continue;
    hash.word(clause.vars);
    hash_term(hash, atoms, clause.head);
    hash_term(hash, atoms, *clause.body);
  }
  return hash.value;
}

// 組込と同じ名前の利用者述語は、インタプリタでは run_builtin が先に取るので決して呼ばれない。
// 付けると call_goal の近道だけがそれを呼んでしまうので付けない。
// meta_predicate の述語は付ける。限定する引数は生成コードが頭部で rt::qualify に通す（計画 Task 7）。宣言は指紋に
// 入るので、翻訳のあとで宣言が変われば付かない。
// 死んだ節を持つ述語は付けない。指紋は死んだ節を数えないが、interpret_clause は節のベクタをそのまま引く。
// 翻訳器（src/codegen）もこの関数で生成関数を出す述語を選ぶ。出したのに付かない述語を作らない。
bool native_eligible(const Impl& machine, const Predicate& predicate) {
  if (predicate.dynamic || predicate.abolished || predicate.clauses.empty()) return false;
  if (live_count(predicate) != predicate.clauses.size()) return false;
  // 生成コードはどのスロットも変数として読むので、共有の項（ADR 0022）を持つ節は IR のまま動かす。それを持つのは
  // assert した動的な節だけで、ここには普通来ない。Big の定数は翻訳器が rt::put_big で書くので付ける（ADR 0025）。
  for (const Clause& clause : predicate.clauses) {
    if (clause.shared) return false;
  }
  return !is_builtin_procedure(machine, predicate.name, predicate.arity);
}

// 生成コードの _call（emit_dispatch.cpp の dispatch_text）がどの実引数でも必ず 2 候補以上となり
// push_alternative に達する述語か（ADR 0031, 0032）。判別引数 key_arg が選べないか、key_arg で鍵を持たない節が
// 2 節以上あるときだけ真になる。mem/2 や next_to/3 は [] で 0 候補即失敗するため偽となり、レジスタ渡しと末尾ループを使う。
bool always_pushes_choice(const Predicate& predicate) {
  if (predicate.clauses.size() < 2) return false;
  const std::optional<std::uint16_t> key_arg = select_dispatch_arg(predicate);
  if (!key_arg) return true;
  std::size_t keyless = 0;
  for (const Clause& clause : predicate.clauses) {
    if (!clause_arg_key(clause, *key_arg) && ++keyless >= 2) return true;
  }
  return false;
}

void detach_native(Impl& machine, Predicate& predicate) {
  if (predicate.native == nullptr) return;
  hold_native_scans(machine, predicate);
  predicate.native = nullptr;
  predicate.native_unit = nullptr;
  predicate.native_prefers_heap = false;
  for (rt::UnitState& unit : machine.native_units) {
    for (rt::NativeCall& call : unit.calls) {
      if (same_key(call, predicate)) {
        call.prefers_heap = false;
        call.proc = nullptr;
        call.unit = nullptr;
      }
    }
  }
}

// 16 引数以下の固定レジスタから標準のヒープゴール枠へ 1 度だけ実体化する（ADR 0031）。
// clear_native_call 消費後も残っているメタデータと引数を読み、Spill 後は native_reg_active を下ろす。
// 語 2 には呼び手のカット境界ではなく呼び出し先のカット境界 cut が入る（利用者述語は語 2 を読まないため意味は同じ）。
std::uint64_t spill_native_regs(Impl& machine, std::size_t cut) {
  const auto at = machine.heap.allocate_words(kFrameHead + machine.native_arity);
  auto* words = writable(machine, at);
  words[0] = machine.native_name;
  words[1] = pack_goal_word(machine.native_arity, machine.native_module);
  words[2] = cut;
  words[3] = machine.native_cont;
  for (std::uint16_t index = 0; index < machine.native_arity; ++index) {
    words[kFrameHead + index] = machine.native_args[index].raw();
  }
  machine.native_reg_active = false;
  return at;
}

std::size_t prepare_native_unit(Impl& machine, const rt::NativeUnit& unit) {
  // 既存の選択点・継続枠・未上書き述語が握る UnitState* を Machine の寿命全体で不変に保つため、
  // 同一 UnitTag の再登録でも既存スロットを上書きせず常に末尾へ追記する。
  const std::size_t slot = machine.native_units.size();
  rt::UnitState state = build_unit(machine, unit);
  state.slot = slot;
  const std::uint32_t encoded =
      slot < rt::kNativeUnitUnknown ? static_cast<std::uint32_t>(slot) : rt::kNativeUnitUnknown;
  state.packed_slot = static_cast<std::uint64_t>(encoded) << rt::kNativeUnitShift;
  // native_units と native_unit_ptrs の push_back 間で bad_alloc が起きても両者の添字がずれないよう先に容量を確保する。
  machine.native_unit_ptrs.reserve(slot + 1);
  machine.native_units.push_back(std::move(state));
  machine.native_unit_ptrs.push_back(&machine.native_units.back());
  return slot;
}

void attach_native_unit(Impl& machine, std::size_t slot, const rt::NativeUnit& unit) { attach_unit(machine, slot, unit); }

namespace rt {

bool install_unit(Machine& machine, const NativeUnit& unit) {
  Impl& impl = engine_impl(machine);
  // 埋め込みの原文は今の読み込み器で読む。library(_) の単位は use_module が引く（native_library.cpp、ADR 0009）。
  // 読み込み失敗時に既存の UnitState を壊したり空スロットを残したりしないよう、成功後に表を作って付ける。
  if (!load_unit(impl, unit)) return false;
  const auto slot = prepare_native_unit(impl, unit);
  attach_native_unit(impl, slot, unit);
  return true;
}

// 根でない単位（フェーズ13、ADR 0027）。ビルド時にだけ取った分岐が読んだモジュールのファイルは、起動時の読み込みが
// 読んでいない。ここで単独に読むと、mosa なら動かない指令と初期化のゴールが動き、公開の述語も定義されてしまう。
// 読んだかは prepared で見る。enter_file が書くので、use_module、ensure_loaded、reexport、consult、[F]、include の
// どの道で読んだファイルも入り、失敗した読み込みの分は reject_load が戻している。表も作らない（付ける述語が無い）。
bool install_loaded_unit(Machine& machine, const NativeUnit& unit) {
  const Impl& impl = engine_impl(machine);
  const auto key = utf8_from_path(embedded_key(path_from_utf8(unit.name)));
  const bool read = std::find(impl.prepared.begin(), impl.prepared.end(), key) != impl.prepared.end();
  if (is_embedded(impl, key) && !read) return true;
  return install_unit(machine, unit);
}

Regs regs(Machine::Impl& machine, const UnitTag& unit) {
  // 同一 UnitTag が再登録されても末尾追記されるため、逆順走査で最新の登録単位を返す。
  for (auto it = machine.native_units.rbegin(); it != machine.native_units.rend(); ++it) {
    if (it->tag == &unit) return make_native_regs(machine, &(*it), machine.native_cut);
  }
  return make_native_regs(machine, nullptr, machine.native_cut);
}

std::uint64_t* alloc(Machine::Impl& machine, std::size_t count) {
  return writable(machine, machine.heap.allocate_words(count));
}

void bind(Machine::Impl& machine, Cell variable, Cell value) {
  auto* slot = const_cast<std::uint64_t*>(cell_words(variable));
  *slot = value.raw();
  // do_unify の水位と同じ。いちばん新しい選択点より古い変数だけをトレイルに積む。
  const std::uint64_t* mark =
      machine.stack.empty() ? machine.heap.data() : machine.heap.data() + machine.stack.back().heap_mark;
  if (slot < mark) machine.trail.slots.push_back(slot);
}

// 変数と同じセルは do_unify の Attempt を作らずに済ませる。束ねる向きは unify_cells と同じで、両方が未束縛なら
// 新しい変数を古い変数へ束縛する（レビュー L-06）。向きが違うと、インタプリタと翻訳で答えの変数の名前が変わる。
bool unify(Machine::Impl& machine, Cell left, Cell right) {
  left = deref(left);
  right = deref(right);
  if (left.raw() == right.raw() && left.tag() != Tag::Float) return true;
  if (unbound(left)) {
    if (unbound(right) && cell_words(right) > cell_words(left)) {
      bind(machine, right, left);
    } else {
      bind(machine, left, right);
    }
    return true;
  }
  if (unbound(right)) {
    bind(machine, right, left);
    return true;
  }
  return do_unify(machine, left, right);
}

void call_goal(Machine::Impl& machine, const Regs& regs, std::uint32_t number, std::span<const Cell> args,
               std::uint64_t cont, std::size_t cut) {
  assert(regs.unit != nullptr && number < regs.unit->calls.size() && cont != kRegFrame);
  const NativeCall& callee = regs.unit->calls[number];
  // アタッチ済み・常に選択点を作らない・16 引数以下・アリティ一致・デバッガ非アクティブ・後始末なしの呼び出しは
  // ヒープを確保せずレジスタ渡しにする。
  if (callee.proc != nullptr && !callee.prefers_heap && args.size() <= kMaxRegArgs && args.size() == callee.arity &&
      !(machine.debug_on && machine.debug.console) && machine.pending_cleanups.empty()) {
    for (std::size_t index = 0; index < args.size(); ++index) machine.native_args[index] = args[index];
    machine.native_arity = callee.arity;
    machine.native_name = callee.name;
    machine.native_module = callee.module;
    machine.native_cont = cont;
    machine.native_reg_active = true;
    machine.ip = kRegFrame;
    machine.native_next = callee.proc;
    machine.native_next_unit = callee.unit;
    machine.native_next_pred = PredKey{callee.module, callee.name, callee.arity};
    return;
  }
  if (args.size() > kMaxFunctorArity) throw ResourceLimit("heap_limit");
  const auto arity = static_cast<std::uint16_t>(args.size());
  const auto at = machine.heap.allocate_words(kFrameHead + args.size());
  auto* words = writable(machine, at);
  words[0] = callee.name;
  words[1] = pack_goal_word(arity, callee.module);
  words[2] = cut;
  words[3] = cont;
  for (std::size_t index = 0; index < args.size(); ++index) words[kFrameHead + index] = args[index].raw();
  machine.native_reg_active = false;
  machine.ip = at;
  // 外した述語・取り込んだ述語・実引数と callee.arity が食い違う手書き呼び出し、およびデバッガ有効時は
  // native_next による直接呼び出しを抑止し、通常のゴール枠として step → enter_user に委ねる。
  const bool direct = callee.proc != nullptr && args.size() == callee.arity &&
                      !(machine.debug_on && machine.debug.console);
  machine.native_next = direct ? callee.proc : nullptr;
  machine.native_next_unit = direct ? callee.unit : nullptr;
  machine.native_next_pred = direct ? PredKey{callee.module, callee.name, callee.arity} : PredKey{};
}

bool can_tail_loop(Machine::Impl& machine, Regs& regs, NativeProc self, std::uint32_t callee) {
  if (regs.tail_budget == 0) return false;
  if (machine.heap.size() + machine.heap.state() >= machine.gc_trigger) return false;
  if (machine.halt_now || machine.abort_now || !machine.pending_cleanups.empty()) return false;
  if (machine.debug_on && machine.debug.console) return false;
  if (self == nullptr || regs.unit == nullptr || callee >= regs.unit->calls.size()) return false;
  const NativeCall& call = regs.unit->calls[callee];
  // 節の途中ゴールで別定義や別翻訳単位へ再アタッチされた場合（リンカ ICF で同一番地になった異単位を含む）は
  // 旧単位の <proc>_step と旧 regs.unit のまま次周を回れないため、関数番地と所属単位の双方を照合する。
  // 常に選択点を作る述語（prefers_heap）も次周の頭で即 Spill するため末尾ループを使わない。
  if (call.proc != self || call.unit != regs.unit || call.prefers_heap) return false;
  --regs.tail_budget;
  regs.tail_loop = true;
  machine.native_name = call.name;
  machine.native_module = call.module;
  machine.native_arity = call.arity;
  machine.native_pred = PredKey{call.module, call.name, call.arity};
  machine.native_cut = machine.stack.size();
  regs.cut = machine.native_cut;
  return true;
}

void cut_to(Machine::Impl& machine, std::size_t barrier) { trim_stack(machine, barrier); }

bool cleanup_pending(const Machine::Impl& machine) { return !machine.pending_cleanups.empty(); }

// Big でないセルの頭の語を読むと、黙って別の鍵になる。Heap::big_magnitude と同じく Release でも止める。
std::uint64_t big_key_of(Cell cell) {
  if (cell.tag() != Tag::Big) [[unlikely]] std::abort();
  const std::uint64_t* head = cell_words(cell);
  return big_key(big_header_negative(*head), {head + 1, static_cast<std::size_t>(big_header_words(*head))});
}

void proceed(Machine::Impl& machine, std::uint64_t cont) {
  assert(cont != kRegFrame);
  machine.ip = cont;
}

void fail(Machine::Impl& machine) { machine.failed = true; }

void interpret_clause(Machine::Impl& machine, const Regs& regs, std::uint32_t entry, std::uint64_t frame,
                      std::uint32_t clause) {
  assert(regs.unit != nullptr && entry < regs.unit->entries.size());
  if (frame == kRegFrame) frame = spill_native_regs(machine, regs.cut);
  const Predicate* predicate = find_pred(machine, regs.unit->entries[entry]);
  // 外したあとも、外す前に始めた呼び出しの選択点はここへ来る。その節は消した節でも試す（7.5.4、レビュー H-05）。
  // 無い節は redo_clause と同じく失敗にする。
  const std::optional<std::size_t> position =
      predicate == nullptr ? std::nullopt : native_position(*predicate, clause);
  if (!position) {
    machine.failed = true;
    return;
  }
  enter_clause(machine, *predicate, *position, frame, regs.cut);
}

std::span<const std::uint32_t> lookup_dispatch(const Machine::Impl& machine, const Regs& regs, std::uint32_t table,
                                               Cell first) {
  if (regs.unit == nullptr || table >= regs.unit->dispatches.size()) return {};
  const NativeDispatch& dispatch = regs.unit->dispatches[table];
  if (dispatch.slots.empty()) return {};
  const IndexKey key = first_key(machine, first);
  std::size_t pos = IndexKeyHash{}(key) & dispatch.mask;
  while (dispatch.slots[pos].key.kind != KeyKind::Any) {
    if (dispatch.slots[pos].key == key) return dispatch.slots[pos].states;
    pos = (pos + 1) & dispatch.mask;
  }
  return {};
}

std::span<const std::uint32_t> dispatch_first(const Machine::Impl& machine, const Regs& regs, std::uint64_t frame,
                                              std::uint32_t table) {
  if (regs.unit == nullptr || table >= regs.unit->dispatches.size()) return {};
  const std::uint16_t key_arg = regs.unit->dispatches[table].key_arg;
  if (frame == kRegFrame) {
    if (key_arg >= machine.native_arity || key_arg >= kMaxRegArgs) return {};
  } else if (frame == kNoFrame || machine.heap.word_at(frame) == 0 ||
             key_arg >= goal_word_arity(machine.heap.word_at(frame + 1))) {
    return {};
  }
  return lookup_dispatch(machine, regs, table, deref(arg(regs, frame, key_arg)));
}

}  // namespace rt
}  // namespace mosa
