#include "proof.hpp"

#include "../machine/debug_port.hpp"
#include "../machine/internal.hpp"
#include "../module/module.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace mosa::mcp {

ProofNode::ProofNode(const ProofNode& other) {
  struct Task {
    const ProofNode* src;
    ProofNode* dst;
  };
  std::vector<Task> stack{{&other, this}};
  while (!stack.empty()) {
    const auto [src, dst] = stack.back();
    stack.pop_back();
    dst->goal = src->goal;
    dst->predicate = src->predicate;
    dst->kind = src->kind;
    dst->clause = src->clause;
    dst->truncated = src->truncated;
    dst->children.resize(src->children.size());
    for (std::size_t i = src->children.size(); i-- > 0;) stack.push_back({&src->children[i], &dst->children[i]});
  }
}

ProofNode& ProofNode::operator=(const ProofNode& other) {
  if (this != &other) {
    ProofNode copy(other);
    *this = std::move(copy);
  }
  return *this;
}

ProofNode& ProofNode::operator=(ProofNode&& other) noexcept {
  if (this == &other) return *this;
  if (!children.empty()) {
    ProofNode doomed;
    doomed.children.swap(children);
  }
  goal = std::move(other.goal);
  predicate = std::move(other.predicate);
  kind = std::move(other.kind);
  clause = other.clause;
  children = std::move(other.children);
  truncated = other.truncated;
  return *this;
}

ProofNode::~ProofNode() {
  if (children.empty()) return;
  std::vector<ProofNode> trash;
  for (ProofNode& child : children) trash.push_back(std::move(child));
  children.clear();
  while (!trash.empty()) {
    ProofNode cur = std::move(trash.back());
    trash.pop_back();
    for (ProofNode& child : cur.children) trash.push_back(std::move(child));
    cur.children.clear();
  }
}

namespace {

constexpr int kProofGoalDepth = 16;

bool is_library_module(const Machine::Impl& machine, std::uint32_t module_name) {
  const Module* mod = find_module(machine, module_name);
  return mod != nullptr && mod->library;
}

std::string indicator_text(const Machine::Impl& machine, std::uint32_t module, std::uint32_t name,
                           std::uint16_t arity) {
  std::string out;
  if (module != machine.user_module && module != machine.system_module) {
    out = std::string{machine.atoms.name(module)} + ":";
  }
  out += std::string{machine.atoms.name(name)} + "/" + std::to_string(arity);
  return out;
}

std::size_t live_clause_ordinal(const Predicate& predicate, std::size_t pos) {
  std::size_t ordinal = 0;
  for (std::size_t i = 0; i <= pos && i < predicate.clauses.size(); ++i) {
    if (!predicate.clauses[i].dead()) ++ordinal;
  }
  return ordinal;
}

void push_unique(std::vector<std::string>& out, const std::string& item) {
  if (std::find(out.begin(), out.end(), item) == out.end()) out.push_back(item);
}

// 深い証明木でも C++ スタックを消費しないよう反復で JSON オブジェクトを構築する（ADR 0011）。
JsonValue node_to_json(const ProofNode& root) {
  JsonValue out;
  struct Task {
    const ProofNode* src;
    JsonValue* dst;
  };
  std::vector<Task> stack{{&root, &out}};
  while (!stack.empty()) {
    const auto [src, dst] = stack.back();
    stack.pop_back();
    *dst = JsonValue::object();
    dst->set("goal", src->goal);
    dst->set("predicate", src->predicate);
    dst->set("kind", src->kind);
    if (src->clause > 0) dst->set("clause", static_cast<std::int64_t>(src->clause));
    JsonValue kids = JsonValue::array();
    kids.as_array().resize(src->children.size());
    dst->set("children", std::move(kids));
    if (src->truncated) dst->set("truncated", true);
    auto& dst_kids = dst->as_object()[src->clause > 0 ? 4 : 3].second.as_array();
    for (std::size_t i = src->children.size(); i-- > 0;) stack.push_back({&src->children[i], &dst_kids[i]});
  }
  return out;
}

// 深い証明木でも C++ スタックを消費しないよう反復でノード総数を数える（ADR 0011）。
std::size_t count_proof_nodes(const ProofNode& root) {
  std::size_t count = 0;
  std::vector<const ProofNode*> stack{&root};
  while (!stack.empty()) {
    const ProofNode* cur = stack.back();
    stack.pop_back();
    ++count;
    for (const ProofNode& child : cur->children) stack.push_back(&child);
  }
  return count;
}

ProofNode clone_node_header(const ProofNode& src) {
  ProofNode dst;
  dst.goal = src.goal;
  dst.predicate = src.predicate;
  dst.kind = src.kind;
  dst.clause = src.clause;
  dst.truncated = src.truncated;
  return dst;
}

// 予算 budget（>= 1）に収まるよう根側から前順で反復コピーし、入り切らない子の親に truncated を立てる。
ProofNode copy_proof_trimmed(const ProofNode& root, std::size_t budget, std::size_t& added, bool& truncated) {
  struct BuildFrame {
    const ProofNode* src;
    ProofNode built;
    std::size_t next;
  };
  added = 1;
  truncated = false;
  std::vector<BuildFrame> stack;
  stack.push_back(BuildFrame{&root, clone_node_header(root), 0});
  while (!stack.empty()) {
    BuildFrame& top = stack.back();
    if (top.next < top.src->children.size()) {
      if (added < budget) {
        const ProofNode* child = &top.src->children[top.next++];
        ++added;
        stack.push_back(BuildFrame{child, clone_node_header(*child), 0});
        continue;
      }
      top.built.truncated = true;
      truncated = true;
      top.next = top.src->children.size();
    }
    ProofNode done = std::move(top.built);
    stack.pop_back();
    if (stack.empty()) return done;
    stack.back().built.children.push_back(std::move(done));
  }
  return {};
}

}  // namespace

ProofRecorder::ProofRecorder(std::size_t max_proof_nodes, bool include_builtins, bool diagnose_mode,
                             std::size_t max_trace_nodes)
    : max_proof_nodes_(max_proof_nodes),
      include_builtins_(include_builtins),
      diagnose_mode_(diagnose_mode),
      max_trace_nodes_(max_trace_nodes) {}

std::uint64_t ProofRecorder::find_parent_id(const Machine::Impl& machine, std::size_t box_index) const {
  const auto& boxes = machine.debug.open_boxes;
  for (auto it = boxes.rbegin(); it != boxes.rend(); ++it) {
    if (it->index >= box_index || it->index >= machine.stack.size()) continue;
    const Entry& entry = machine.stack[it->index];
    if (entry.pick == Pick::DebugBox && entry.next == it->number && entry.aux != nullptr && entry.aux->armed) {
      // 非表示の組み込みメタ述語（once/1, if/3 等）を親に選ぶと配下のユーザー述語が失われるため透過する。
      if (!include_builtins_) {
        const auto found = frames_.find(it->number);
        if (found != frames_.end() && found->second.is_builtin) continue;
      }
      return it->number;
    }
  }
  return 0;
}

std::uint64_t ProofRecorder::find_top_box_id(const Machine::Impl& machine) const {
  const auto& boxes = machine.debug.open_boxes;
  for (auto it = boxes.rbegin(); it != boxes.rend(); ++it) {
    if (it->index >= machine.stack.size()) continue;
    const Entry& entry = machine.stack[it->index];
    if (entry.pick == Pick::DebugBox && entry.next == it->number && entry.aux != nullptr && entry.aux->armed) {
      return it->number;
    }
  }
  return 0;
}

std::vector<ProofNode>& ProofRecorder::children_of(std::uint64_t id) {
  if (id == 0) return root_children_;
  const auto it = frames_.find(id);
  return it == frames_.end() ? root_children_ : it->second.children;
}

void ProofRecorder::mark_parent_truncated(std::uint64_t parent_id, std::size_t depth) {
  if (parent_id == 0) {
    if (!root_truncated_) {
      undo_.push_back(UndoEntry{UndoEntry::Kind::RestoreTruncated, depth, 0, {}, 0, false});
      root_truncated_ = true;
    }
    return;
  }
  const auto p = frames_.find(parent_id);
  if (p != frames_.end() && !p->second.truncated) {
    undo_.push_back(UndoEntry{UndoEntry::Kind::RestoreTruncated, depth, parent_id, {}, 0, false});
    p->second.truncated = true;
  }
}

void ProofRecorder::erase_frame(std::uint64_t id) {
  const auto it = frames_.find(id);
  if (it != frames_.end()) {
    if (it->second.reserved && node_count_ > 0) --node_count_;
    frames_.erase(it);
  }
  if (!active_boxes_.empty() && active_boxes_.back().second == id) active_boxes_.pop_back();
}

void ProofRecorder::prune_frames_from(std::size_t stack_size) {
  while (!active_boxes_.empty() && active_boxes_.back().first >= stack_size) {
    const std::uint64_t id = active_boxes_.back().second;
    active_boxes_.pop_back();
    const auto it = frames_.find(id);
    if (it == frames_.end()) continue;
    if (it->second.reserved && node_count_ > 0) --node_count_;
    frames_.erase(it);
  }
}

void ProofRecorder::erase_collect(std::uint64_t id) {
  collects_.erase(id);
  while (!active_collects_.empty() && collects_.find(active_collects_.back().second) == collects_.end()) {
    active_collects_.pop_back();
  }
}

void ProofRecorder::prune_collects_from(std::size_t stack_size) {
  while (!active_collects_.empty() && active_collects_.back().first >= stack_size) {
    collects_.erase(active_collects_.back().second);
    active_collects_.pop_back();
  }
}

std::uint64_t ProofRecorder::on_collect_begin(Machine::Impl& machine, std::size_t collect_index) {
  prune_collects_from(collect_index);
  const std::uint64_t id = next_collect_id_++;
  CollectSession session;
  session.base_depth = collect_index;
  session.owner_id = find_parent_id(machine, collect_index);
  if (session.owner_id != 0) {
    if (const auto it = frames_.find(session.owner_id); it != frames_.end()) {
      session.suppressed = it->second.suppressed;
    }
  }
  active_collects_.emplace_back(collect_index, id);
  collects_.emplace(id, std::move(session));
  return id;
}

void ProofRecorder::on_collect_step(Machine::Impl& machine, std::uint64_t collect_id, std::size_t group_index) {
  (void)machine;
  const auto it = collects_.find(collect_id);
  if (it == collects_.end() || it->second.suppressed) return;
  CollectSession& session = it->second;
  if (group_index >= session.groups.size()) session.groups.resize(group_index + 1);
  CollectGroup& group = session.groups[group_index];
  const std::size_t collect_depth = session.base_depth + 1;
  std::size_t pop_count = 0;
  for (auto uit = undo_.rbegin(); uit != undo_.rend() && uit->depth >= collect_depth; ++uit) {
    if (uit->target_id != session.owner_id) continue;
    if (uit->kind == UndoEntry::Kind::ChildPop) ++pop_count;
    else if (uit->kind == UndoEntry::Kind::RestoreTruncated) group.truncated = true;
  }
  if (pop_count == 0) return;
  const std::vector<ProofNode>& owner_kids = children_of(session.owner_id);
  const std::size_t take = std::min(pop_count, owner_kids.size());
  const std::size_t start = owner_kids.size() - take;
  const std::size_t session_cap = std::min<std::size_t>(max_proof_nodes_ * 32, 100000);
  for (std::size_t i = start; i < owner_kids.size(); ++i) {
    const std::size_t group_room = group.node_count < max_proof_nodes_ ? max_proof_nodes_ - group.node_count : 0;
    const std::size_t sess_room = session.total_saved < session_cap ? session_cap - session.total_saved : 0;
    const std::size_t room = std::min(group_room, sess_room);
    if (room == 0) {
      group.truncated = true;
      return;
    }
    const std::size_t sz = count_proof_nodes(owner_kids[i]);
    if (sz <= room) {
      group.nodes.push_back(owner_kids[i]);
      group.node_count += sz;
      session.total_saved += sz;
    } else {
      std::size_t added = 0;
      bool cut_here = false;
      group.nodes.push_back(copy_proof_trimmed(owner_kids[i], room, added, cut_here));
      group.node_count += added;
      session.total_saved += added;
      group.truncated = true;
      return;
    }
  }
}

void ProofRecorder::on_collect_emit(Machine::Impl& machine, std::uint64_t collect_id, std::size_t group_index,
                                    bool is_last) {
  const auto it = collects_.find(collect_id);
  if (it == collects_.end()) return;
  CollectSession& session = it->second;
  const std::uint64_t owner_id = session.owner_id;
  bool suppressed = session.suppressed;
  if (owner_id != 0) {
    const auto fit = frames_.find(owner_id);
    if (fit == frames_.end() || fit->second.suppressed) suppressed = true;
  }
  if (!suppressed && group_index < session.groups.size()) {
    CollectGroup& group = session.groups[group_index];
    std::vector<ProofNode>& dst = children_of(owner_id);
    const std::size_t depth = machine.stack.size();
    bool truncated = group.truncated;
    for (ProofNode& node : group.nodes) {
      if (node_count_ >= max_proof_nodes_) {
        truncated = true;
        break;
      }
      const std::size_t room = max_proof_nodes_ - node_count_;
      const std::size_t sz = count_proof_nodes(node);
      if (sz <= room) {
        dst.push_back(is_last ? std::move(node) : node);
        node_count_ += sz;
        undo_.push_back(UndoEntry{UndoEntry::Kind::ChildPop, depth, owner_id, {}, sz, false});
      } else {
        std::size_t added = 0;
        bool cut_here = false;
        dst.push_back(copy_proof_trimmed(node, room, added, cut_here));
        node_count_ += added;
        undo_.push_back(UndoEntry{UndoEntry::Kind::ChildPop, depth, owner_id, {}, added, false});
        truncated = true;
        break;
      }
    }
    if (truncated) mark_parent_truncated(owner_id, depth);
  }
  if (is_last) erase_collect(collect_id);
}

void ProofRecorder::on_collect_finish(std::uint64_t collect_id) {
  const auto it = collects_.find(collect_id);
  if (it == collects_.end()) return;
  it->second.collecting = false;
  it->second.pending_failures.clear();
  it->second.pending_truncated = false;
}

void ProofRecorder::on_collect_discard(std::uint64_t collect_id, bool failed) {
  const auto it = collects_.find(collect_id);
  if (it == collects_.end()) {
    erase_collect(collect_id);
    return;
  }
  CollectSession session = std::move(it->second);
  collects_.erase(it);
  while (!active_collects_.empty() && collects_.find(active_collects_.back().second) == collects_.end()) {
    active_collects_.pop_back();
  }
  if (failed && session.collecting) flush_collect_failures(session);
}

void ProofRecorder::handle_call(Machine::Impl& machine, std::size_t box_index) {
  prune_frames_from(box_index);
  const std::uint64_t id = machine.stack[box_index].next;
  const Goal goal = read_goal(machine, machine.stack[box_index].redo_goal);
  const auto [predicate, builtin] = resolve_pred(machine, goal.module, goal.name, goal.arity);
  ActiveFrame frame;
  frame.box_index = box_index;
  frame.parent_id = find_parent_id(machine, box_index);
  const auto parent_it = frame.parent_id == 0 ? frames_.end() : frames_.find(frame.parent_id);
  const ActiveFrame* parent_ptr = parent_it == frames_.end() ? nullptr : &parent_it->second;
  frame.negation_depth = compute_negation_depth(machine, box_index, parent_ptr);
  if (predicate != nullptr) {
    frame.target_pred = TargetPred{predicate->module, predicate->name, predicate->arity};
  }
  frame.goal_at_call = debug_goal_text(machine, box_index, nullptr, kProofGoalDepth);
  if (builtin && machine.atoms.name(*builtin) == "\\+" && goal.arity == 1) {
    frame.is_negation = true;
    frame.meta.predicate = "\\+/1";
    frame.meta.kind = "negation";
  } else if (builtin && predicate == nullptr) {
    frame.is_builtin = true;
    frame.meta.predicate = indicator_text(machine, machine.system_module, *builtin, goal.arity);
    frame.meta.kind = "builtin";
  } else if (predicate != nullptr && is_library_module(machine, predicate->module)) {
    frame.meta.is_library = true;
    frame.meta.predicate = indicator_text(machine, predicate->module, predicate->name, predicate->arity);
    frame.meta.kind = "library";
  } else if (predicate != nullptr) {
    frame.meta.predicate = indicator_text(machine, predicate->module, predicate->name, predicate->arity);
    frame.meta.kind = "rule";
  } else {
    frame.meta.predicate = indicator_text(machine, goal.module, goal.name, goal.arity);
    frame.meta.kind = "rule";
  }
  // トップダウン（Call 順）にノード予算を確保し、上限到達時も根側の先祖連鎖が必ず残るようにする。
  if (!(frame.is_builtin && !include_builtins_)) {
    if (parent_ptr != nullptr && parent_ptr->suppressed) {
      frame.suppressed = true;
    } else if (node_count_ < max_proof_nodes_) {
      ++node_count_;
      frame.reserved = true;
    } else {
      frame.suppressed = true;
      mark_parent_truncated(frame.parent_id, machine.stack.size());
    }
  }
  active_boxes_.emplace_back(box_index, id);
  frames_[id] = std::move(frame);
}

void ProofRecorder::on_clause(Machine::Impl& machine, const Predicate& predicate, std::size_t clause_pos) {
  const std::uint64_t id = find_top_box_id(machine);
  if (id == 0) return;
  const auto it = frames_.find(id);
  if (it == frames_.end() || it->second.meta.is_library) return;
  // 箱が開かない内側ゴール（Lib:(G1, G2) や組込内部の述語）で外側フレームのメタ情報を上書きしない。
  const TargetPred entered{predicate.module, predicate.name, predicate.arity};
  if (!it->second.target_pred || *it->second.target_pred != entered) return;
  const bool lib = is_library_module(machine, predicate.module);
  const std::size_t ordinal = lib ? 0 : live_clause_ordinal(predicate, clause_pos);
  // 診断用の節進入履歴は max_proof_nodes 超過や RestoreMeta 巻戻しに左右されず単調に保持する。
  if (diagnose_mode_ && !lib) {
    it->second.diag_entered_any_clause = true;
    it->second.diag_last_clause = ordinal;
  }
  if (it->second.suppressed) return;
  undo_.push_back(UndoEntry{UndoEntry::Kind::RestoreMeta, machine.stack.size(), id, it->second.meta, 0, false});
  FrameMeta& meta = it->second.meta;
  if (lib) {
    meta.is_library = true;
    meta.predicate = indicator_text(machine, predicate.module, predicate.name, predicate.arity);
    meta.kind = "library";
    meta.clause_index = 0;
    return;
  }
  meta.predicate = indicator_text(machine, predicate.module, predicate.name, predicate.arity);
  meta.clause_index = ordinal;
  const bool is_fact = clause_pos < predicate.clauses.size() && predicate.clauses[clause_pos].body &&
                       predicate.clauses[clause_pos].body->tag == IrTag::True;
  meta.kind = is_fact ? "fact" : "rule";
}

std::size_t ProofRecorder::absorb_deterministic_undo(std::size_t depth) {
  std::size_t absorbed = 0;
  while (!undo_.empty() && undo_.back().depth >= depth) {
    if (undo_.back().kind == UndoEntry::Kind::ChildPop) absorbed += undo_.back().node_delta;
    undo_.pop_back();
  }
  return absorbed;
}

void ProofRecorder::handle_exit(Machine::Impl& machine, std::size_t box_index) {
  const std::uint64_t id = machine.stack[box_index].next;
  const auto it = frames_.find(id);
  if (it == frames_.end()) return;
  const bool deterministic = box_index + 1 == machine.stack.size();
  ActiveFrame& frame = it->second;
  if ((frame.is_builtin && !include_builtins_) || frame.suppressed) {
    // 非表示組込・予算外フレームは undo_（親の RestoreTruncated を含む）を触らずフレームだけ解放する。
    if (deterministic) erase_frame(id);
    return;
  }
  const std::uint64_t parent_id = frame.parent_id;
  ProofNode node;
  node.goal = debug_goal_text(machine, box_index, nullptr, kProofGoalDepth);
  node.predicate = frame.meta.predicate;
  node.kind = frame.meta.kind;
  node.clause = frame.meta.clause_index;
  node.truncated = frame.truncated;
  // Call 時に予約済みの 1 枠を親へ渡す ProofNode に移譲するため、node_count_ は増減しない。
  frame.reserved = false;
  std::size_t delta = 1;
  if (deterministic) {
    delta += absorb_deterministic_undo(box_index + 1);
    node.children = std::move(frame.children);
    erase_frame(id);
  } else {
    node.children = frame.children;
  }
  children_of(parent_id).push_back(std::move(node));
  undo_.push_back(UndoEntry{UndoEntry::Kind::ChildPop, machine.stack.size(), parent_id, {}, delta, false});
}

void ProofRecorder::handle_redo(Machine::Impl& machine, std::size_t box_index) {
  const std::uint64_t id = machine.stack[box_index].next;
  const auto it = frames_.find(id);
  if (it == frames_.end()) return;
  ActiveFrame& frame = it->second;
  if ((frame.is_builtin && !include_builtins_) || frame.suppressed || frame.reserved) return;
  // 非決定的 Exit で親の ProofNode へ移譲した 1 枠は直前の on_rewind で回収済みなので再予約する。
  if (node_count_ < max_proof_nodes_) {
    ++node_count_;
    frame.reserved = true;
  } else {
    frame.suppressed = true;
    mark_parent_truncated(frame.parent_id, machine.stack.size());
  }
}

void ProofRecorder::on_port(Machine::Impl& machine, DebugPort port, std::size_t box_index, const Cell* ball) {
  switch (port) {
    case DebugPort::Call: handle_call(machine, box_index); break;
    case DebugPort::Exit: handle_exit(machine, box_index); break;
    case DebugPort::Redo: handle_redo(machine, box_index); break;
    case DebugPort::Fail: handle_fail(machine, box_index); break;
    case DebugPort::Exception: handle_exception(machine, box_index, ball); break;
  }
}

void ProofRecorder::on_trim(std::size_t stack_size) {
  for (auto it = undo_.rbegin(); it != undo_.rend() && it->depth > stack_size; ++it) {
    it->depth = stack_size;
  }
  prune_frames_from(stack_size);
  prune_collects_from(stack_size);
}

void ProofRecorder::on_rewind(std::size_t stack_size) {
  while (!undo_.empty() && undo_.back().depth >= stack_size) {
    UndoEntry entry = std::move(undo_.back());
    undo_.pop_back();
    if (entry.kind == UndoEntry::Kind::ChildPop) {
      if (entry.target_id == 0) {
        if (!root_children_.empty()) root_children_.pop_back();
      } else if (auto it = frames_.find(entry.target_id); it != frames_.end()) {
        if (!it->second.children.empty()) it->second.children.pop_back();
      }
      node_count_ -= std::min(node_count_, entry.node_delta);
    } else if (entry.kind == UndoEntry::Kind::RestoreTruncated) {
      if (entry.target_id == 0) root_truncated_ = entry.prev_truncated;
      else if (auto it = frames_.find(entry.target_id); it != frames_.end()) it->second.truncated = entry.prev_truncated;
    } else if (auto it = frames_.find(entry.target_id); it != frames_.end()) {
      it->second.meta = std::move(entry.prev_meta);
    }
  }
  prune_frames_from(stack_size);
  prune_collects_from(stack_size);
}

void ProofRecorder::collect_used(const std::vector<ProofNode>& nodes, std::vector<std::string>& facts,
                                 std::vector<std::string>& rules) const {
  std::vector<const ProofNode*> stack;
  for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) stack.push_back(&*it);
  while (!stack.empty()) {
    const ProofNode* node = stack.back();
    stack.pop_back();
    if (node->kind == "fact") push_unique(facts, node->goal);
    else if (node->kind == "rule" && node->clause > 0) {
      push_unique(rules, node->predicate + "#" + std::to_string(node->clause));
    }
    for (auto it = node->children.rbegin(); it != node->children.rend(); ++it) stack.push_back(&*it);
  }
}

JsonValue ProofRecorder::snapshot_proof_json(std::string_view query_text) const {
  ProofNode root;
  root.goal = std::string{query_text};
  root.predicate = "query";
  root.kind = "query";
  root.children = root_children_;
  root.truncated = root_truncated_;
  return node_to_json(root);
}

JsonValue ProofRecorder::facts_used_json() const {
  std::vector<std::string> facts;
  std::vector<std::string> rules;
  collect_used(root_children_, facts, rules);
  JsonValue out = JsonValue::array();
  for (const auto& f : facts) out.push(f);
  return out;
}

JsonValue ProofRecorder::rules_used_json() const {
  std::vector<std::string> facts;
  std::vector<std::string> rules;
  collect_used(root_children_, facts, rules);
  JsonValue out = JsonValue::array();
  for (const auto& r : rules) out.push(r);
  return out;
}

}  // namespace mosa::mcp
