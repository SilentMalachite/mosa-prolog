#pragma once

// lgt_exec.cpp と lgt_exec_env.cpp の内部共有ヘッダ。テストランナーの外には出さない。
// lgt_exec.cpp が 800 行上限に近づいたため環境操作・結果判定を分離した。

#include "lgt_io.hpp"
#include "lgt_prog.hpp"
#include "internal.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace mosa::lgt_exec {

// Throw は例外か halt で止まったこと。どちらかは env.stop が持つ。halt を No にすると、false と all の試験が
// 失敗と数えて通る（レビュー H-36）。
enum class Tri { Ok, No, Abort, Throw, Dead };

// 名前と値の字面。cleanup(Goal) に貼る束縛（LgtEnd::kept）も同じ形で返す。
using Saved = LgtValue;

struct Env {
  Tri tri = Tri::No;
  bool live = false;
  std::vector<Binding> bindings;
  std::vector<Saved> saved;
  // 次の query がヒープを捨てる前の束縛全体。項をまたぐ同じ変数を 1 つの _GN で残す。
  std::string bundle;
  std::vector<std::string> bundle_names;
  std::string note;
  Stop stop;
  const LgtIo* io = nullptr;
  // ^^ が束縛した変数の名前。本体の最後に saved の字面から読み直す。
  std::vector<std::string> minted;
};

[[nodiscard]] Tri stopped(StopKind kind);
[[nodiscard]] Tri scratch_tri(LgtScratchKind kind);
void remember_saved(std::vector<Saved>& saved, std::string name, std::string term);
[[nodiscard]] const Saved* find_saved(const std::vector<Saved>& saved, std::string_view name);
[[nodiscard]] std::string goal_with_saved(Machine& machine, std::string_view goal, const std::vector<Saved>& saved);
void restore_saved(Machine& machine, Env& env);
void snapshot_bundle(Machine& machine, Env& env);
void rehydrate_bindings(Machine& machine, Env& env);
void remember_stop(Machine& machine, const Stop& stop, Env& env);
void remember_all(Machine& machine, const Stop& stop, Env& env);
void forget_marker(Env& env, const std::string& marker);
[[nodiscard]] bool marker_says_else(const Machine& machine, const Env& env, const std::string& marker);
void set_binding(std::vector<Binding>& bindings, const std::string& name, Cell value);
void remember_super(Machine& machine, const LgtSuper& ran, Env& env);
[[nodiscard]] LgtEnd from_env(Machine& machine, LgtWant want, Env& env);

}  // namespace mosa::lgt_exec
