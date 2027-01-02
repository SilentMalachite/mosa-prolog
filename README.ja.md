[English](README.md) | 日本語

# Mosa Prolog

[![CI](https://github.com/SilentMalachite/mosa-prolog/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/SilentMalachite/mosa-prolog/actions/workflows/ci.yml)
[![ISO conformance](https://img.shields.io/endpoint?url=https%3A%2F%2Fraw.githubusercontent.com%2FSilentMalachite%2Fmosa-prolog%2Fmain%2Fdocs%2Fconformance.json)](https://github.com/SilentMalachite/mosa-prolog/blob/main/docs/conformance.md)
[![Version](https://img.shields.io/badge/version-0.7.0-blue)](CHANGELOG.ja.md)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE)

この文書は [英語版](README.md) の日本語訳です。食い違うときは英語版に従います。

Mosa Prolog は、C++20 で実装された ISO/IEC 13211-1 準拠の Prolog 処理系です。

- **`mosa`** — 対話型（REPL）およびファイル実行に対応した Prolog インタプリタ
- **`mosac`** — Prolog プログラムを C++20 経由で単独の実行ファイルへコンパイル
- **`mosa-mcp`** — 決定論的推論と証明木を提供する単体の Model Context Protocol（MCP）サーバ
- **UTF-8・日本語対応** — 日本語のアトム名・変数名と日本語メッセージに対応

## インストール

[Releases ページ](https://github.com/SilentMalachite/mosa-prolog/releases) から Mosa Prolog 0.7.0 のパッケージをダウンロードしてください。

| OS | パッケージ | 動作環境 |
| --- | --- | --- |
| macOS（Apple Silicon） | `mosa-0.7.0-macos-arm64.tar.gz` | macOS 26 以降 |
| Linux（x86_64） | `mosa-0.7.0-linux-x86_64.tar.gz` | Ubuntu 24.04 相当以降の glibc |
| Windows（x64） | `mosa-0.7.0-windows-x86_64.zip` | Windows 10 22H2 以降 / Windows 11（Smart App Control 無効） |

アーカイブを展開し、中の `bin` フォルダを `PATH` に追加します。パッケージには署名がないため、展開・`PATH` 設定・macOS の隔離属性解除や Windows の SmartScreen への対処などの詳しい手順は [マニュアル第 2 章](docs/manual/ja/02-install.md) を参照してください。

`mosa` の実行に外部依存は不要です。C++20 コンパイラが必要なのは `mosac` だけです。

### 試してみる

```console
$ mosa
?- X = こんにちは.
X = こんにちは.
?- halt.
```

`mosac` で Prolog ファイルを単体の実行ファイルにコンパイルできます（日本語の変数は `_変数` のように下線で始めます）。

```prolog
% hello.pl
:- initialization(main, main).
挨拶(_名前) :- write('こんにちは、'), write(_名前), write('！'), nl.
main :- 挨拶(世界).
```

```console
$ mosac build hello.pl -o hello
$ ./hello
こんにちは、世界！
```

生成された実行ファイルは `mosa` や C++ コンパイラなしで単体動作します。

## ソースからビルドする

Git、CMake 3.25 以上、Ninja（macOS・Linux）、および C++20 コンパイラ（Apple Clang 17、GCC 13 以上、Clang 17 以上、または MSVC 2022 v17.8 以上）が必要です。

macOS では `xcode-select --install` と `brew install cmake ninja`、Ubuntu 24.04 では `sudo apt update && sudo apt install git g++ cmake ninja-build` で必要なツールが入ります。

### ビルドとテスト

```sh
git clone https://github.com/SilentMalachite/mosa-prolog.git
cd mosa-prolog
cmake --preset macos-clang
cmake --build --preset macos-clang
ctest --preset macos-clang
```

OS に応じて `macos-clang`、`linux-gcc`、`linux-clang`、`windows-msvc` のいずれかを指定してください。実行ファイルは `build/`（Windows では `build/Release/`）に出力されます。

## MCP サーバ（`mosa-mcp`）

`mosa-mcp` は、Mosa Prolog を外部依存ゼロの **Model Context Protocol（MCP）** サーバ（stdio 上の改行区切り JSON-RPC 2.0）として公開する単体実行ファイルです。各呼び出しはステップ数・ヒープ上限付きのクリーンなサンドボックス `Machine` 上でステートレスに実行され、決定論的な判定結果と厳密な証明木を返します。

| ツール | 役割 |
| --- | --- |
| `check_kb` | 構文エラー、シングルトン変数（日本語の `_変数` を含む）、未定義呼び出し、未定義 export を検査 |
| `reason` | クエリを決定論的に証明し、束縛・`false`・厳密な証明木（`facts_used`・`rules_used`）を返却 |
| `diagnose` | 成立根拠（`why`）または不成立の理由（`why_not` / `what_needs`: 不足事実・未定義述語・否定による阻害）を診断 |
| `what_if` | 元の知識ベースを汚さず、仮の追加・削除・置換（`add_clauses` / `remove_clauses` / `remove_predicates` / `replace_clauses`）の前後を比較 |

```json
{
  "mcpServers": {
    "mosa-prolog": {
      "command": "mosa-mcp",
      "args": ["--heap-max", "64", "--max-steps", "100000"]
    }
  }
}
```

`kb_file` によるファイル読み込みを許可する場合は `--allow-dir <ディレクトリ>`（複数指定可）を渡します。`open/3,4` によるファイル操作、および許可ディレクトリと標準ライブラリ外の読み込みは無効化されています。

## パフォーマンス

Apple M1 Max（macOS 27.3、Apple Clang 21.0.0、Release ビルド）で、`mosa 0.5.6`（ADR 0032 適用版）と `SWI-Prolog 11.0.3`（`swipl -q -O`）をウォームアップ 1 回＋本計測 5 回の中央値（壁時計 ms）で比較した結果です。`mosac` は事前ビルド済み Release 実行ファイルの実行時間（コンパイル時間除外）です。

| ベンチマーク | `mosac` (ms) | `swipl -O` (ms) | `mosa` (ms) |
| --- | ---: | ---: | ---: |
| `nrev` | 152 | 142 | 2202 |
| `queens` | 141 | 132 | 1912 |
| `zebra` | 672 | 233 | 1542 |
| `tak` | 78 | 73 | 1060 |
| `deriv` | 86 | 88 | 713 |
| `crypt` | 58 | 88 | 949 |
| `bigint` | 2161 | 74 | 2134 |

`mosac` は起動が速く（`nrev` `N=1` で 4 ms 対 22 ms）、`crypt`（58 ms 対 88 ms、1.5 倍）で `swipl -O` を上回り、`deriv`（86 ms 対 88 ms、1.0 倍）で並び、`tak`・`queens`・`nrev` でも約 1 割差に収まる一方、`zebra` では WAM ベースの `swipl -O` が高速で、`bigint` は外部依存ゼロの自前実装と GMP の差が表れています。詳細な計測条件、GC メモリ安定性、v0.5.2 ディスパッチ計測、再現手順は [ベンチマーク](docs/bench.ja.md) を参照してください。

## ドキュメント

- [マニュアル](docs/manual/ja/README.md)（[English](docs/manual/en/README.md)） — 入門、日本語での記述、`mosac`、デバッガ、リファレンス
- [CHANGELOG](CHANGELOG.ja.md) — リリースノートと既知の制限
- [仕様書](docs/SPEC.ja.md) — 言語仕様とアーキテクチャ
- [ベンチマーク](docs/bench.ja.md) — 最大 16.9 倍など、`mosa` と `mosac` の性能比較と GC メモリ安定性
- [適合性](docs/conformance.md)・[インタプリタ／コンパイラ一致報告](docs/agreement.md) — ISO 99.3% 準拠、インタプリタと `mosac` の差分テスト不一致ゼロ（7,763/7,763）

## ライセンス

Apache-2.0 です。詳細は [`LICENSE`](LICENSE) と [`NOTICE`](NOTICE) を参照してください。
