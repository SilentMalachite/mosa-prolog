[English](review-2026-12-12-phase-a-b-round6.md) | 日本語

# フェーズA・B 第6回レビュー（2026-12-12）

**フェーズBの重要な指摘1件は修正済みです。** フェーズAに新たな指摘はありません。
[第5回レビューの対応](review-2026-12-12-phase-a-b-round5.ja.md)を含む `6d3e0116..36a39e28` を、
[仕様書](SPEC.ja.md)の第5・6・8節と [ADR 0031](adr/0031-native-registers-and-tail-loop.ja.md) に照らして確認しました。

## AB7-I01 · `mosac run --debug` でインライン関数の定義が一致しない

[runtime.hpp](../include/mosa/runtime.hpp#L186-L231) の `assert` は、`NDEBUG` の有無で展開結果が変わります。
Release版の `libmosa` は `NDEBUG` を定義します。一方、`--debug` を指定すると、
[コンパイラを直接呼ぶ場合](../src/codegen/build.cpp#L54-L62)も [CMakeを使う場合](../src/codegen/build.cpp#L83-L96)も、
生成コードでは `NDEBUG` を定義せず、同じRelease版のランタイムをリンクします。

`36a39e28` の時点では、外部リンケージを持つ同じインライン関数に異なる定義が生じ、
[C++20の単一定義規則（草案 N4861 第6.3節 第13.8項）](https://timsong-cpp.github.io/cppwp/n4861/basic.def.odr#13.8)に違反していました。
リンクが成功しても、意図した検査が実行される保証はありません。
`59ecb2dd` でビルド設定をそろえた対象は `mosatest --diff` です。

### macOSでの再現手順（`36a39e28` 時点）

1. `macos-clang` プリセットでビルドします。新しい作業ディレクトリでパスを絶対パスに置き換えて
   `build/mosac run --debug --verbose tests/mosac/hello.pl` を実行し、`MOSA_NO_CMAKE=1` でも実行します。
2. `src/machine/native.cpp` と生成された `u0.cpp` について、各コンパイルコマンドのコンパイル・出力指定を
   `-E -P` に置き換え、プリプロセス後の `rt::frame_cont` を比較します。
3. Apple Clangでは217行目の検査がランタイム側で `((void)0)` に、生成コード側で条件違反時に
   `__assert_rtn` を呼ぶ式に展開されました。どちらの実行でも「こんにちは」と節のトレースが出力され、
   Prologの実行結果に誤りは確認されませんでした。

### 修正結果

`assert` を含む8つのアクセサを `static inline` にし、翻訳単位ごとに定義と検査の設定を独立させました。
8関数のアドレスを取得するファイルを `-DNDEBUG` の有無を変えてコンパイルし、どちらも全8関数が
`nm -m` で `non-external` と表示されることを確認しました。`mosac run --debug` は両経路で出力と節の
トレースを維持しました。生成コードのスモークテストはASan/UBSan下で通常時と
`MOSA_GC_STRESS=1` の両方で通過しました。

## その他の確認結果

- フェーズAの組込180件は名前、アリティ、列挙順が旧実装と一致しました。16・17引数の境界と共有項も確認しました。
- `15057310` のテストが生成コードで `push_soft`、`soft_commit` と選択点を作る述語の直接呼び出しを通ること、
  `f7478b4f` が再利用する同梱単位の呼び出し元・呼び出し先の巻き戻しと再結合を確認することを検証しました。
- macOSのRelease版でCTest全294件が通過しました。インタプリタと翻訳版は独自試験4,223件、準拠試験3,197件で全件一致しました。
- Debug版のASan/UBSan下で `native_reattach`、`choice_exit`、`debugger` を含む関連テスト10件がすべて通過しました。
- さらに `MOSA_GC_STRESS=1` を併用したところ、8件が通過しました。`choice_exit` と `debugger` は
  5分を超えた時点で中断したため、この組み合わせでの結果は未確認です。
  `MOSA_GC_STRESS=1 ctest --test-dir build-asan -R '^(choice_exit|debugger)$'` で再実行できます。
- Debug版のASan/UBSan下で、生成コードのスモークテストは通常時と `MOSA_GC_STRESS=1` の両方で
  13件すべてが一致し、14述語すべてに生成関数が結び付きました。
