#pragma once

// DebugBox ベースの証明木記録・失敗診断（ADR 0033）。スタック深さ連動のアンドゥにより、
// 選言・カット・バックトラック後も現在の解に対する厳密な導出木だけを保持する。

#include "../machine/trace_observer.hpp"
#include "json.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mosa::mcp {

struct ProofNode {
  std::string goal;
  std::string predicate;
  std::string kind;  // "fact" | "rule" | "library" | "builtin" | "negation"
  std::size_t clause = 0;
  std::vector<ProofNode> children;
  bool truncated = false;

  ProofNode() = default;
  ProofNode(const ProofNode& other);
  ProofNode& operator=(const ProofNode& other);
  ProofNode(ProofNode&& other) noexcept = default;
  ProofNode& operator=(ProofNode&& other) noexcept;
  ~ProofNode();
};

struct FailureAttempt {
  std::string goal;
  std::string predicate;
  std::string reason;  // "no_matching_fact" | "no_matching_clause_head" | "undefined_predicate" | ...
  std::size_t clause_tried = 0;
};

class ProofRecorder final : public TraceObserver {
 public:
  ProofRecorder(std::size_t max_proof_nodes, bool include_builtins, bool diagnose_mode,
                std::size_t max_trace_nodes = 200);

  [[nodiscard]] bool wants_builtins() const noexcept override { return include_builtins_ || diagnose_mode_; }
  void on_port(Machine::Impl& machine, DebugPort port, std::size_t box_index, const Cell* ball) override;
  void on_clause(Machine::Impl& machine, const Predicate& predicate, std::size_t clause_pos) override;
  void on_trim(std::size_t stack_size) override;
  void on_rewind(std::size_t stack_size) override;
  [[nodiscard]] std::uint64_t on_collect_begin(Machine::Impl& machine, std::size_t collect_index) override;
  void on_collect_step(Machine::Impl& machine, std::uint64_t collect_id, std::size_t group_index) override;
  void on_collect_finish(std::uint64_t collect_id) override;
  void on_collect_emit(Machine::Impl& machine, std::uint64_t collect_id, std::size_t group_index,
                       bool is_last) override;
  void on_collect_discard(std::uint64_t collect_id, bool failed = false) override;

  // 現在の勝利証明木（トップレベル query を根にした JSON 群）を返す。
  [[nodiscard]] JsonValue snapshot_proof_json(std::string_view query_text) const;
  [[nodiscard]] JsonValue facts_used_json() const;
  [[nodiscard]] JsonValue rules_used_json() const;

  // diagnose 用の失敗診断結果を返す。
  [[nodiscard]] JsonValue failure_attempts_json() const;
  [[nodiscard]] JsonValue missing_facts_json() const;
  [[nodiscard]] JsonValue blocking_negations_json() const;
  [[nodiscard]] bool trace_truncated() const noexcept { return trace_truncated_; }
  [[nodiscard]] std::size_t active_frame_count() const noexcept { return frames_.size(); }
  [[nodiscard]] std::size_t active_collect_count() const noexcept { return collects_.size(); }

 private:
  struct FrameMeta {
    std::string predicate;
    std::string kind;
    std::size_t clause_index = 0;
    bool is_library = false;
  };

  struct TargetPred {
    std::uint32_t module = 0;
    std::uint32_t name = 0;
    std::uint16_t arity = 0;
    bool operator==(const TargetPred&) const noexcept = default;
  };

  struct ActiveFrame {
    std::size_t box_index = 0;
    std::uint64_t parent_id = 0;
    std::size_t negation_depth = 0;
    std::optional<TargetPred> target_pred;
    std::string goal_at_call;
    bool is_builtin = false;
    bool is_negation = false;
    bool reserved = false;
    bool suppressed = false;
    // RestoreMeta で巻き戻さない診断専用の節進入履歴（handle_fail / handle_exception 用）。
    bool diag_entered_any_clause = false;
    std::size_t diag_last_clause = 0;
    FrameMeta meta;
    std::vector<ProofNode> children;
    bool truncated = false;
  };

  struct UndoEntry {
    enum class Kind { ChildPop, RestoreMeta, RestoreTruncated };
    Kind kind = Kind::ChildPop;
    std::size_t depth = 0;
    std::uint64_t target_id = 0;
    FrameMeta prev_meta;
    std::size_t node_delta = 0;
    bool prev_truncated = false;
  };

  struct CollectGroup {
    std::vector<ProofNode> nodes;
    std::size_t node_count = 0;
    bool truncated = false;
  };

  struct CollectSession {
    std::size_t base_depth = 0;
    std::uint64_t owner_id = 0;
    bool suppressed = false;
    bool collecting = true;
    std::size_t total_saved = 0;
    std::vector<CollectGroup> groups;
    std::vector<FailureAttempt> pending_failures;
    bool pending_truncated = false;
  };

  void handle_call(Machine::Impl& machine, std::size_t box_index);
  void handle_exit(Machine::Impl& machine, std::size_t box_index);
  void handle_redo(Machine::Impl& machine, std::size_t box_index);
  void handle_fail(Machine::Impl& machine, std::size_t box_index);
  void handle_exception(Machine::Impl& machine, std::size_t box_index, const Cell* ball);
  void mark_parent_truncated(std::uint64_t parent_id, std::size_t depth);
  void erase_frame(std::uint64_t id);
  void prune_frames_from(std::size_t stack_size);
  void erase_collect(std::uint64_t id);
  void prune_collects_from(std::size_t stack_size);
  [[nodiscard]] std::size_t compute_negation_depth(const Machine::Impl& machine, std::size_t box_index,
                                                   const ActiveFrame* parent) const;
  [[nodiscard]] CollectSession* find_collecting_session(std::size_t below_depth);
  void append_global_failure(const FailureAttempt& item);
  void flush_collect_failures(CollectSession& session);
  void promote_aborted_collects(std::size_t box_index);
  void record_failure(std::size_t box_index, const std::string& goal, const std::string& predicate,
                      const std::string& reason, std::size_t clause_tried);
  void collect_used(const std::vector<ProofNode>& nodes, std::vector<std::string>& facts,
                    std::vector<std::string>& rules) const;
  std::size_t absorb_deterministic_undo(std::size_t depth);
  std::uint64_t find_parent_id(const Machine::Impl& machine, std::size_t box_index) const;
  std::uint64_t find_top_box_id(const Machine::Impl& machine) const;
  std::vector<ProofNode>& children_of(std::uint64_t id);

  std::size_t max_proof_nodes_;
  bool include_builtins_;
  bool diagnose_mode_;
  std::size_t max_trace_nodes_;
  std::size_t node_count_ = 0;
  bool root_truncated_ = false;
  bool trace_truncated_ = false;
  std::vector<ProofNode> root_children_;
  std::unordered_map<std::uint64_t, ActiveFrame> frames_;
  // box_index の昇順で保持し、on_trim / on_rewind でスタック外となったフレームを O(破棄数) で解放する。
  std::vector<std::pair<std::size_t, std::uint64_t>> active_boxes_;
  std::uint64_t next_collect_id_ = 1;
  std::unordered_map<std::uint64_t, CollectSession> collects_;
  std::vector<std::pair<std::size_t, std::uint64_t>> active_collects_;
  std::vector<UndoEntry> undo_;
  std::vector<FailureAttempt> failures_;
  std::vector<std::string> missing_facts_;
  std::vector<std::string> blocking_negations_;
};

}  // namespace mosa::mcp
