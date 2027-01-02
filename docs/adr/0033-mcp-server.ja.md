[English](0033-mcp-server.md) | 日本語

状態: 承認済み（2027-01-02）。

## 背景

自然言語翻訳と決定論的 Prolog 演繹の役割分担に沿って LLM エージェントの「検証可能な推論の監査役」を務めるため、Mosa Prolog に MCP（Model Context Protocol）サーバが必要になった。
外部依存ゼロの C++20 単一バイナリ方針を守りつつ、stdout 汚染、無限ループ、意図しないファイル副作用を防ぐ必要がある。

## 決定

`libmosa` にリンクする独立した C++20 バイナリ `mosa-mcp`（stdio 上の改行区切り JSON-RPC 2.0）を追加し、ISO Prolog 直接入力（UTF-8・日本語対応）と毎回クリーンな `Machine` によるステートレス実行で `check_kb` / `reason` / `diagnose` / `what_if` を提供する。
`Machine::Impl` にはオプトインの推論ステップ上限、標準ストリームの差し替え先、サンドボックス制御（`disable_stdin`、`sandbox_no_open`、`sandbox_no_file_load`、`allowed_read_dirs`）、およびスタック深さ連動アンドゥで厳密な証明木と失敗診断を取る `DebugBox` 向け `TraceObserver` フックのみを追加する。

## 捨てた案

公式 MCP SDK を使う Python / TypeScript 外部ラッパー: 実行時依存が増え、3 OS で外部依存ゼロの単体配布という方針に反する。
`clause/2` ベースの Prolog メタインタプリタ: 静的述語、カット、モジュール修飾、標準ライブラリ呼び出しをそのまま忠実に扱えない。
独自の中間論理言語（Euclid-IR 等）: ISO 準拠と、日本語で書かれた Prolog 規則を専門家が直接監査できるという Mosa Prolog の強みを損なう。

## 影響

`mosa` / `mosac` / `mosatest` の通常実行は `step_limit == 0` と `trace_observer == nullptr` を見るだけで、意味論、性能、`sizeof(Entry)`（ADR 0032）を変えない。
`mosa-mcp` は macOS・Linux・Windows で単体実行ファイルとして配布でき、決定論的な答え・証明木・失敗診断・反実仮想の比較を安全に返せる。
