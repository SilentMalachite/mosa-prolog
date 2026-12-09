#pragma once

// run_builtin・is_builtin_procedure・neck_static を O(1) で引くための事前 intern 済みテーブル。

#include "mosa/machine.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace mosa {

struct Goal;

using BuiltinFn = bool (*)(Machine::Impl& machine, const Goal& goal);

// 組み込み述語のアリティ上限 + 1（0..8、kCallArityMax + 1 に一致させる）。
inline constexpr std::uint16_t kBuiltinArityCap = 9;
// proc_mask の各ビットにアリティを割り当てるため、uint16_t の 16 ビット幅に収まることを保証する。
static_assert(kBuiltinArityCap <= 16);

// 1 アトムあたりの組み込み情報。1 行 12 バイトで全組み込み行が L1 キャッシュに収まる。
struct BuiltinAtomRow {
  // slot[arity] は kBuiltinHandlers の添字。0 は未登録（または制御構文）。
  std::array<std::uint8_t, kBuiltinArityCap> slot{};
  // ビット arity が 1 なら is_builtin_procedure(name, arity) が真。
  std::uint16_t proc_mask = 0;
};

struct BuiltinTable {
  std::vector<BuiltinAtomRow> rows;
  std::uint32_t neck_atom = 0;
  std::uint32_t once_atom = 0;
  std::uint32_t not_atom = 0;
};

// Machine::Impl の初期化時に全組み込み名・"^^"・":-" を事前 intern してテーブルを組む。
void init_builtins(Machine::Impl& machine);

}  // namespace mosa
