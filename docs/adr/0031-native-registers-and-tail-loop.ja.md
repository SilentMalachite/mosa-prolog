[English](0031-native-registers-and-tail-loop.md) | 日本語

状態: 承認済み（2026-12-08。ネイティブ間呼び出しの呼び出し規約について ADR 0009 を、ルート集合について ADR 0010 を改訂）。ADR 0032 で改訂（2026-12-19）。

## 背景

ADR 0009 のもとでは、ネイティブ述語間の `rt::call_goal` が決定的な末尾再帰呼び出しでも毎回ヒープ上にゴール枠（`kFrameHead + arity` 語）を確保し、不要なヒープ消費と GC を招いていた。
また毎回の起動時に `<proc>_run` ラッパ経由で `rt::regs(m, kUnit)` が `Impl::native_units` を線形走査し、自己末尾再帰も毎歩 `run_loop` トランポリンへ戻っていた。

## 決定

1. O(1) 単位解決: `Impl::native_units` を要素番地不変の `std::deque<rt::UnitState>` と 1 段直引き配列 `native_unit_ptrs` にして実行時 `use_module` 追加時も `const rt::UnitState*` を有効に保ち、`Predicate`・`rt::NativeCall`・`Entry`・`Impl::native_next_unit` に保持して `Ctrl::Native` 語 1 上位 10 ビット（53..62、番兵 `kNativeUnitUnknown = 0x3FFU` 時は枠末尾に生の単位スロット 1 語を追加）に事前シフト済みスロットを埋め込み、`call_native`/`resume_native`/`redo_native` は `Impl::native_regs` を再利用して `NativeProc(Machine::Impl&, Regs&, uint64_t, uint32_t)` へ `rt::Regs&` を直接渡す。
2. 固定引数レジスタと境界 Spill: `Machine::Impl` に 16 引数分のレジスタ群（`native_args[16]`, `native_arity`, `native_name`, `native_module`, `native_cont`, `native_cut`, `native_reg_active`）を置き、アタッチ済み呼び出しのうち `arity <= 16`（`kMaxRegArgs`）・`args.size() == callee.arity`・`!prefers_heap`（`_call` が必ず選択点を積む述語でない）・デバッガ非アクティブ・`pending_cleanups` 空なら `rt::call_goal` が確保ゼロで `ip = rt::kRegFrame` を渡し、`rt::push_alternative`（`entry.heap_mark` より前）・`rt::interpret_clause`・`settle_cleanups`・`park_exec`・`load_once`（`heap_base` 取得前）の境界でのみ標準ヒープゴール枠へ 1 度だけ Spill する（Spill 枠の語 2 は呼び出し先のカット境界を入れ、利用者述語は読まないため意味不変）。
3. GC ルートと有界自己末尾ループ: `visit_roots` は `native_reg_active` が真のときのみ `native_args[0..native_arity)` と `native_cont` を走査し（`Marker::frame` は `kRegFrame` を除外）、`step`・`drop_run`・`backtrack`・`propagate_throw`・`run_aborted`・`settle_cleanups`・`park_exec`・`load_once`・`run_loop` の halt/abort 出口で `native_reg_active` を解除する。`!kTrace`・`!always_pushes_choice` かつ真の末尾位置の同一述語呼び出し（`arity <= 16`）は引数・継続を局所退避後に `rt::can_tail_loop`（予算・GC 閾値・停止/後始末/デバッガ・自身の関数および単位と一致し `!prefers_heap` な呼び先かを検査しメタデータと `cut` を更新）を通れば `goto` 無しで `kTailLoopBudget = 64` 周までループし、不成立時は `rt::call_goal` へ譲る。

## 捨てた案

コンパイル時に決定性だけでヒープ確保を省く案: 他述語からの非決定呼び出しや実行時の `detach_native`/`interpret_clause` フォールバックに対応できないため、実行時境界での統一 Spill を選んだ。
無制限の自己末尾ループや生成 C++ 内の `goto` を使う案: 安全点 GC・`abort_now` 応答性（ADR 0010, 0011）および ADR 0009 の `goto` 禁止に反する。
呼び出しごとにハッシュ表で `native_units` を引き直す案: 解決済みの `Regs&` と不変 `UnitState*` を直接渡す場合に比べて毎歩の探索費用が残る。

## 影響

`arity <= 16` の決定的なネイティブ間呼び出しはゴール枠確保ゼロ・`rt::regs` 線形走査ゼロとなり、自己末尾再帰は 1 回のトランポリン起動あたり最大 64 周連続実行しつつ、GC 安全性・`setup_call_cleanup/3`・デバッガ（`kTrace`）・論理更新ビュー（`detach_native`）を保つ。
`arity >= 17`・モジュール跨ぎ import・組み込み・未アタッチ/動的述語・デバッガ有効時・`pending_cleanups` 存在時は従来どおりヒープゴール枠経路を通る。
ADR 0009（Status と呼び出し規約）、ADR 0010（GC ルート集合）、SPEC 第 6 節（実行モデル・ヒープと GC）に本 ADR への参照を追加し、`native_reg_test`・`native_tail_test`・`codegen_test`・`MOSA_GC_STRESS`・ASan/UBSan・`mosatest --diff` で検証する。
