# `open/4` の `'UTF-8'`・`bom` 対応と `mosac` 第1引数ディスパッチ定数時間化 設計

日付: 2026-12-02
状態: 承認済み（2026-12-02、所有者が承認。実装計画は docs/superpowers/plans/2026-12-02-utf8-bom-and-native-dispatch.md）

## 意図と背景

フェーズ 0〜14 と 0.5.1 の公開が完了した現在、看板と実装・性能のあいだに次の 2 つの急所が残っている。

1. **`open/4` の `encoding('UTF-8')`・`bom` 対応（看板との整合）**
   - Mosa Prolog は「UTF-8・日本語対応」と高い ISO 適合性を掲げているが、現在は `current_prolog_flag(encoding, utf8)` と `stream_property(S, encoding(utf8))` のみを返し、`open/4` の `encoding('UTF-8')` や `bom(true/false)`、`stream_property/2` の `bom/1`、`type(binary)` での `encoding/1`・`bom/1` の除外、テキスト `read` オープン時の先頭 UTF-8 BOM 自動消費に対応していない。
   - このため、`docs/conformance.md` の不合格 38 件のうち **21 件**（条件 `current_prolog_flag(encoding, 'UTF-8')` で別欄に回っている `lgt_unicode_format_2_01` を含めると **22 件**）が `tests/conformance/logtalk/prolog/unicode/builtins/tests.lgt` で落ちている。
2. **`mosac` の第1引数ディスパッチの定数時間化（レビュー N-07）**
   - 現在 `src/codegen/emit.cpp` の `dispatch_text` はユニークな第1引数キーごとに線形 `if` 連鎖（`O(K)`）を出し、翻訳時のキー重複判定も二重ループ（`O(C^2)`）になっている。さらに各 `kKeyN` 配列にキー無し節（変数第1引数など）を毎回複製（`O(K * U)`）している。
   - このため、2,000 キーの述語で末尾キーの呼び出しがインタプリタ（`ADR 0015` の索引）より遅くなり、100 個のキー無し節が 4,000 キーの前にあると生成 C++ が 3.8 MB から 12.2 MB に膨張する（`docs/open-items.md` の Known limits）。また `push_alternative` が呼び出しごとに残り候補の状態列を `Entry::candidates` へ動的確保・コピーしている。

本設計は独立した 2 つのパート（パート 1: ストリームの `'UTF-8'`・`bom` 対応、パート 2: `mosac` 第1引数ディスパッチの定数時間化と遅延マージ）から成り、実装計画およびコミットもパートごとに分離して進める。

## 目標

- `current_prolog_flag(encoding, X)` とテキストストリームの `stream_property(S, encoding(X))` が正規名 `'UTF-8'` を返し、入力検査（`open/4`・`stream_property/2`・`set_prolog_flag/2`）では `'UTF-8'`・`utf8`・`'utf-8'` を有効な UTF-8 名として受理する。
- `open/4` が `bom(true)` と `bom(false)` を受け付け、テキスト `read`（既定 `bom(true)`）で先頭 UTF-8 BOM を自動検出・消費し、テキスト `write`（既定 `bom(false)`）で `bom(true)` のとき先頭に UTF-8 BOM を書き、`append` と `type(binary)` では BOM を読み書きしない。
- ファイルのテキストストリームが `stream_property(S, bom(true/false))` を持ち、`type(binary)` ストリームは `encoding/1` と `bom/1` のどちらも持たない。
- `unicode/builtins/tests.lgt` の全試験（`lgt_unicode_format_2_01` を含む 22 件の増加分すべて）が合格し、`docs/conformance.md` と `docs/conformance.json` が更新される。
- `mosac` が 8 個以上の異なる第1引数キーを持つ述語に対して `UnitState` 内のフラットハッシュ表による `O(1)` ディスパッチを行い、翻訳時のキー集約も `O(C)` で行う。
- 生成 C++ の各キー配列にキー無し節を複製せず、`Pick::Native` がキー別配列とキー無し配列 `kOther` の 2 つの静的 `std::span<const std::uint32_t>` を節番号順で遅延マージする（`push_alternative` でのベクタ確保・コピーも無くす）。

## 非目標

- UTF-8 以外の文字エンコーディング（`ISO-8859-1`、`UTF-16` など）の読み書き、および一般ファイル読み込みでの `:- encoding/1` ディレクティブ対応。
- インタプリタ側の第1引数インデックス（`ADR 0015`）の変更、および第2引数以降のインデクシング。
- 標準ストリーム（`user_input`、`user_output`、`user_error`）やメモリストリーム（`open_string/2`、`with_output_to/2`）への `bom/1` 性質の付与。

## アンチ目標（技術的に動いても失敗とするもの）

- `set_stream_position/2` や `eof_action(reset)` によって、先頭 BOM を消費・出力したストリームのカーソルが BOM の手前や途中に戻ったり、書き込み済みの先頭 BOM を上書きしたりすること。
- `open(Path, read, S, [bom(false)])` で明示的に BOM 無効を指定したファイルストリームで、`read/2` の字句解析器が先頭の U+FEFF を黙って読み飛ばすこと、または先頭に BOM が 2 つ連続するファイルで 2 つ目の U+FEFF まで読み飛ばすこと。
- 1 プロセス内で複数の `Machine` インスタンスを作る場面（`mosatest` や診断メッセージ描画用 `Machine`）で、翻訳単位の静的変数キャッシュにより異なる `AtomTable` のアトム番号を取り違えること。
- `detach_native` 時の `hold_alternatives`（レビュー H-05、論理更新ビュー 7.5.4）、トップレベルの `has_more`、ソフトカット `*->`、または既存ベンチマーク（`nrev` 等の小規模述語）が壊れたり 5% 以上遅くなったりすること。
- `mosatest --diff` でインタプリタと `mosac` の出力に 1 件でも差分が出ること。

## 制約

- `AGENTS.md` の全規則に従う：C++20 標準ライブラリのみ、1 関数 60 行以内、1 ファイル 800 行以内、生 `new`/`delete`・`reinterpret_cast`・C 配列・マクロ禁止、`-Wall -Wextra -Wpedantic -Werror`（MSVC `/W4 /WX`）。
- 実装コードを書く前に、`ADR 0005`（ストリームの既定 `encoding` 名と `bom`）および `ADR 0009`（`UnitState` の第1引数ディスパッチ表と `Pick::Native` の 2 本 `span`）の改訂を日英両方で書く（各基本節は 3 行以内を保つ）。
- 文書は英語正・`.ja.md` 同時更新（`docs/SPEC.md`、`docs/iso-notes.md`、`docs/adr/*`、`docs/manual/*/14-reference.md`）。`docs/STATUS.md` と `docs/open-items.md` は英語のみ。

## 検討したアプローチ

### パート 1：`encoding` の既定報告名（所有者が A を選択）

- **選択 A（採用）：既定の報告名を `'UTF-8'`（IANA 名）に統一する**
  - 入力検査では `'UTF-8'`・`utf8`・`'utf-8'` を受理し、`current_prolog_flag(encoding, X)` とテキストストリームの `stream_property(S, encoding(X))` は `'UTF-8'` を返す。
  - `unicode/builtins/tests.lgt` の全 22 件（オプション省略 `open/3` で `'UTF-8'` を期待する `stream_property_2_06` や `current_prolog_flag_2_02`、`format_2_01` を含む）が合格する。`SPEC`・マニュアル・`ADR 0005`・既存テスト（`flags.pl`、`stream_prop.pl`）の `utf8` 期待値を `'UTF-8'` に更新する。
- **選択 B（不採用）：既定の報告名を `utf8` のまま保ち、`open/4` で指定された表記のみストリームに保持する**
  - 既存の `flags.pl` 等は変えずに済むが、`current_prolog_flag_2_02` と `stream_property_2_06` が不合格のまま残る。

### パート 2：`mosac` 第1引数ディスパッチの定数時間化（所有者が案 1 を選択）

- **案 1（採用）：`UnitState` フラットハッシュ表 ＋ キー無し節の遅延 2 本マージ**
  - ユニークキー数 8 未満の述語は直列分岐を保ち、8 以上の述語は生成 C++ に `constexpr` のキー記述表とキー別状態配列（キー無し節を含まない）だけを出力し、`prepare_native_unit` 時に `UnitState` 内で 2 のべき乗サイズのオープンアドレスハッシュ表を 1 回構築する。選択点 `Pick::Native` は 2 つの静的 `std::span<const std::uint32_t>` を節番号順で遅延マージする。
  - 実行時にしか ID が決まらない `Atom`・`Fun` を含め全キー型が真の `O(1)` になり、複数 `Machine` でも独立して動き、生成 C++ サイズと選択点生成コストも最小になる。
- **案 2（不採用）：生成 C++ 関数内のタグ別 `switch`・`constexpr` 二分探索のみで完結させる**
  - アトム番号が翻訳時に未知なため `Atom`・`Fun` が文字列二分探索（`O(L log K)`）になり、大きな述語で関数肥大化と文字列比較コストが残る。
- **案 3（不採用）：インタプリタの既存 `Predicate::index`（`FirstArgIndex`）を実行時に共有する**
  - 呼び出しごとに `find_pred`・`std::unordered_map` 検索・世代判定が走り、静的述語向けのフラット配列より遅い。

---

## 詳細設計

### パート 1：`open/4` の `'UTF-8'`・`bom` 対応

#### 1. エンコーディング名の判定と報告

- 有効な UTF-8 エンコーディング名の判定は `text == "UTF-8" || text == "utf8" || text == "utf-8"` に統一する（既存の `src/machine/lgt_load.cpp`・`src/machine/lgt_io.cpp` と同じ 3 表記）。
- `src/builtins/flags.cpp`：
  - `current_prolog_flag(encoding, X)` は `'UTF-8'` アトムを返す。
  - `set_prolog_flag(encoding, V)` の `flag_accepts` は上記 3 表記のアトムを領域内として通し、読み取り専用のため `permission_error(modify, flag, encoding)` を投げる（それ以外の値は従来どおり `domain_error(flag_value, encoding+V)`）。
- `src/builtins/streams.cpp`：
  - `open/4` の `encoding(V)` は `V` が未束縛なら `instantiation_error`、アトムでなければ従来どおり `type_error(atom, V)`、上記 3 表記以外のアトムなら `domain_error(stream_option, encoding(V))` とする。

#### 2. `Stream` 状態と `open/3,4` の `bom(true/false)` 処理

- `src/machine/stream_state.hpp` の `Stream` に次のフィールドを持たせる：
  - `bool has_bom_prop = false;`（`kind == Kind::File && data == Data::Text` のとき `true`）
  - `bool bom = false;`（`stream_property(S, bom(B))` が返す真偽値）
  - `std::size_t bom_bytes = 0;`（ストリーム先頭で消費または出力した UTF-8 BOM のバイト長。`0` または `3`）
- `src/builtins/streams.cpp` の `OpenChoice` に `std::optional<bool> bom;` を追加する：
  - `take_option` で `name == "bom"` を既知オプションに加える。引数が未束縛なら `instantiation_error`、`true` / `false` アトム以外（非アトムを含む）なら他の標準オプション（Cor.3 5.5.12）と同じく `domain_error(stream_option, option)` を投げる。重複指定は全要素を検査したうえで最後の値が残る。
  - BOM の実際の動作は、オプション走査がすべて終わった後の最終的な `choice.mode` と `choice.data` で決める（`[bom(true), type(binary)]` の順でもバイナリとして扱う）：
    - **`choice.data == Stream::Data::Binary`**：`has_bom_prop = false`、BOM の読み飛ばしも書き込みも行わない。
    - **`choice.data == Stream::Data::Text`**：`has_bom_prop = true`。
      - **`Mode::Read`**：`const bool detect = choice.bom.value_or(true);`。`fill_read` と `take_alias` がどちらも成功した後に、`detect` が真なら `made.bytes.size() < 3` の間 `pull_stream(machine, made)` で先頭を読み、先頭 3 バイトが `"\xEF\xBB\xBF"` と一致すれば `made.bom = true; made.bom_bytes = 3; made.cursor = 3;` とする（`char_no = 0, line = 1, line_pos = 1` のまま）。一致しないか 3 バイト未満なら `made.bom = false;`（読んだバイトは `made.bytes` に残り `cursor = 0` から読まれる）。`detect` が偽（`bom(false)` 明示）なら何も消費せず `made.bom = false;`。
      - **`Mode::Write`**：`const bool write_bom = choice.bom.value_or(false);`。`take_alias` と `fill_write` が成功した後に、`write_bom` が真ならメモリ予算 `stream_byte_budget(machine) < 3` を検査（不足なら `ResourceLimit("heap_limit")`）し、`made.bom = true; made.bom_bytes = 3; made.bytes = "\xEF\xBB\xBF"; made.cursor = 3; made.unsaved = true;` とする（何も `write` せずに `close` や `halt` しても `0xEF 0xBB 0xBF` が書き出される）。
      - **`Mode::Append`**：`made.bom = false; made.bom_bytes = 0;` とし、`bom(true)` が渡されても BOM を書かない。

#### 3. ストリーム位置・リセット・`read_term`・`stream_property/2` の整合

- `src/builtins/chars.cpp` の `reset_at_end(Stream& stream)`：
  - 非標準ストリームの巻き戻し先を `stream.cursor = stream.bom_bytes;`（`char_no = 0, line = 1, line_pos = 1`）にする。
- `src/builtins/stream_prop.cpp` の `locate`：
  - 走査開始点 `Triple spot;` の初期カーソルを `spot.cursor = stream.bom_bytes;` にする。これにより BOM 付きで開いた読み書きストリームでも `stream_position(0, 1, 1)` が正確に BOM 直後を指す。
- `src/builtins/read_pred.cpp` の `at_stream_start`：
  - ファイルストリーム（`stream.kind == Stream::Kind::File`）はオープン時点で BOM 処理が完了しているため、`reader.set_skip_bom(stream.kind != Stream::Kind::File && stream.char_no == 0)` とする。これにより `open(Path, read, S, [bom(false)])` では先頭 U+FEFF が読み飛ばされずに `illegal_character` となり、先頭に BOM が 2 連続するファイルでも 2 個目の U+FEFF は読み飛ばされない。`open_string/2` と標準入力は従来どおり `char_no == 0` で先頭 BOM をスキップする。
- `src/builtins/stream_prop.cpp` の `stream_property/2`：
  - `enum Prop` の末尾（`Encoding` の次）に `Bom` を追加する。
  - `has_prop`：`Encoding` は `stream.data == Stream::Data::Text` のとき真（`Binary` では偽）、`Bom` は `stream.has_bom_prop` のとき真。
  - `prop_cell`：`Encoding` は `encoding('UTF-8')`、`Bom` は `bom(true)` または `bom(false)` を返す。
  - `value_ok`：`Encoding` は未束縛または `'UTF-8'`・`utf8`・`'utf-8'` アトムなら真、`Bom` は未束縛または `true`・`false` アトムなら真（それ以外は `domain_error(stream_property, Prop)`）。

---

### パート 2：`mosac` 第1引数ディスパッチの定数時間化と遅延マージ

#### 1. インターフェース（`include/mosa/runtime.hpp`）

生成コードが使う公開データ構造とランタイム入口を `mosa::rt` に追加する：

```cpp
// 生成コードの第1引数ディスパッチ表の 1 項目（ADR 0009 の改訂）。
enum class DispatchKind : std::uint8_t { Atom, Int, Big, Float, List, Fun };

struct DispatchSpec {
  DispatchKind kind;
  std::uint16_t arity;      // Fun のアリティ（他は 0）
  std::uint32_t atom_slot;  // Atom と Fun の r.atoms 添字（他は 0）
  std::uint64_t bits;       // Int・Big・Float の 64 ビット値（他は 0）
  std::span<const std::uint32_t> states;  // この鍵固有の節入口状態列（昇順、鍵無し節を含まない）
};
```

- `NativeUnit`：既存の 6 メンバ初期化箇所（`tests/cpp/native_test.cpp`、`src/machine/diff_main.cpp`）で `-Wmissing-field-initializers` を出さないよう、`std::span<const std::span<const DispatchSpec>> dispatches` メンバを追加し、6 引数（`dispatches` 空）と 7 引数のコンストラクタを定義する。
- `push_alternative`：
  ```cpp
  void push_alternative(Machine::Impl& machine, const Regs& regs, std::uint64_t frame, NativeProc proc,
                        std::span<const std::uint32_t> states, std::span<const std::uint32_t> other = {});
  ```
  デフォルト引数 `other = {}` により、`tests/cpp/native_units.cpp` の手書き 5 引数呼び出しもそのまま動く。
- ディスパッチ検索関数：
  ```cpp
  [[nodiscard]] std::span<const std::uint32_t> lookup_dispatch(const Machine::Impl& machine, const Regs& regs,
                                                               std::uint32_t table, Cell first);
  ```

#### 2. `UnitState` フラットハッシュ表（`src/machine/`）

- `UnitState`（`src/machine/internal.hpp`）に述語ごとのフラットハッシュ表 `std::vector<NativeDispatch> dispatches;` を持たせる：
  ```cpp
  struct DispatchSlot {
    IndexKey key;  // 空きスロットは key.kind == KeyKind::Any（節の鍵には現れない）
    std::span<const std::uint32_t> states;
  };
  struct NativeDispatch {
    std::vector<DispatchSlot> slots;  // 長さは 2 のべき乗（負荷率 <= 50%）
    std::size_t mask = 0;
  };
  ```
- `build_unit`（`src/machine/native.cpp`）で `unit.dispatches` の各表を 1 回構築する：
  - `DispatchSpec` を `state.atoms`（この `Machine` で `intern` 済みのアトム番号）を使って `IndexKey` に変換する（`Atom` → `KeyKind::Atom, state.atoms[atom_slot]`、`Fun` → `KeyKind::Fun, state.atoms[atom_slot], arity`、`Int`/`Big`/`Float` → 対応する `KeyKind` と `bits`、`List` → `KeyKind::List`）。
  - 容量を `std::bit_ceil(std::max<std::size_t>(16, specs.size() * 2))` とし、`IndexKeyHash{}(key) & mask` から線形プローブで空席に格納する。
- `rt::lookup_dispatch`：
  - 既存の `first_key(machine, first)`（`src/machine/index.cpp`）で `Cell` から `IndexKey` を作り（`Int` と `IntBox` の同一視、`NaN` 正規化、`-0.0` と `0.0` の区別、`Big` の `big_key` がすべてインタプリタと自動的に一致する）、同じ `IndexKeyHash` で線形プローブして一致スロットの `states`（無ければ空 `span`）を返す。

#### 3. 選択点 `Pick::Native` の 2 本 `span` 遅延マージ（`src/machine/`）

- `Entry`（`src/machine/frames.hpp`）に静的配列を指す 2 つの `span` を追加する（ヒープセルを含まないため GC の訪問対象は変わらない）：
  ```cpp
  std::span<const std::uint32_t> native_states;
  std::span<const std::uint32_t> native_other;
  ```
  - `push_branch` / `push_soft`（`src/machine/native_control.cpp`）は従来どおり継続枠の 1 状態を `entry.candidates` に積む（変更なし）。
  - `push_alternative`（`src/machine/native_redo.cpp`）は `entry.candidates` を確保せず、`entry.native_states = states; entry.native_other = other;` のみを置く（呼び出し時の動的確保・コピーが `O(1)` ゼロ確保になる）。
- 先頭取り出しの規則：
  - 生成コードが出す状態番号は `state_of(clause, 0) = clause << 16` であり、`states` も `other` も節番号の狭義昇順かつ互いに素なので、`states.front() < other.front()` の比較だけで節定義順のマージになる。
  - 生成コードの `first_of(m, r, frame, proc, run, states, other)`：両方空なら `rt::fail(m)`。非空の側（両方非空なら先頭が小さい側）から最初の状態 `first_state` を取り出してその `span` を `subspan(1)` 進め、残りのどちらかが非空なら `rt::push_alternative(m, r, frame, proc, states, other)` を積んでから `run(m, r, frame, first_state)` を呼ぶ。
  - `redo_native`（`src/machine/native_redo.cpp`）：
    - `native_states` または `native_other` が非空なら（節の選択点）、小さい方の先頭状態を 1 つ取り出してその `span` を `subspan(1)` 進め、両方とも空になったら `stack.pop_back()` してから `proc(machine, frame, state)` を呼ぶ。
    - どちらも空なら `push_branch` / `push_soft` の選択点として従来どおり `entry.candidates[entry.next]` を処理する。
  - `has_more`（`src/machine/engine.cpp`）：`Pick::Native` の残り判定を `(!entry.native_states.empty() || !entry.native_other.empty() || entry.next < entry.candidates.size()) && !(entry.soft_id != 0 && entry.cond_ok)` に更新する。
  - `clause_alternative` と `hold_alternatives`（`src/machine/native.cpp`）：
    - `push_alternative` 由来の選択点は `!entry.native_states.empty() || !entry.native_other.empty()` で判定し、次に試す最小の節番号は非空の `span` の先頭（両方非空なら `std::min(entry.native_states.front(), entry.native_other.front())`）の `>> 16U` から得る。これにより `detach_native` 時の論理更新ビュー（レビュー H-05）も維持される。

#### 4. コード生成（`src/codegen/`）

- 翻訳時のキー集約（`O(C)`）：
  - `predicate.clauses` を 1 回走査し、`clause_key(clause)`（`src/machine/index.cpp`）が `nullopt` なら `other` に `state_of(clause, 0)` を追加し、値があれば `std::unordered_map<IndexKey, std::size_t, IndexKeyHash>` で初出順のバケット番号を引いてそのバケットに `state_of(clause, 0)` を追加する（従来の二重ループ `O(C^2)` と各バケットへの `other` 重複追加を廃止する）。
- 分岐しきい値 `kDispatchTableMinKeys = 8`（`kIndexMinClauses` と同じ 8）：
  - **ユニークキー数 `< 8`**：`UnitState` にディスパッチ表は作らず、従来と同じインライン `if (key_test) return first_of(..., kKeyN, kOther);` を出す（ただし `kKeyN` にキー無し節は含めず、`first_of` の第 7 引数で `kOther` を渡す）。小規模述語（`nrev`、`app` など）の呼び出し命令数は変わらない。
  - **ユニークキー数 `>= 8`**：
    - キー付き節の状態列を 1 本の連続した `static constexpr std::array<std::uint32_t, TotalKeyed> kKeyStates{...}` にまとめ、単位の無名名前空間に `constexpr std::array<rt::DispatchSpec, K> kDispatch<T>{...}` を出力し、`kDispatches`（`std::span<const rt::DispatchSpec>` の配列）に登録する。
    - 述語の `_call` 関数は `rt::unbound(first)` なら `first_of(..., kAll, {})`、束縛済みなら `first_of(..., rt::lookup_dispatch(m, r, <T>, first), kOther)` の数行のみを出力する。
- `src/codegen/emit.cpp` の行数を 800 行より十分下に保つため、第1引数ディスパッチの生成処理は `src/codegen/emit_dispatch.cpp` に分離し、`CMakeLists.txt` の `mosa_lib` に登録する。

## ADR 改訂方針（実装前に作成）

- **`docs/adr/0005-streams.md`（および `.ja.md`）**：末尾に改訂節（Amendment）を追加し（各基本節の 3 行制限は維持）、既定の `encoding` 報告名を `'UTF-8'`（入力は `'UTF-8'`・`utf8`・`'utf-8'` を受理）とすること、ファイルのテキストストリームに `bom(true/false)` オプションと性質を追加し `type(binary)` から `encoding/1` と `bom/1` を外すことを記す。
- **`docs/adr/0009-native-code.md`（および `.ja.md`）**：「後の直し（Later fixes）」または改訂節に、8 キー以上の静的述語が `UnitState::dispatches` のフラットハッシュ表を引き、`Pick::Native` の `push_alternative` がキー別配列とキー無し配列の 2 つの静的 `span` を節順で遅延マージすることを記す。

## 設計者の判断として補った点

以下は所有者の決定（選択 A・案 1）を実現するにあたり、既存のコード・スイートとの整合から設計側の判断として定めた項目である（所有者が変更を望む場合は差し替える）。

- **UTF-8 別名の範囲**：`open/4`・`stream_property/2`・`set_prolog_flag/2` の入力検査で受理する別名を、既存の `lgt_load.cpp`・`lgt_io.cpp` と同じ `'UTF-8'`・`utf8`・`'utf-8'` の 3 つに揃える。
- **`bom/1` 性質の対象**：`stream_property(S, bom(B))` を持つのはファイルのテキストストリーム（`open/3,4` かつ `type(text)`）のみとし、標準ストリームや `open_string/2` は持たない。
- **ファイルストリームでの字句解析 BOM スキップ抑止**：ファイルストリームは `open/3,4` の時点で BOM 処理が完了するため、`read_term` の字句解析器による先頭 U+FEFF スキップは無効にする（`bom(false)` 明示時や二重 BOM の 2 個目を飛ばさない）。
- **ディスパッチ表のしきい値と鍵関数の共有**：フラットハッシュ表を使うユニークキー数のしきい値はインタプリタの `kIndexMinClauses` と同じ `8` とし、`clause_key`・`first_key`・`IndexKeyHash` をインタプリタと共有する。
- **`push_branch` / `push_soft` の維持**：制御構文の選択点は既存の `Entry::candidates`（1 要素）のまま保ち、節の選択点 `push_alternative` だけを 2 本の静的 `std::span` に置き換える。

## 実装者に委ねる細部

- `utf8_name(std::string_view)` 補助関数をどの内部ヘッダ（例：`stream_internal.hpp` または `internal.hpp`）に置いて `flags.cpp`・`streams.cpp`・`stream_prop.cpp`・`lgt_load.cpp`・`lgt_io.cpp` で共有するか。
- `first_of` の補助関数シグネチャの細部（空配列 `std::array<std::uint32_t, 0>` を出す代わりに `std::span<const std::uint32_t>{}` リテラルを渡す等、どの C++20 コンパイラでも未使用変数警告が出ない書き方）。
