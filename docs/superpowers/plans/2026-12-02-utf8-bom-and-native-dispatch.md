# `open/4` の `'UTF-8'`・`bom` 対応と `mosac` 第1引数ディスパッチ定数時間化 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `encoding` の正規報告名を `'UTF-8'` に統一し `open/4` と `stream_property/2` に `bom(true/false)` とバイナリストリーム除外を入れて `unicode/builtins/tests.lgt` の全 22 件を通し、あわせて `mosac` の第1引数ディスパッチを `UnitState` フラットハッシュ表と 2 本 `span` 遅延マージで定数時間・省空間にする。

**Architecture:**
- パート 1（Tasks 1–3）では、`is_utf8_encoding` で `'UTF-8'`・`utf8`・`'utf-8'` を受理しつつ報告値を `'UTF-8'` に揃え、`Stream` に `has_bom_prop`・`bom`・`bom_bytes` を持たせて `open/3,4` のテキスト読み書きで先頭 UTF-8 BOM（3 バイト）を処理し、`set_stream_position/2` と `eof_action(reset)` の起点を `bom_bytes` に揃える。
- パート 2（Tasks 4–6）では、`Pick::Native` の `push_alternative` を 2 つの静的 `std::span<const std::uint32_t>`（キー別配列とキー無し配列 `kOther`）の遅延マージに変えて動的確保とキー無し節の重複出力を無くし、8 キー以上の静的述語には `UnitState::dispatches` に 2 のべき乗サイズのオープンアドレス表を構築して `first_key` と `IndexKeyHash` で `O(1)` 検索する。

**Tech Stack:** C++20 標準ライブラリ、CMake 3.25+、テストは `tests/cpp/harness.hpp`（`mosa_test::check`）と `mosatest`（`tests/pl/`、`--suite`、`--diff`、`--manual`、`--bench`）。

**Spec:** `docs/superpowers/specs/2026-12-02-utf8-bom-and-native-dispatch-design.md`（2026-12-02 所有者承認。`ADR 0005` および `ADR 0009` の改訂も同承認に含まれる）。

## Global Constraints

- 依存は C++20 標準ライブラリと CMake 3.25 以上のみ。`-Wall -Wextra -Wpedantic -Werror`（MSVC は `/W4 /WX`）を厳守する。
- 生の `new`/`delete`、`reinterpret_cast`、C 配列、マクロ、コンパイラ拡張は禁止。1 関数 60 行以内、1 ファイル 800 行以内とする。
- エラー送出は `formal_*` / `raise_formal` ヘルパのみを通し、組込の C++ 関数は「引数検査 → 主処理 → 束縛」の順を守る。
- 実装コードを書く前に Task 1 で `ADR 0005` と `ADR 0009` の改訂（各基本節 3 行以内を維持し末尾に Amendment を追加）を日英両方でコミットする。
- 文書は英語正・`*.ja.md` 同時更新（`SPEC`、`iso-notes`、`adr/*`、マニュアル第 14 章）。`docs/STATUS.md`（15 行以内・各行 100 文字前後）と `docs/open-items.md` は英語のみ。
- 既存のテスト期待値は、所有者承認済みの `encoding` 報告名変更（`tests/pl/flags.pl` と `tests/pl/stream_prop.pl` の `utf8` → `'UTF-8'`）を除き書き換えない。一時ファイルは `tests/tmp/` 配下のみに作る。
- `tests/pl/` を変更するタスクでは `ctest --preset macos-clang -L diff` を実行して `docs/agreement.md` と `docs/agreement.json` を同じコミットに含め、スイート結果が変わるタスク（Tasks 2, 3）では `./build/mosatest --suite tests/conformance --report docs/conformance.md` を実行して `docs/conformance.md`・`docs/conformance.json`・`docs/conformance-library.json` を更新する。
- 各タスク開始時に `docs/STATUS.md` の `In progress` を更新し、終了時に `cmake --build --preset macos-clang && ctest --preset macos-clang` を通して `STATUS.md` を更新し、1 行の日本語メッセージ（`[保守] 内容（検証方法）`）でコミットする。

## Review Focus

1. **逆順オプション `[bom(true), type(binary)]` と重複指定 `[bom(true), bom(false)]`**：`bom(true)` が先でも `type(binary)` では BOM を書かず `encoding/1`・`bom/1` 性質も持たず、`[bom(true), bom(false)]` は後勝ちで BOM を書かない（Task 3 `streams.pl`）。
2. **`open(Path, read, S, [bom(false)])` 明示時と二重 BOM（`\uFEFF\uFEFFa.`）**：`bom(false)` 明示時は `get_char/2` が `'\uFEFF'` を返し `read/2` が `syntax_error(illegal_character)` を投げ、二重 BOM を既定 `open/3` で開いたときは 1 個目だけ消費して 2 個目が残る（Task 3 `read.pl`）。
3. **BOM 付き読み書きストリームでの `set_stream_position(S, stream_position(0, 1, 1))` と `eof_action(reset)`**：読みでは本文先頭（バイト 3）へ戻り、書き（`[bom(true), reposition(true)]`）で `stream_position(0, 1, 1)` へ戻して上書きしても先頭 3 バイトの BOM が保たれる（Task 3 `stream_prop.pl`）。
4. **1 プロセス内の複数 `Machine` でアトム番号が異なる場合の `UnitState::dispatches`**：事前に別アトムを `intern` してアトム番号をずらした 2 つ目の `Machine` でも、同じ `NativeUnit` の `Atom`・`Fun` キーが正しく引ける（Task 4 `native_test.cpp`）。
5. **2 本 `span` の `Pick::Native` が開いている最中の `detach_native`（H-05）と `has_more` 決定性**：キー別配列と `kOther` をマージ中の選択点の下で再 `consult` しても残りの節を節番号順に返し、最後の候補では選択点を残さない（Task 4 `native_test.cpp`、Task 5 `japanese.pl`）。

---

### Task 1: ADR 0005・ADR 0009 の改訂と仕様書の更新（文書のみ）

**Files:**
- Modify: `docs/adr/0005-streams.md`, `docs/adr/0005-streams.ja.md`
- Modify: `docs/adr/0009-native-code.md`, `docs/adr/0009-native-code.ja.md`
- Modify: `docs/SPEC.md`, `docs/SPEC.ja.md`
- Modify: `docs/iso-notes.md`, `docs/iso-notes.ja.md`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Produces: 承認済みの `ADR 0005` Amendment 1 と `ADR 0009` Amendment 1（後続の実装タスクの根拠）。

- [ ] **Step 1: `docs/adr/0005-streams.md` と `.ja.md` に Amendment を追加する**
  - 既存の 4 節（各 3 行以内）は触らず、末尾に `## Amendment (2026-12-02, owner decision A)` / `## 改訂（2026-12-02、持ち主の決定 A）` を追加し、Context / Decision / Rejected / Consequences を各 3 行以内で記す（既定の報告名は `'UTF-8'`、入力は `'UTF-8'`・`utf8`・`'utf-8'` を受理、ファイルのテキストストリームは `bom(true/false)` オプションと性質を持ち先頭 BOM 3 バイトの直後を位置 0 とし、バイナリストリームは `encoding/1` と `bom/1` を持たない）。

- [ ] **Step 2: `docs/adr/0009-native-code.md` と `.ja.md` に Amendment を追加する**
  - 既存の節（各 3 行以内）は触らず、末尾に `## Amendment (2026-12-02, review N-07, owner choice 1)` / `## 改訂（2026-12-02、レビュー N-07、持ち主の選択 1）` を追加し、Context / Decision / Rejected / Consequences を各 3 行以内で記す（8 キー以上の静的述語は `NativeUnit::dispatches` から `UnitState::dispatches` に 2 のべき乗オープンアドレス表を 1 回作り `first_key` と `IndexKeyHash` で引き、`push_alternative` はキー別配列とキー無し配列の 2 つの静的 `span` を節順で遅延マージする）。

- [ ] **Step 3: `docs/SPEC.md`・`docs/SPEC.ja.md` と `docs/iso-notes.md`・`docs/iso-notes.ja.md` と `docs/STATUS.md` を更新する**
  - `SPEC.md`（および `.ja.md`）：第 3 節 Flags の `encoding` を `'UTF-8'` に、第 4 節 I/O の既定を `encoding('UTF-8')` と `open/4` の `bom(true/false)`（テキスト `read` 既定 `true`、`write` 既定 `false`）に更新する。
  - `iso-notes.md`（および `.ja.md`）：第 1 節「Sec. 4 Encoding and BOM」を、テキストストリームは `encoding('UTF-8')` を報告し（入力は `'UTF-8'`・`utf8`・`'utf-8'` を受理）、ファイルのテキストストリームは `bom(true/false)` を持ち（`read` 既定 `true` で先頭 BOM を消費、`write` 既定 `false`、`append` と `binary` は読み書きせず、`binary` は `encoding/1`・`bom/1` を持たない）、標準・メモリストリームと `consult` は先頭 U+FEFF のみスキップする旨に更新する。
  - `STATUS.md`：`In progress` に Task 2 を記載する（15 行以内・各行 100 字前後を守る）。

- [ ] **Step 4: マニュアルと行数制約を検証する**
  - Run: `./build/mosatest --manual docs/manual --all-tables`
  - Expected: `0 failed`（かつ `wc -l docs/STATUS.md` が 15 行以下、各 ADR の新設 4 項目が各 3 行以内）。

- [ ] **Step 5: Commit**
  ```bash
  git add docs/superpowers/specs/2026-12-02-utf8-bom-and-native-dispatch-design.md \
    docs/superpowers/plans/2026-12-02-utf8-bom-and-native-dispatch.md \
    docs/adr/0005-streams.md docs/adr/0005-streams.ja.md \
    docs/adr/0009-native-code.md docs/adr/0009-native-code.ja.md \
    docs/SPEC.md docs/SPEC.ja.md docs/iso-notes.md docs/iso-notes.ja.md docs/STATUS.md
  git commit -m "[保守] open/4 の UTF-8・bom 対応と mosac 第1引数ディスパッチ定数時間化の設計・計画・ADR 0005/0009 改訂を書く（文書だけ、manual 0 failed）"
  ```

---

### Task 2: `encoding` 正規名 `'UTF-8'` 統一とバイナリストリームからの `encoding/1` 除外

**Files:**
- Modify: `src/machine/internal.hpp`
- Modify: `src/builtins/flags.cpp`
- Modify: `src/builtins/streams.cpp`
- Modify: `src/builtins/stream_prop.cpp`
- Modify: `src/machine/lgt_load.cpp`, `src/machine/lgt_io.cpp`
- Modify: `docs/manual/en/14-reference.md`, `docs/manual/ja/14-reference.md`
- Modify: `tests/pl/flags.pl`, `tests/pl/stream_prop.pl`, `tests/pl/streams.pl`, `tests/pl/japanese.pl`
- Regenerate: `docs/conformance.md`, `docs/conformance.json`, `docs/conformance-library.json`, `docs/agreement.md`, `docs/agreement.json`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Produces（`src/machine/internal.hpp`）:
  ```cpp
  [[nodiscard]] inline bool is_utf8_encoding(std::string_view text) {
    return text == "UTF-8" || text == "utf8" || text == "utf-8";
  }
  ```

- [ ] **Step 1: 失敗するテストを書く（`tests/pl/flags.pl`, `tests/pl/streams.pl`, `tests/pl/stream_prop.pl`, `tests/pl/japanese.pl`）**
  - `tests/pl/flags.pl`：`flag_encoding` を `current_prolog_flag(encoding, 'UTF-8')` に更新し、`set_prolog_flag(encoding, 'UTF-8')` と `set_prolog_flag(encoding, utf8)` と `set_prolog_flag(encoding, 'utf-8')` がすべて `error(permission_error(modify, flag, encoding))`、`set_prolog_flag(encoding, latin1)` が `error(domain_error(flag_value, encoding + latin1))` になるテストを追加する。
  - `tests/pl/streams.pl`：`open('tests/tmp/enc_utf8.txt', write, S, [encoding('UTF-8')]), close(S)` と `[encoding('utf-8')]` が `true` になるテストを追加する。
  - `tests/pl/stream_prop.pl`：`all_std` の 3 つの `encoding(utf8)` を `encoding('UTF-8')` に更新し、追加テストとして `stream_property(user_input, encoding(utf8))` が `fail`、`open('tests/tmp/bin_no_enc.bin', write, S, [type(binary)]), \+ stream_property(S, encoding(_)), close(S)` が `true` になる行を書く。
  - `tests/pl/japanese.pl`：日本語パスのファイルを `[encoding('UTF-8')]` で書き読みし `stream_property(S, encoding('UTF-8'))` を確かめる行を追加する。

- [ ] **Step 2: テストを実行して失敗を確認する**
  - Run: `./build/mosatest tests/pl/flags.pl tests/pl/streams.pl tests/pl/stream_prop.pl tests/pl/japanese.pl`
  - Expected: `flag_encoding`・`all_std` および新規追加行が FAIL する。

- [ ] **Step 3: `'UTF-8'` 正規名・3 別名受理・バイナリ `encoding/1` 除外を実装し、マニュアル第 14 章を更新する**
  - `src/machine/internal.hpp` に `is_utf8_encoding` を追加し、`src/machine/lgt_load.cpp` と `src/machine/lgt_io.cpp` の重複判定もこれに置き換える。
  - `src/builtins/flags.cpp`：`flag_value` の index 7 を `"UTF-8"` に、`flag_accepts` の index 7 を `value.tag() == Tag::Atom && is_utf8_encoding(machine.atoms.name(atom_id(value)))` に変更する。
  - `src/builtins/streams.cpp`：`set_atom_option` の `name == "encoding"` を `is_utf8_encoding(text)` に変更する。
  - `src/builtins/stream_prop.cpp`：`has_prop` に `if (prop == Encoding) return stream.data == Stream::Data::Text;` を追加し、`prop_cell` の `Encoding` を `"UTF-8"` に、`value_ok` の `Encoding` を `atom_in(machine, arg, "UTF-8", "utf8", "utf-8")` に変更する。
  - `docs/manual/en/14-reference.md` と `docs/manual/ja/14-reference.md`：フラグ表の `encoding` の起動時値を `'UTF-8'` に更新する。

- [ ] **Step 4: テスト・差分テスト・適合性スイート・マニュアル検査を通してレポートを更新する**
  - Run:
    ```bash
    cmake --build --preset macos-clang
    ./build/mosatest --suite tests/conformance --report docs/conformance.md
    ctest --preset macos-clang -L diff
    ./build/mosatest --manual docs/manual --all-tables
    ctest --preset macos-clang --exclude-regex "stack_deep|mosac_deep"
    ```
  - Expected: すべて PASS（`conformance.md` から `current_prolog_flag_2_02`・`open_4_01`・`open_4_05`・`stream_property_2_04`・`07`・`09`・`11` が消え、`format_2_01` が合格に加わる）。`STATUS.md` の `In progress` を Task 3 に更新する。

- [ ] **Step 5: Commit**
  ```bash
  git add src/machine/internal.hpp src/builtins/flags.cpp src/builtins/streams.cpp \
    src/builtins/stream_prop.cpp src/machine/lgt_load.cpp src/machine/lgt_io.cpp \
    docs/manual/en/14-reference.md docs/manual/ja/14-reference.md \
    tests/pl/flags.pl tests/pl/stream_prop.pl tests/pl/streams.pl tests/pl/japanese.pl \
    docs/conformance.md docs/conformance.json docs/conformance-library.json \
    docs/agreement.md docs/agreement.json docs/STATUS.md
  git commit -m "[保守] encoding の報告名を 'UTF-8' に揃え、バイナリストリームから encoding/1 を外す（ADR 0005 改訂、conformance と manual 全通過）"
  ```

---

### Task 3: `open/3,4` の `bom(true/false)` 対応と `stream_property(S, bom(B))`

**Files:**
- Modify: `src/machine/stream_state.hpp`
- Modify: `src/builtins/streams.cpp`
- Modify: `src/builtins/chars.cpp`
- Modify: `src/builtins/stream_prop.cpp`
- Modify: `src/builtins/read_pred.cpp`
- Modify: `docs/manual/en/14-reference.md`, `docs/manual/ja/14-reference.md`
- Modify: `tests/pl/streams.pl`, `tests/pl/stream_prop.pl`, `tests/pl/read.pl`, `tests/pl/japanese.pl`
- Regenerate: `docs/conformance.md`, `docs/conformance.json`, `docs/conformance-library.json`, `docs/agreement.md`, `docs/agreement.json`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Produces（`src/machine/stream_state.hpp`）:
  ```cpp
  bool has_bom_prop = false;
  bool bom = false;
  std::size_t bom_bytes = 0;
  ```

- [ ] **Step 1: 失敗するテストを書く（Review Focus 1–3 と ISO/Logtalk ケースを含む）**
  - `tests/pl/streams.pl`：
    - エラー検査：`open(a, read, S, [bom(_)])` → `error(instantiation_error)`、`open(a, read, S, [bom(1)])` → `error(domain_error(stream_option, bom(1)))`、`open(a, read, S, [bom(foo)])` → `error(domain_error(stream_option, bom(foo)))`。
    - 書き込み・追記・バイナリ・逆順・重複（Review Focus 1）：
      - `bom(true)` のテキスト `write` を何も書かずに `close` し、バイナリ `read` で `[239, 187, 191, -1]` を確認。
      - 既定のテキスト `write` と `[bom(true), bom(false)]` では `write(S, a)` の先頭バイトが `97`。
      - `[bom(true), type(binary)]`（逆順）で `put_byte(S, 97)` した先頭バイトが `97` であり、`\+ stream_property(S, bom(_))` かつ `\+ stream_property(S, encoding(_))`。
      - `append` に `[bom(true)]` を渡しても BOM を書かず末尾に `'b'` のみ足す。
  - `tests/pl/read.pl`（Review Focus 2）：
    - BOM 付きファイルを既定 `open(Path, read, S)` で開き `get_char(S, a)` が成功すること。
    - 同じファイルを `open(Path, read, S, [bom(false)])` で開くと `stream_property(S, bom(false))` かつ `get_code(S, 65279)` になり、開き直して `read(S, _)` すると `error(syntax_error(illegal_character))` になること。
    - 先頭に BOM が 2 連続（`[0xEF, 0xBB, 0xBF, 0xEF, 0xBB, 0xBF, 0'a, 0'., 0'\n]`）するファイルを既定 `open(Path, read, S)` で開くと `read(S, _)` が 2 個目で `error(syntax_error(illegal_character))` になること。
  - `tests/pl/stream_prop.pl`（Review Focus 3）：
    - `stream_property(user_input, bom(_))` と `(open_string(a, S), stream_property(S, bom(_)))` が `fail`、`stream_property(user_input, bom(foo))` が `error(domain_error(stream_property, bom(foo)))`。
    - BOM 付きファイルの `open(Path, read, S, [reposition(true)])` で開いた直後の `position` が `stream_position(0, 1, 1)`、`get_char` 後に `set_stream_position(S, stream_position(0, 1, 1))` で戻ると再び 1 文字目が読めること、`eof_action(reset)` で終端後に 1 文字目へ戻ること。
    - `open(Path, write, S, [bom(true), reposition(true)])` で `write(S, xy)` の後 `set_stream_position(S, stream_position(0, 1, 1)), write(S, z), close(S)` し、バイナリ読みで `[239, 187, 191, 0'z, 0'y]` になること。
  - `tests/pl/japanese.pl`：BOM 付き日本語テキストファイル（`こんにちは`）の `bom(true)` 書き込みと既定 `open/3` 読み戻しテストを追加する。

- [ ] **Step 2: テストを実行して失敗を確認する**
  - Run: `./build/mosatest tests/pl/streams.pl tests/pl/read.pl tests/pl/stream_prop.pl tests/pl/japanese.pl`
  - Expected: 新規追加した `bom` 関連テストが `domain_error(stream_option, bom(...))` 等で FAIL する。

- [ ] **Step 3: `Stream`・`open/3,4`・`reset_at_end`・`locate`・`read_pred`・`stream_property/2`・マニュアルを実装する**
  - `src/machine/stream_state.hpp`：`Stream` に `has_bom_prop`・`bom`・`bom_bytes` を追加する。
  - `src/builtins/streams.cpp`（各関数 60 行以内を守る）：
    - `OpenChoice` に `std::optional<bool> bom;` を追加し、`take_option` / `set_atom_option` で `bom(true)` と `bom(false)` を受理する（非アトムや他アトムは `domain_error(stream_option, option)`）。
    - `finish_open` で `fill_read` + `take_alias`（または `take_alias` + `fill_write`）が成功した後に `apply_bom(machine, choice, made)` を呼ぶ：`made.data == Stream::Data::Text` のとき `made.has_bom_prop = true` とし、`Mode::Read` かつ `choice.bom.value_or(true)` なら `made.bytes.size() < 3` の間 `pull_stream(machine, made)` して `made.bytes.starts_with("\xEF\xBB\xBF")` のとき `made.bom = true; made.bom_bytes = 3; made.cursor = 3;` とする。`Mode::Write` かつ `choice.bom.value_or(false)` なら `stream_byte_budget(machine) < 3` で `ResourceLimit("heap_limit")` を検査し `made.bom = true; made.bom_bytes = 3; made.bytes = "\xEF\xBB\xBF"; made.cursor = 3; made.unsaved = true;` とする。
  - `src/builtins/chars.cpp`：`reset_at_end` の非標準ストリームで `stream.cursor = stream.bom_bytes;` にする。
  - `src/builtins/stream_prop.cpp`：`enum Prop` の `Encoding` の次に `Bom` を足し、`has_prop`（`if (prop == Bom) return stream.has_bom_prop;`）、`prop_cell`（`atom_arg(machine, "bom", stream.bom ? "true" : "false")`）、`prop_kind`（`"bom"`）、`value_ok`（`atom_in(machine, arg, "true", "false")`）を足し、`locate` の `spot.cursor = stream.bom_bytes;` とする。
  - `src/builtins/read_pred.cpp`：`at_stream_start` を `return stream.kind != Stream::Kind::File && stream.char_no == 0;` に更新する。
  - `docs/manual/en/14-reference.md` と `docs/manual/ja/14-reference.md`：`open/4` と `stream_property/2` の説明に `encoding('UTF-8')`・`bom(true)` / `bom(false)` を簡潔に追記する。

- [ ] **Step 4: テスト・適合性スイート・差分テスト・マニュアル検査を実行しレポートを更新する**
  - Run:
    ```bash
    cmake --build --preset macos-clang
    ./build/mosatest --suite tests/conformance --report docs/conformance.md
    ctest --preset macos-clang -L diff
    ./build/mosatest --manual docs/manual --all-tables
    ctest --preset macos-clang --exclude-regex "stack_deep|mosac_deep"
    ```
  - Expected: `docs/conformance.md` から `unicode/builtins/tests.lgt` の失敗が **0 件**（`lgt_unicode_get_char_2_03`、`open_4_01..07`、`stream_property_2_01..12`、`current_prolog_flag_2_02` すべて解消、ISO 合格数 2317/2334 = 99.3%）になり、`diff` 差分 0、`manual` 0 failed。`STATUS.md` の `In progress` を Task 4 に更新する。

- [ ] **Step 5: Commit**
  ```bash
  git add src/machine/stream_state.hpp src/builtins/streams.cpp src/builtins/chars.cpp \
    src/builtins/stream_prop.cpp src/builtins/read_pred.cpp \
    docs/manual/en/14-reference.md docs/manual/ja/14-reference.md \
    tests/pl/streams.pl tests/pl/stream_prop.pl tests/pl/read.pl tests/pl/japanese.pl \
    docs/conformance.md docs/conformance.json docs/conformance-library.json \
    docs/agreement.md docs/agreement.json docs/STATUS.md
  git commit -m "[保守] open/4 と stream_property/2 に bom(true/false) と先頭 BOM 自動消費・出力を実装する（unicode/builtins 全件通過）"
  ```

---

### Task 4: `Pick::Native` の 2 本 `span` 遅延マージと `UnitState` フラットハッシュ表ランタイム

**Files:**
- Modify: `include/mosa/runtime.hpp`
- Modify: `src/machine/frames.hpp`
- Modify: `src/machine/internal.hpp`
- Modify: `src/machine/native_redo.cpp`
- Modify: `src/machine/engine.cpp`
- Modify: `src/machine/native.cpp`
- Modify: `tests/cpp/native_test.cpp`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Produces（`include/mosa/runtime.hpp`）:
  ```cpp
  enum class DispatchKind : std::uint8_t { Atom, Int, Big, Float, List, Fun };

  struct DispatchSpec {
    DispatchKind kind;
    std::uint16_t arity;
    std::uint32_t atom_slot;
    std::uint64_t bits;
    std::span<const std::uint32_t> states;
  };
  ```
  - `NativeUnit` に `std::span<const std::span<const DispatchSpec>> dispatches{};` と 6 引数・7 引数コンストラクタを持たせる。
  - `void push_alternative(Machine::Impl& machine, const Regs& regs, std::uint64_t frame, NativeProc proc, std::span<const std::uint32_t> states, std::span<const std::uint32_t> other = {});`
  - `[[nodiscard]] std::span<const std::uint32_t> lookup_dispatch(const Machine::Impl& machine, const Regs& regs, std::uint32_t table, Cell first);`
- Produces（`src/machine/frames.hpp`）:
  - `Entry` に `std::span<const std::uint32_t> native_states{};` と `std::span<const std::uint32_t> native_other{};` を追加し、`[[nodiscard]] inline bool native_has_more(const Entry& entry)` ヘルパを置く。

- [ ] **Step 1: 失敗する C++ 単体テストを `tests/cpp/native_test.cpp` に追加する（Review Focus 4–5）**
  - `dispatch_lookup_multi_machine`（Review Focus 4）：`Atom`・`Int`（即値と `IntBox`）・`Big`・`Float`（`0.0`, `-0.0`, `NaN`）・`List`・`Fun` を含む `DispatchSpec` 表を持つ手書き `NativeUnit` を 2 つの `Machine`（2 つ目は先に 50 個の別アトムを `intern` してアトム番号をずらす）に入れ、両方で `rt::lookup_dispatch` が各キーの正しい状態列を返し、未知キーでは空 `span` を返すことを検証する。
  - `lazy_merge_and_detach`（Review Focus 5）：キー別配列 `[state_of(1,0), state_of(3,0)]` と `other` 配列 `[state_of(2,0), state_of(4,0)]` を渡した手書きネイティブ述語で、解が `1, 2, 3, 4` の節番号順に返り、4 つ目の解で `next()` が偽（余分な選択点なし）になり、また 1 つ目の解の直後に同じ述語を再 `consult` して `detach_native`（`hold_alternatives`）させても残りの `2, 3, 4` が返ることを検証する。

- [ ] **Step 2: ビルドして失敗を確認する**
  - Run: `cmake --build --preset macos-clang --target native_test`
  - Expected: `DispatchKind` / `lookup_dispatch` / 6 引数 `push_alternative` 未定義でコンパイルエラーになる（空スタブを置けば上記 2 テストが FAIL する）。

- [ ] **Step 3: ランタイム表構築・`lookup_dispatch`・2 本 `span` 遅延マージを実装する**
  - `include/mosa/runtime.hpp`・`src/machine/frames.hpp`・`src/machine/internal.hpp` に Interfaces の宣言と `DispatchSlot` / `NativeDispatch`（`UnitState::dispatches`）を追加する（`<bit>` は既に `runtime.hpp` にあり、`native.cpp` で `std::bit_ceil` を使う）。
  - `src/machine/native_redo.cpp`：`push_alternative` は `entry.native_states = states; entry.native_other = other;` を格納し（`id_list` 確保を廃止）、`redo_native` は `native_states` / `native_other` のうち非空で先頭が小さい側から 1 状態を取り出して `subspan(1)` 進め、両方空になったら `stack.pop_back()` する（両方最初から空なら `push_branch`/`push_soft` の `candidates[next]` を従来どおり扱う）。
  - `src/machine/engine.cpp`：`has_more` で `native_has_more(entry)` を使う。
  - `src/machine/native.cpp`（各関数 60 行以内）：
    - `build_unit` で `unit.dispatches` ごとに容量 `std::bit_ceil(std::max<std::size_t>(16, specs.size() * 2))` の `NativeDispatch` を作り、`IndexKeyHash{}(key) & mask` で線形プローブ格納する。
    - `rt::lookup_dispatch` で `first_key(machine, first)` を引き、同じプローブで一致スロットの `states`（空きスロット `KeyKind::Any` に当たれば `{}`）を返す。
    - `clause_alternative` と `hold_alternatives` を `native_states` / `native_other` 対応に更新する（最小の次状態 `next_state` の下位 16 ビットが 0 であることを確かめ、`next_state >> 16U` を節番号とする）。

- [ ] **Step 4: `native_test` と既存全テストを実行する**
  - Run:
    ```bash
    cmake --build --preset macos-clang
    ./build/native_test
    ctest --preset macos-clang --exclude-regex "stack_deep|mosac_deep"
    ```
  - Expected: `native_test` を含む全テストが PASS。`STATUS.md` の `In progress` を Task 5 に更新する。

- [ ] **Step 5: Commit**
  ```bash
  git add include/mosa/runtime.hpp src/machine/frames.hpp src/machine/internal.hpp \
    src/machine/native_redo.cpp src/machine/engine.cpp src/machine/native.cpp \
    tests/cpp/native_test.cpp docs/STATUS.md
  git commit -m "[保守] UnitState のフラットハッシュ表と Pick::Native の 2 本 span 遅延マージを実行時系に実装する（ADR 0009 改訂、native_test 通過）"
  ```

---

### Task 5: `mosac` 第1引数ディスパッチの `O(C)` 集約・キー無し節分離・フラット表コード生成

**Files:**
- Create: `src/codegen/emit_dispatch.cpp`
- Modify: `CMakeLists.txt`
- Modify: `src/codegen/emit_state.hpp`
- Modify: `src/codegen/emit.cpp`
- Modify: `tests/cpp/codegen_test.cpp`
- Create: `tests/mosac/dispatch_scale_test.cmake`
- Modify: `tests/mosac_tests.cmake`
- Modify: `tests/pl/japanese.pl`
- Regenerate: `docs/agreement.md`, `docs/agreement.json`
- Modify: `docs/STATUS.md`

**Interfaces:**
- Consumes: Task 4 の `rt::DispatchKind`, `rt::DispatchSpec`, `rt::NativeUnit`（7 引数）, `rt::push_alternative`（6 引数）, `rt::lookup_dispatch`。
- Produces（`src/codegen/emit_state.hpp` / `src/codegen/emit_dispatch.cpp`）:
  - `inline constexpr std::size_t kDispatchTableMinKeys = 8;`
  - `UnitTables` に `std::vector<std::string> dispatches;` を持たせ、8 キー以上の述語ごとに `kDispatch<T>` の定義文字列を積み、`kDispatches` 配列として `NativeUnit` の第 7 引数に渡す。
  - `[[nodiscard]] std::string dispatch_text(UnitTables& tables, const Predicate& predicate, const std::string& proc);`

- [ ] **Step 1: 失敗するテストを書く（`codegen_test.cpp`, `dispatch_scale_test.cmake`, `japanese.pl`）**
  - `tests/cpp/codegen_test.cpp`：
    - `small_dispatch_merges_other`：3 つのキー付き節と 2 つの変数第1引数節を持つ述語の生成 C++ で、`kKey0` がそのキー自身の節だけを持ち（変数節を重複保持しない）、`first_of` に `kOther` を渡していることを検査する。
    - `table_dispatch_emitted`：10 個の異なるキー（アトム、即値整数、`IntBox`、`Big`、`0.0`、`-0.0`、`NaN`、リスト、複合項 `f/1` と `f/2`）と変数節を持つ述語の生成 C++ で、`rt::lookup_dispatch(m, r, 0, first)` と `kDispatch0` と `kDispatches` が出力されることを検査する。
    - `keyless_no_quadratic_bloat`（レビュー N-07 再現）：100 個の変数第1引数節の後ろに 4,000 個のアトム事実 `f(k<i>, i)` を並べた述語で、`emit_module` の生成 C++ サイズが `4 * 1024 * 1024`（4 MiB、旧コードでは 12.2 MB）未満であることを検査する。
  - `tests/mosac/dispatch_scale_test.cmake`（`tests/mosac_tests.cmake` に `mosac_dispatch_scale` として `MOSA_WERROR=1`・`RUN_SERIAL TRUE`・作業場所 `tests/tmp/mosac_dispatch_scale`・`CXX=${mosac_build_cxx}` で登録し、`.mosac-cache` をリポジトリ根に作らない）：
    - 2,000 個の事実 `f(k0, 0)` .. `f(k1999, 1999)` と、失敗駆動ループ 300,000 回で先頭キー `f(k0, _)` と末尾キー `f(k1999, _)` の `statistics(walltime, [_, Dt])` を測って出力する `initialization(main, main)` プログラムを生成し、`mosac run` で実行して `Dt_last <= 3 * Dt_first + 30`（旧コードは `682 ms vs 97 ms` ≈ 7 倍）を検証する。
  - `tests/pl/japanese.pl`（Review Focus 5）：日本語アトム・日本語複合項を含む 10 個の異なる第1引数キーと変数節を交互に並べた述語 `案内/2` を追加し、キー指定呼び出し・未束縛呼び出し・非一致キーでの変数節フォールバックの解順を `solutions([...])` で固定する（`mosatest --diff` でインタプリタと `mosac` の完全一致が検証される）。

- [ ] **Step 2: ビルドしてテストが失敗することを確認する**
  - Run:
    ```bash
    cmake --build --preset macos-clang --target codegen_test mosac
    ./build/codegen_test
    ctest --preset macos-clang -R "^mosac_dispatch_scale$" --output-on-failure
    ```
  - Expected: `codegen_test` の 3 検査（`kOther` 分離、`lookup_dispatch` 出力、12.2 MB > 4 MiB）および `mosac_dispatch_scale` の末尾/先頭比（約 7 倍）が FAIL する。

- [ ] **Step 3: `src/codegen/emit_dispatch.cpp` を作成し、`emit.cpp` と結ぶ**
  - `CMakeLists.txt` の `mosa_lib` ソース一覧（`src/codegen/emit.cpp` の隣）に `src/codegen/emit_dispatch.cpp` を追加する。
  - `src/codegen/emit.cpp` の `kHelpers` の `first_of` を 2 つの `std::span<const std::uint32_t>`（`states` と `other`）を受け取る形に更新する（`same_float` は `< 8` キーの `Float` 枝のために残す）。`unit_tables` に `kDispatches` の出力を足し、`NativeUnit` の返却に `kDispatches` を第 7 引数として渡す。
  - `src/codegen/emit_dispatch.cpp`（各関数 60 行以内）：
    - `clause_key(clause)` と `std::unordered_map<IndexKey, std::size_t, IndexKeyHash>` を用いて 1 パス `O(C)` で `all`・`other`・キー別バケット（初出順）を構築する。
    - バケット数 `< kDispatchTableMinKeys`（8）なら、従来どおり `key_test` の直列 `if` を出すが、各 `kKey<i>` にはそのキー固有の節だけを入れ、`first_of(..., kKey<i>, kOther)` を呼ぶ（`other` が空なら `{}` を渡し未使用の `kOther` 配列を出さない）。
    - バケット数 `>= kDispatchTableMinKeys` なら、全バケットの状態列を連結した 1 つの `static constexpr std::array<std::uint32_t, Total> kKeyStates` と `rt::DispatchSpec` の `constexpr std::array` を `tables.dispatches` に登録して、`_call` 本体から `rt::lookup_dispatch(m, r, <index>, first)` と `kOther` を `first_of` に渡す。

- [ ] **Step 4: 単体テスト・スケールテスト・差分テスト・全 CTest を実行し `agreement.*` を更新する**
  - Run:
    ```bash
    cmake --build --preset macos-clang
    ./build/codegen_test
    ctest --preset macos-clang -R "^mosac_dispatch_scale$" --output-on-failure
    ctest --preset macos-clang -L diff
    ctest --preset macos-clang --exclude-regex "stack_deep|mosac_deep"
    ```
  - Expected: `codegen_test`、`mosac_dispatch_scale`、`diff`（差分 0、同梱ライブラリ `mosa_pl_*` も新形式で再生成・リンク成功）を含む全テストが PASS。`STATUS.md` の `In progress` を Task 6 に更新する。

- [ ] **Step 5: Commit**
  ```bash
  git add CMakeLists.txt src/codegen/emit_dispatch.cpp src/codegen/emit_state.hpp src/codegen/emit.cpp \
    tests/cpp/codegen_test.cpp tests/mosac/dispatch_scale_test.cmake tests/mosac_tests.cmake \
    tests/pl/japanese.pl docs/agreement.md docs/agreement.json docs/STATUS.md
  git commit -m "[保守] mosac の第1引数ディスパッチを O(C) 集約・フラットハッシュ表・キー無し節分離にする（レビュー N-07、ADR 0009 改訂、diff 差分 0）"
  ```

---

### Task 6: ベンチマーク確認と `open-items.md`・`STATUS.md` の仕上げ

**Files:**
- Modify: `docs/open-items.md`
- Modify: `docs/STATUS.md`

- [ ] **Step 1: 代表ベンチマークと GC ストレステストを実行し退行が無いことを確認する**
  - Run:
    ```bash
    ./build/mosatest --bench bench/nrev.pl --count 20000 --work tests/tmp/bench
    ./build/mosatest --bench bench/queens.pl --count 80 --work tests/tmp/bench
    ./build/mosatest --bench bench/tak.pl --count 100 --work tests/tmp/bench
    MOSA_GC_STRESS=1 ctest --test-dir build -R "^(native|stream_test|prolog_streams|prolog_stream_prop|prolog_read)$" --output-on-failure
    ```
  - Expected: ベンチマークの速度比が `docs/bench.json` 基準から退行せず、GC ストレス下のテストもすべて PASS。

- [ ] **Step 2: `docs/open-items.md` と `docs/STATUS.md` を更新する**
  - `docs/open-items.md`：
    - `Active design decisions` の `Linear if-chain first-argument dispatch` を `Flat open-addressing first-argument dispatch (>=8 keys) with lazy keyless merge` に更新する。
    - `Known limits` の `Linear first-argument dispatch slows down on late keys;` を削除する（各行 100 文字前後を維持）。
  - `docs/STATUS.md`：
    - `Conformance` を新しい合格数・率（`ISO 2317/2334 (99.3%), library 600/605 (99.2%)` — 実測値に合わせる）に更新し、`In progress: none.`、`Last done` に今回の 2 点完了を記録する（15 行以内・各行 100 文字前後）。

- [ ] **Step 3: 全検証コマンドを実行する**
  - Run:
    ```bash
    ./build/mosatest --manual docs/manual --all-tables
    ./build/mosatest --suite tests/conformance --report docs/conformance.md
    git diff --exit-code docs/conformance.md docs/conformance.json docs/conformance-library.json docs/agreement.md docs/agreement.json
    ```
  - Expected: すべて PASS し、生成済みレポートに未コミット差分が無い。

- [ ] **Step 4: Commit**
  ```bash
  git add docs/open-items.md docs/STATUS.md
  git commit -m "[保守] open-items から第1引数線形ディスパッチの制限を除き STATUS の適合率と完了を更新する（bench・GC-stress・suite 確認済み）"
  ```
