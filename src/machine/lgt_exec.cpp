// 本体は機械で実行する。特殊な呼び出しだけを関数子で拾う。文字列の部分一致では分けない。
// assertion の失敗は、結果が false でも合格にしない。選言のもう片方は試す。
// 本体の項を木にするのは lgt_build.cpp、環境操作と結果変換は lgt_exec_env.cpp。
// 深い連言・選言・if 連鎖でも 1 MiB スタックで溢れないよう、明示フレームスタックで反復実行する（BUG-12C）。

#include "lgt_exec_priv.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa {
namespace {

using NodeKind = LgtNodeKind;
using Node = LgtNode;
using Prog = LgtProg;
using lgt_exec::Env;
using lgt_exec::Saved;
using lgt_exec::Tri;

struct ExecSnap {
  bool live = false;
  std::string bundle;
  std::vector<std::string> names;
  std::vector<Saved> saved;
};

enum class FrameKind {
  Exec,
  AfterAssert,
  AfterDisjLeft,
  AfterElse,
  AfterIfCond,
  AfterSoftCond,
  AfterThenFirst,
  RetryRight,
  DisjThen,
  AfterDisjThenLeft,
  AfterDisjThenRight,
  AfterForallStep,
};

struct ExecFrame {
  FrameKind kind = FrameKind::Exec;
  int node = -1;
  int rest = -1;
  bool flag = false;
  std::string note;
  std::unique_ptr<ExecSnap> snap;
};

const Node* node_at(const Prog& prog, int index) {
  if (index < 0 || static_cast<std::size_t>(index) >= prog.nodes.size()) return nullptr;
  return &prog.nodes[static_cast<std::size_t>(index)];
}

// 節点の下に、束縛を作るか利用者とライブラリの述語を呼ぶ節点（query の字面、^^、forall/2 の生成側）があるか。
// assertion/1,2 と variant/2 などの判定は、結果の成否だけを見る。
bool may_bind(const Prog& prog, int root) {
  std::vector<int> todo{root};
  while (!todo.empty()) {
    const Node* node = node_at(prog, todo.back());
    todo.pop_back();
    if (node == nullptr) continue;
    if (node->kind == NodeKind::Assert || node->kind == NodeKind::Variant || node->kind == NodeKind::Subsumes ||
        node->kind == NodeKind::Approx) {
      continue;
    }
    if (node->kind == NodeKind::Conj || node->kind == NodeKind::Disj || node->kind == NodeKind::If ||
        node->kind == NodeKind::Soft) {
      todo.push_back(node->other);
      todo.push_back(node->right);
      todo.push_back(node->left);
      continue;
    }
    return true;
  }
  return false;
}

// 選択点を残すと then の失敗で親が条件をやり直す。成功した解だけで then を実行する。then が判定だけなら、外の
// 開いた query（前の member/2 や forall/2 の生成側）を切らない。前は切ったので、後のゴールが失敗しても外へ戻らず、
// forall/2 は残りの解を試さなかった（レビュー RV-I01）。then が束縛しうるときは前と同じく主の機械で動かし、外の
// query は切れる。開いたままだと then はスクラッチで動き、束縛も持ち帰らず、ライブラリの述語も無い（open-items）。
void after_condition(const Prog& prog, int then, bool live, Env& env) {
  env.live = live && env.live && !may_bind(prog, then);
}

void exec_plain(Machine& machine, const Node& node, Env& env) {
  // 既に解を開いているときは query しない。選択点が消える。
  if (env.live) {
    const LgtScratch ran = lgt_scratch_run(machine, node.text, env.bindings);
    env.tri = lgt_exec::scratch_tri(ran.kind);
    if (ran.kind == LgtScratchKind::Stopped) env.stop = ran.stop;
    return;
  }
  const std::string text = lgt_exec::goal_with_saved(machine, node.text, env.saved);
  lgt_exec::snapshot_bundle(machine, env);
  const LgtStep step = lgt_ask(machine, text + full_stop_after(text));
  env.stop = step.stop;
  if (step.dead) {
    env.tri = Tri::Dead;
    return;
  }
  if (step.stop.kind == StopKind::Success) {
    lgt_exec::remember_all(machine, step.stop, env);
    env.tri = Tri::Ok;
    return;
  }
  env.live = false;
  env.tri = lgt_exec::stopped(step.stop.kind);
  if (env.tri == Tri::No) lgt_exec::rehydrate_bindings(machine, env);
}

void exec_check(Machine& machine, const Node& node, Env& env) {
  std::string note;
  env.tri = lgt_check_text(machine, node.text, env.bindings, note) ? Tri::Ok : Tri::No;
}

void exec_super(Machine& machine, const Node& node, Env& env) {
  if (!node.note.empty() || env.io == nullptr) {
    env.note = node.note.empty() ? "^^/1" : node.note;
    env.tri = Tri::Abort;
    return;
  }
  // 前のゴールが束縛した変数を渡す。字面の Path のままだと create が失敗する。
  const std::string text = lgt_exec::goal_with_saved(machine, node.text, env.saved);
  const LgtSuper ran = lgt_run_super(machine, *env.io, text);
  if (ran.kind == LgtSuperKind::Unknown) {
    env.note = ran.note.empty() ? "^^/1" : ran.note;
    env.tri = Tri::Abort;
    return;
  }
  if (ran.kind != LgtSuperKind::Ok) {
    env.tri = Tri::No;
    return;
  }
  lgt_exec::remember_super(machine, ran, env);
  env.tri = Tri::Ok;
}

void scratch_end(const LgtScratch& ran, Env& env) {
  env.tri = lgt_exec::scratch_tri(ran.kind);
  if (ran.kind == LgtScratchKind::Stopped) env.stop = ran.stop;
}

void push_else(std::vector<ExecFrame>& frames, int right, Tri first, Env& env) {
  // first が Abort のときだけ後処理が必要。それ以外は note も消して末尾最適化し、深い選言を O(1) フレームに保つ。
  if (first == Tri::Abort) {
    frames.push_back(ExecFrame{FrameKind::AfterElse, -1, -1, true, std::move(env.note), {}});
  }
  env.note.clear();
  frames.push_back(ExecFrame{FrameKind::Exec, right, -1, false, {}, {}});
}

// 枝がまた選言なら、その枝も後ろと組にして試す。(A ; B ; C) は A ; (B ; C) で、後ろが失敗しても C を試す（R-M12）。
void push_branch(std::vector<ExecFrame>& frames, const Prog& prog, int branch, int rest, bool owner) {
  const Node* node = node_at(prog, branch);
  if (node != nullptr && node->kind == NodeKind::Disj) {
    frames.push_back(ExecFrame{FrameKind::DisjThen, branch, rest, false, {}, {}});
    return;
  }
  frames.push_back(ExecFrame{FrameKind::AfterThenFirst, -1, rest, owner, {}, {}});
  frames.push_back(ExecFrame{FrameKind::Exec, branch, -1, false, {}, {}});
}

// else にだけランナー目標がある (C -> T ; E)（lgt_build.cpp の build_pick）。
void exec_pick(Machine& machine, std::vector<ExecFrame>& frames, const Node& node, Env& env) {
  if (env.live) {
    // 開いた query があるとスクラッチで (C -> T) と C を順に試す。
    const LgtScratch whole = lgt_scratch_run(machine, node.arrow, env.bindings);
    if (whole.kind != LgtScratchKind::No) return scratch_end(whole, env);
    const LgtScratch cond = lgt_scratch_run(machine, node.cond, env.bindings);
    if (cond.kind == LgtScratchKind::Ok) {
      env.tri = Tri::No;
      return;
    }
    if (cond.kind != LgtScratchKind::No) return scratch_end(cond, env);
    return push_else(frames, node.other, Tri::No, env);
  }
  lgt_exec::forget_marker(env, node.marker);
  exec_plain(machine, node, env);
  if (env.tri != Tri::Ok) return;
  const bool otherwise = lgt_exec::marker_says_else(machine, env, node.marker);
  lgt_exec::forget_marker(env, node.marker);
  if (otherwise) push_else(frames, node.other, Tri::No, env);
}

void advance_forall(Machine& machine, std::vector<ExecFrame>& frames, int action, const LgtStep& step,
                    std::unique_ptr<ExecSnap> snap, Env& env) {
  env.stop = step.stop;
  if (step.dead) {
    env.tri = Tri::Dead;
    return;
  }
  if (step.stop.kind == StopKind::Failure) {
    env.live = false;
    env.tri = Tri::Ok;
    env.bundle = std::move(snap->bundle);
    env.bundle_names = std::move(snap->names);
    lgt_exec::rehydrate_bindings(machine, env);
    return;
  }
  if (step.stop.kind != StopKind::Success) {
    env.tri = lgt_exec::stopped(step.stop.kind);
    return;
  }
  env.live = true;
  env.bindings = step.stop.bindings;
  lgt_exec::restore_saved(machine, env);
  frames.push_back(ExecFrame{FrameKind::AfterForallStep, action, -1, false, {}, std::move(snap)});
  frames.push_back(ExecFrame{FrameKind::Exec, action, -1, false, {}, {}});
}

// forall/2 は \+ (Cond, \+ Action) なので、生成側は前の束縛を見て動き、終わったら前の束縛へ戻す。
void start_forall(Machine& machine, std::vector<ExecFrame>& frames, const Prog& prog, const Node& node, Env& env) {
  const Node* generator = node_at(prog, node.left);
  // ランナー目標を含む生成側は解を並べられない。前は失敗にしたので、false の試験が偽合格した（レビュー M-49）。
  if (generator == nullptr || generator->kind != NodeKind::Plain) {
    env.note = "unsupported";
    env.tri = Tri::Abort;
    return;
  }
  const std::string text = lgt_exec::goal_with_saved(machine, generator->text, env.saved);
  lgt_exec::snapshot_bundle(machine, env);
  auto snap = std::make_unique<ExecSnap>(ExecSnap{false, env.bundle, env.bundle_names, {}});
  const LgtStep step = lgt_ask(machine, text + full_stop_after(text));
  advance_forall(machine, frames, node.right, step, std::move(snap), env);
}

void step_exec(Machine& machine, std::vector<ExecFrame>& frames, const Prog& prog, int index, Env& env) {
  const Node* node = node_at(prog, index);
  if (node == nullptr) {
    env.tri = Tri::No;
    return;
  }
  switch (node->kind) {
    case NodeKind::Plain: exec_plain(machine, *node, env); return;
    case NodeKind::Conj: push_branch(frames, prog, node->left, node->right, !env.live); return;
    case NodeKind::Disj:
      frames.push_back(ExecFrame{FrameKind::AfterDisjLeft, -1, node->right, false, {}, {}});
      frames.push_back(ExecFrame{FrameKind::Exec, node->left, -1, false, {}, {}});
      return;
    case NodeKind::If:
      frames.push_back(ExecFrame{FrameKind::AfterIfCond, -1, node->right, env.live, {}, {}});
      frames.push_back(ExecFrame{FrameKind::Exec, node->left, -1, false, {}, {}});
      return;
    case NodeKind::Soft:
      frames.push_back(ExecFrame{FrameKind::AfterSoftCond, node->right, node->other, env.live, {}, {}});
      frames.push_back(ExecFrame{FrameKind::Exec, node->left, -1, false, {}, {}});
      return;
    case NodeKind::Pick: exec_pick(machine, frames, *node, env); return;
    case NodeKind::Assert:
      frames.push_back(ExecFrame{FrameKind::AfterAssert, -1, -1, false, node->note, {}});
      frames.push_back(ExecFrame{FrameKind::Exec, node->left, -1, false, {}, {}});
      return;
    case NodeKind::Forall: start_forall(machine, frames, prog, *node, env); return;
    case NodeKind::Super: exec_super(machine, *node, env); return;
    case NodeKind::Variant:
    case NodeKind::Subsumes:
    case NodeKind::Approx: exec_check(machine, *node, env); return;
  }
}

void step_disj_then(Machine& machine, std::vector<ExecFrame>& frames, const Prog& prog, ExecFrame& frame, Env& env) {
  if (frame.kind == FrameKind::DisjThen) {
    const Node* node = node_at(prog, frame.node);
    if (node == nullptr) {
      env.tri = Tri::No;
      return;
    }
    const bool live = env.live;
    lgt_exec::snapshot_bundle(machine, env);
    auto snap = std::make_unique<ExecSnap>(ExecSnap{live, env.bundle, env.bundle_names, env.saved});
    frames.push_back(ExecFrame{FrameKind::AfterDisjThenLeft, node->right, frame.rest, !live, {}, std::move(snap)});
    push_branch(frames, prog, node->left, frame.rest, !live);
    return;
  }
  if (frame.kind == FrameKind::AfterDisjThenLeft) {
    const Tri first = env.tri;
    if (first == Tri::Ok || first == Tri::Dead || first == Tri::Throw) return;
    std::string note = first == Tri::Abort ? std::move(env.note) : std::string{};
    env.note.clear();
    // A の中の forall/2 は開いた query を置き換える（open-items）。尽きた query を live に戻して問い直さない。
    env.live = frame.snap->live && env.live;
    env.bundle = std::move(frame.snap->bundle);
    env.bundle_names = std::move(frame.snap->names);
    env.saved = std::move(frame.snap->saved);
    lgt_exec::rehydrate_bindings(machine, env);
    if (env.tri == Tri::Dead) return;
    if (first == Tri::Abort) {
      frames.push_back(ExecFrame{FrameKind::AfterDisjThenRight, -1, -1, true, std::move(note), {}});
    }
    push_branch(frames, prog, frame.node, frame.rest, frame.flag);
    return;
  }
  // AfterDisjThenRight: take_else と違い、右が Abort の場合は右の note を空でも上書きしない。
  if (env.tri == Tri::Ok) {
    env.note.clear();
    return;
  }
  if (env.tri == Tri::Dead || env.tri == Tri::Throw) return;
  if (frame.flag || env.tri == Tri::Abort) {
    if (env.tri != Tri::Abort) env.note = std::move(frame.note);
    env.tri = Tri::Abort;
    return;
  }
  env.tri = Tri::No;
}

void step_retry(Machine& machine, std::vector<ExecFrame>& frames, int rest, Env& env) {
  if (env.tri != Tri::No || !env.live) return;
  const LgtStep step = lgt_again(machine);
  env.stop = step.stop;
  if (step.dead) {
    env.tri = Tri::Dead;
    return;
  }
  if (step.stop.kind != StopKind::Success) {
    env.live = false;
    env.tri = lgt_exec::stopped(step.stop.kind);
    return;
  }
  // 次の解で束縛の写しと live も書き直す。前は束縛だけを替え、字面の写しが最初の解のまま残った（レビュー M-49）。
  lgt_exec::remember_all(machine, step.stop, env);
  frames.push_back(ExecFrame{FrameKind::RetryRight, -1, rest, false, {}, {}});
  frames.push_back(ExecFrame{FrameKind::Exec, rest, -1, false, {}, {}});
}

void step_after_else(ExecFrame& frame, Env& env) {
  if (env.tri == Tri::Ok) {
    env.note.clear();
    return;
  }
  if (env.tri == Tri::Dead || env.tri == Tri::Throw) return;
  if (frame.flag || env.tri == Tri::Abort) {
    env.tri = Tri::Abort;
    if (env.note.empty()) env.note = std::move(frame.note);
    return;
  }
  env.tri = Tri::No;
}

void step_after_forall(Machine& machine, std::vector<ExecFrame>& frames, ExecFrame& frame, Env& env) {
  if (env.tri != Tri::Ok) {
    if (env.tri == Tri::No || env.tri == Tri::Abort) {
      env.live = false;
      env.bundle = std::move(frame.snap->bundle);
      env.bundle_names = std::move(frame.snap->names);
      lgt_exec::rehydrate_bindings(machine, env);
    }
    return;
  }
  advance_forall(machine, frames, frame.node, lgt_again(machine), std::move(frame.snap), env);
}

void step_frame(Machine& machine, std::vector<ExecFrame>& frames, const Prog& prog, ExecFrame& frame, Env& env) {
  switch (frame.kind) {
    case FrameKind::Exec: step_exec(machine, frames, prog, frame.node, env); return;
    case FrameKind::AfterAssert:
      if (env.tri == Tri::No) {
        env.note = std::move(frame.note);
        env.tri = Tri::Abort;
      }
      return;
    case FrameKind::AfterDisjLeft:
      if (env.tri == Tri::Ok || env.tri == Tri::Dead || env.tri == Tri::Throw) return;
      push_else(frames, frame.rest, env.tri, env);
      return;
    case FrameKind::AfterElse: step_after_else(frame, env); return;
    case FrameKind::AfterIfCond:
      if (env.tri != Tri::Ok) return;
      after_condition(prog, frame.rest, frame.flag, env);
      frames.push_back(ExecFrame{FrameKind::Exec, frame.rest, -1, false, {}, {}});
      return;
    case FrameKind::AfterSoftCond:
      if (env.tri == Tri::Ok) {
        after_condition(prog, frame.node, frame.flag, env);
        frames.push_back(ExecFrame{FrameKind::Exec, frame.node, -1, false, {}, {}});
        return;
      }
      if (env.tri == Tri::Dead || env.tri == Tri::Throw) return;
      push_else(frames, frame.rest, env.tri, env);
      return;
    case FrameKind::AfterThenFirst:
      if (env.tri != Tri::Ok) return;
      // 開いた query のやり直しは、その query を開いた連言だけが行う（レビュー M-49）。
      if (frame.flag && env.live) frames.push_back(ExecFrame{FrameKind::RetryRight, -1, frame.rest, false, {}, {}});
      frames.push_back(ExecFrame{FrameKind::Exec, frame.rest, -1, false, {}, {}});
      return;
    case FrameKind::RetryRight: step_retry(machine, frames, frame.rest, env); return;
    case FrameKind::DisjThen:
    case FrameKind::AfterDisjThenLeft:
    case FrameKind::AfterDisjThenRight: step_disj_then(machine, frames, prog, frame, env); return;
    case FrameKind::AfterForallStep: step_after_forall(machine, frames, frame, env); return;
  }
}

void exec_prog(Machine& machine, const Prog& prog, int root, Env& env) {
  std::vector<ExecFrame> frames;
  frames.push_back(ExecFrame{FrameKind::Exec, root, -1, false, {}, {}});
  while (!frames.empty()) {
    ExecFrame frame = std::move(frames.back());
    frames.pop_back();
    step_frame(machine, frames, prog, frame, env);
  }
}

}  // namespace

LgtEnd lgt_judge_mixed(Machine& machine, std::string_view body, const LgtWant& want, const LgtIo* io) {
  const LgtParsed parsed = lgt_parse_term(machine, body);
  if (!parsed.ok) {
    LgtEnd end;
    end.actual = "unsupported";
    return end;
  }
  Prog prog;
  const int root = lgt_build_node(prog, machine.heap(), machine.operators(), parsed.term, parsed.names);
  Env env;
  env.io = io;
  exec_prog(machine, prog, root, env);
  // 印の query をやり直すと（retry_right）、印がまた束縛と写しに入る。結果の判定と cleanup に渡さない。
  for (const std::string& marker : prog.markers) lgt_exec::forget_marker(env, marker);
  return lgt_exec::from_env(machine, want, env);
}

}  // namespace mosa
