#pragma once

// 構造化トレースの観察口（ADR 0033）。mosa-mcp が DebugBox の出入りと節選択、スタック切詰・巻戻しを受け取り、
// 厳密な証明木と失敗診断を組み立てる。観察口が未接続の通常実行では一切呼ばれない。

#include "debug_state.hpp"
#include "mosa/cell.hpp"
#include "mosa/machine.hpp"

#include <cstddef>
#include <cstdint>

namespace mosa {

struct Predicate;

class TraceObserver {
 public:
  virtual ~TraceObserver() = default;
  // 組み込み述語（\+/1 を除く）にも箱を作るか。diagnose は真、通常の reason は include_builtins に従う。
  [[nodiscard]] virtual bool wants_builtins() const noexcept = 0;
  virtual void on_port(Machine::Impl& machine, DebugPort port, std::size_t box_index, const Cell* ball) = 0;
  virtual void on_clause(Machine::Impl& machine, const Predicate& predicate, std::size_t clause_pos) = 0;
  // カット等で選択点スタックが boundary まで切り詰められたときに呼ばれる。
  virtual void on_trim(std::size_t stack_size) = 0;
  // バックトラックで選択点スタックが stack_size まで巻き戻されたときに呼ばれる。
  virtual void on_rewind(std::size_t stack_size) = 0;
  // findall/bagof/setof の収集開始・各解収集・確定グループ接合・破棄の通知（ADR 0033）。
  [[nodiscard]] virtual std::uint64_t on_collect_begin(Machine::Impl& machine, std::size_t collect_index) {
    (void)machine;
    (void)collect_index;
    return 0;
  }
  virtual void on_collect_step(Machine::Impl& machine, std::uint64_t collect_id, std::size_t group_index) {
    (void)machine;
    (void)collect_id;
    (void)group_index;
  }
  virtual void on_collect_finish(std::uint64_t collect_id) { (void)collect_id; }
  virtual void on_collect_emit(Machine::Impl& machine, std::uint64_t collect_id, std::size_t group_index,
                               bool is_last) {
    (void)machine;
    (void)collect_id;
    (void)group_index;
    (void)is_last;
  }
  virtual void on_collect_discard(std::uint64_t collect_id, bool failed = false) {
    (void)collect_id;
    (void)failed;
  }
};

}  // namespace mosa
