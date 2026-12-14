# WAMを使わずにC++20で書いたProlog処理系「Mosa Prolog」をSWI-Prologとやり合えるまで高速化した記録

Prolog処理系では、WAM（Warren Abstract Machine）と呼ばれる専用仮想マシンを組むのが定石です。

自作のISO準拠Prolog処理系「Mosa Prolog」（[GitHub](https://github.com/SilentMalachite/mosa-prolog)）では、あえてWAMを採りませんでした。
インタプリタ（`mosa`）とC++20コンパイラ（`mosac`）の両方を、C++20のトランポリン実行モデルで実装しています。

WAMのバイトコードVMとC++コード生成を二重に保守する手間を避け、ランタイムやGC、ISOエラー処理を丸ごと共有したかったためです。

初版から段階的に最適化した結果、`mosatest --bench` でのコンパイル版はインタプリタ比で最大21.3倍になりました。
覆面算（`crypt`）ではSWI-Prolog（`swipl -O`）の2.0倍、リスト反転（`nrev`）でも1.3倍の速度が出ています。

計測に使った [v0.5.5](https://github.com/SilentMalachite/mosa-prolog/tree/v0.5.5) のISO/IEC 13211-1準拠率は99.3%で、インタプリタとコンパイル版の差分テストは7,420件すべて一致しました。処理結果を保ちながら、どこを削って速くしたのかをまとめます。

## ベンチマーク結果

計測環境はApple M1 Max（macOS 27.2.1、Apple Clang 21.0、Releaseビルド）です。
Mosa Prolog v0.5.5とSWI-Prolog 11.0.1（`swipl -q -O`）を、ウォームアップ1回＋本計測5回の中央値で比較しました。

`mosac` は事前ビルド済み単体バイナリの実行時間のみで、コンパイル時間は含みません。

| プログラム | 反復 N | `mosa` (ms) | `mosac` (ms) | `swipl -O` (ms) | `mosa` ÷ `mosac` | `swipl -O` ÷ `mosac` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `nrev` | 20,000 | 2,263 | 114 | 146 | 19.9倍 | 1.3倍 |
| `queens` | 80 | 1,966 | 161 | 134 | 12.2倍 | 0.8倍 |
| `zebra` | 120 | 1,597 | 731 | 239 | 2.2倍 | 0.3倍 |
| `tak` | 100 | 1,076 | 111 | 79 | 9.7倍 | 0.7倍 |
| `deriv` | 30,000 | 737 | 110 | 91 | 6.7倍 | 0.8倍 |
| `crypt` | 300 | 950 | 45 | 89 | 21.1倍 | 2.0倍 |
| `bigint` | 12 | 2,195 | 2,166 | 74 | 1.0倍 | 0.03倍 |
| `nrev`（起動＋検証） | 1 | 5 | 5 | 25 | 1.0倍 | 4.6倍 |

※ 付属の `mosatest --bench` 単独計測では、`crypt` が967 ms → 45 ms（21.3倍）、`nrev` が2,318 ms → 113 ms（20.6倍）です。

手元でも再現できます。

```sh
./tools/bench_compare.sh
```

`mosac` は起動が5 msと軽く、小整数算術や決定性再帰が中心の `crypt`（2.0倍）と `nrev`（1.3倍）で `swipl -O` を上回りました。
`queens`、`deriv`、`tak` も0.7〜0.8倍で並んでいます。

一方、単一化とバックトラックを密に繰り返す `zebra` では `swipl -O` に約3倍の差がつきました。
`bigint` も、外部依存ゼロの自前実装とGMPを使うSWI-Prologの差がそのまま出ています。

## 前提: 64ビットCellとトランポリン方式

Prologの項はすべて64ビットのタグ付き整数 `Cell`（下位3ビットが型タグ）で表します。
$-2^{60}$ から $2^{60}-1$ に収まる61ビット整数は即値のまま扱えるため、ヒープを消費しません。

述語呼び出しにC++の関数再帰を使うと、深い末尾再帰やバックトラックで簡単にスタックがあふれます。
そのため、次の述語・引数・継続先をヒープ上の「ゴール枠」に書き出し、メインループが1ステップずつ進めるトランポリン実行モデルを採りました。

`mosac` の生成コードも同じトランポリン上で動きます。
起動時に元のPrologソースを読み込んだあと、中間表現（IR）のハッシュ値が一致する静的述語だけをC++関数へ差し替える仕組みです。
実行中に `consult/1` で書き換われば差し替えを解除してインタプリタへ戻すため、動的述語やISOエラー仕様と矛盾しません。

ただ、素朴な実装では「1回呼ぶたびにヒープ枠を確保し、1ステップごとにトランポリンへ戻る」定数倍の重さが残ります。
ここが最初の壁でした。

## 61ビット小整数ファストパスでcryptを7.3倍速くする

v0.5.2までの `mosac` は、`X1 is X - 1` のような単純な引き算でも、毎回ヒープに `-(X, 1)` の複合項を組んでからランタイムを呼んでいました。
`=/2` や `true/0`、単項の型検査も、毎回ゴール枠を確保してトランポリンへ戻る作りでした。

v0.5.3では `is/2` と6種の算術比較に対し、61ビット小整数専用の高速経路を生成するようにしました。
**通常経路ではヒープ確保をゼロにし、例外的なケースだけ従来の `libmosa` へ任せます**。

変数が `Tag::Int` なら、そのままC++の `std::int64_t` として計算します。
型不一致、61ビットあふれ、ゼロ除算が起きたときだけ `else` 側に入り、そこで初めて式木をヒープに組んでランタイムへ渡す流れです。

浮動小数点や多倍長整数、`type_error` などのISOエラー規則をコード生成器側で二重実装せずに済むため、生成コードの膨張も仕様漏れも防げました。
定数だけの式はコンパイル時に畳み込みます。

GCC・Clang・MSVCの3環境で `-Werror` を通す制約上、GNU拡張の `__int128` は使えません。
そのため、入力が61ビット範囲内（$|a|, |b| \le 2^{60}$）であることを活かした移植可能な `constexpr` 関数群を用意しました。

```cpp
[[nodiscard]] constexpr bool small_mul(std::int64_t a, std::int64_t b, std::int64_t& out) {
  const std::uint64_t ua =
      a < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(a) : static_cast<std::uint64_t>(a);
  const std::uint64_t ub =
      b < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(b) : static_cast<std::uint64_t>(b);
  if ((ua | ub) < (std::uint64_t{1} << 30)) {
    out = a * b;  // |a * b| < 2^60 のため符号付き乗算でも溢れない
    return true;
  }
  if (ua == 0 || ub == 0) {
    out = 0;
    return true;
  }
  const bool neg = (a < 0) != (b < 0);
  const std::uint64_t limit = neg ? (std::uint64_t{1} << 60) : ((std::uint64_t{1} << 60) - 1);
  if (ua > limit / ub) return false;
  const std::uint64_t prod = ua * ub;
  out = neg ? static_cast<std::int64_t>(std::uint64_t{0} - prod) : static_cast<std::int64_t>(prod);
  return true;
}
```

両方の絶対値が $2^{30}$ 未満なら、ビットOR 1回で安全を確定してそのまま掛け算できます。
あわせて `true/0`、`=/2`、ISOの単項型検査8種もインライン展開しました。

`mosatest --bench` での導入前後の変化（ms）。

| ベンチマーク | 導入前 (ms) | 導入後 (ms) | 倍率 |
| --- | ---: | ---: | ---: |
| `crypt` | 321 | 44 | 7.3倍 |
| `tak` | 302 | 101 | 3.0倍 |
| `queens` | 442 | 159 | 2.8倍 |

これだけで `crypt` は321 msから44 msへ縮み、`swipl -O`（89 ms）の約2倍の速さに達しました。

## 16引数レジスタと最大64周の自己末尾ループでnrevを113 msへ

次に壁になったのが、決定性再帰の `nrev`（135 ms）です。
プロファイルを取ると、翻訳単位テーブルの線形走査、呼び出しごとのヒープ枠確保、自己末尾再帰でのトランポリン往復が残っていました。

v0.5.5で一気に取り除いています。

まず、翻訳単位を格納するコンテナを要素番地が変わらない `std::deque` に変え、述語・呼び出し先・継続枠（ヘッダ上位10ビット）から単位ポインタをO(1)で引けるようにしました。
ランタイム側が単一の実行状態 `Regs&` を生成関数へ直接渡すことで、毎ステップの線形走査を消しています。

次に、トランポリン経由の統一関数ポインタ型を保ったままヒープ確保を省くため、WAMの引数レジスタにならった16引数ぶんの固定配列 `native_args[16]` をランタイムに置きました。
16引数以下でデバッガや保留中クリーンアップがなければ、ヒープを1語も確保せず番兵値 `rt::kRegFrame` を渡します。

途中で選択点を積む（`push_alternative`）ときやIRへ戻る（`interpret_clause`）ときなど、**枠を永続化する必要がある境界だけで標準ヒープ枠へ1度だけ書き出す遅延退避（遅延Spill）** を選びました。
GCのルート走査も、レジスタが有効なときだけ `native_args` をマークします。

実装後に測ってみると、かえって遅くなる述語が出ました。
どの引数で呼ばれても必ず選択点を積む述語（第1引数が変数の節が2つ以上など）です。
レジスタ渡しをすると直後の退避で二重コピーになるため、差し替え時に判定して最初からヒープ枠を使う経路（`prefers_heap`）へ回しています。

さらに、デバッグ無効かつ `prefers_heap` でない述語の自己末尾再帰は、トランポリンへ戻らず関数内のループで回すようにしました。
ただし無制限ループは危険です。
安全点GCや割り込み停止（`abort_now`）が止まるため、1回の起動あたり `kTailLoopBudget = 64` 周で区切り、毎周の末尾で継続条件を確認します。

```cpp
bool can_tail_loop(Machine::Impl& machine, Regs& regs, NativeProc self, std::uint32_t callee) {
  if (regs.tail_budget == 0) return false;
  if (machine.heap.size() + machine.heap.state() >= machine.gc_trigger) return false;
  if (machine.halt_now || machine.abort_now || !machine.pending_cleanups.empty()) return false;
  if (machine.debug_on && machine.debug.console) return false;
  if (self == nullptr || regs.unit == nullptr || callee >= regs.unit->calls.size()) return false;
  const NativeCall& call = regs.unit->calls[callee];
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
```

関数ポインタだけでなく所属単位 `call.unit == regs.unit` まで照合しているのは、リンカの同一関数畳み込み（ICF）で別単位の関数と同一番地になる事故を防ぐためです。
毎周 `regs.cut` も更新し、前周の選択点を次周のカットが誤って切らないようにしています。

これで `mosatest --bench` の `nrev` は**135 msから113 ms（-16.3%）** へ縮みました。
`bench_compare.sh` でも114 ms対146 msで `swipl -O` を1.3倍上回っています。

## 基盤側のボトルネックと、途中で踏んだ罠

コンパイル版の2本柱のほか、データベースやインタプリタ側でも目立つボトルネックを取り除いています。

初期の述語表は `std::vector` の線形探索でした。
32ビット添字だけのオープンアドレス法ハッシュ表へ変えています。
これで4万述語での10万回呼び出しは**5,544 msから53 ms**、4万述語の `consult` は**1.41秒から0.04秒**に縮まりました。

節の保持では `libc++` の `std::deque` に足をすくわれました。
1要素目で4 KiBの固定ブロックを確保する仕様のため、1節×4万述語でRSSが31 MBから約210 MBへ急増したのです。
16節以下だけ `std::vector` を使うハイブリッド配列と削除済み節の経路圧縮を入れた結果、RSSは209 MBから55 MBへ下がっています。

`mosac` の第1引数振り分けも、8キー以上の静的述語をオープンアドレス表にして2,000事実の末尾キー呼び出しを682 msから143 msへ縮めました。
インタプリタの組み込み述語振り分けは、約130回の文字列比較の連鎖を約1.7 KiBの事前 `intern` 済み配列へ置き換え、16引数以下の葉ゴールもスタック配列化しています。
これで `mosa` の `nrev` は3,107 msから2,257 ms（-27.4%）まで縮みました。

最適化の途中で踏んだ失敗もあります。

1 MiBスタック耐性のために、項コピーや単一化からC++再帰を全廃して手積みスタック化したときのことです。
通常実行の作業ベクタ確保が重すぎて、インタプリタ全体が30〜80%も遅くなりました。
深さ64までは普通の再帰で辿り、超えた部分木だけ手積みスタックへ切り替えるハイブリッド方式で、速度と100万段耐性を両立しています。

`mosac run --debug` で踏んだC++20の単一定義規則（ODR）違反も厄介でした。
Release版 `libmosa`（`NDEBUG` あり）と `--debug` 生成コード（`NDEBUG` なし）の間で、`runtime.hpp` 内アクセサの `assert` 展開が食い違っていたのです。
テストもリンクも普通に素通りします。
該当8関数を `static inline` に変え、翻訳単位ごとに独立させて解消しました。

こうしたバグや遅延退避・GCルートの不整合は、CIで回し続ける次の自動検証で拾い上げています。

- ISO準拠テスト（ISO 99.3%、標準ライブラリ 99.2%）
- `mosa` と `mosac` の差分テストの全一致確認（v0.5.5では7,420件）
- LinuxのASan/UBSanと、毎安全点で強制GCを動かす `MOSA_GC_STRESS=1`

## 現在地と残る課題

WAMを使わないトランポリン方式でも、小整数算術のゼロ確保展開、16引数レジスタと遅延退避、最大64周の自己末尾ループまで踏み込めば、決定性再帰と算術では `swipl -O` とやり合えます。

残る最大の課題は、`zebra` で約3倍差がついている非決定的バックトラックの重さです。
選択点枠の生成コストと汎用単一化を、トランポリン方式の単純さを壊さずにどこまで削れるかが次の宿題になります。

ソースコード、ベンチマーク再現スクリプト、各設計判断の記録（`docs/adr/`）はすべて [GitHubリポジトリ](https://github.com/SilentMalachite/mosa-prolog) に公開しています。
